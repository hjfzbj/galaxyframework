#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S3 阶段 · 公告系统 黑盒测试（方案书 6.3）

覆盖：
  A. 拉取公告列表：多条、顺序正确（publish_at 倒序）、enabled 过滤生效
  B. 语义非法请求 → 10030；空 payload → 错误码 3（不进 handler）
  C. revision 初值语义：首次加载后为 1
  D. 热加载：改文件后 ≤60s 在线客户端收到 0x1022，拉取到新内容
  E. touch（mtime 变、内容不变）→ 不递增 revision、不推送
  F. 改坏 JSON → 保留旧表 + 告警，revision 不变、不推送
  G. 单条 content 超长 → 按码点截断到 4096，下发仍是合法 UTF-8
  H. 生效条目超 50 条 → 按 publish_at 倒序截断并告警
  I. broadcastGlobal 范围：未登录连接收不到 0x1022；已登录能收到
  J. publish_at 解析失败 → 置 0 且整表照常加载

用法（推荐：脚本自管服务器生命周期）：
  python tests/test_s3_announcements.py \
    --server-bin <galaxy_server路径> --cwd <运行时目录>

若已手动启动服务器（只跑协议用例）：
  python tests/test_s3_announcements.py --no-manage

说明：自管模式下脚本会备份并临时改写 <cwd>/config/announcements.json 与
      <cwd>/config/sanguosha.json，结束后自动恢复（异常也会恢复）。

⏱ 本脚本含 3 次 60s 定时器等待（热加载 / touch / 坏 JSON），
   总耗时约 4 分钟，属正常现象——公告热加载周期就是 60s。
"""
import argparse
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

# ---------------------------------------------------------------------------
# Protobuf 最小编解码（只依赖标准库）
# ---------------------------------------------------------------------------
def pb_varint(value):
    out = bytearray()
    while True:
        b = value & 0x7F
        value >>= 7
        if value:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def pb_string_field(field_no, text):
    raw = text.encode("utf-8")
    return pb_varint((field_no << 3) | 2) + pb_varint(len(raw)) + raw


def pb_uint_field(field_no, value):
    return pb_varint((field_no << 3) | 0) + pb_varint(value)


def pb_int64_field(field_no, value):
    if value < 0:
        value += 1 << 64
    return pb_varint((field_no << 3) | 0) + pb_varint(value)


def pb_parse(data):
    """解析为 {field_no: [values]}（重复字段保留全部，用于 items）。"""
    fields = {}
    i, n = 0, len(data)
    while i < n:
        key, shift = 0, 0
        while i < n:
            b = data[i]; i += 1
            key |= (b & 0x7F) << shift
            shift += 7
            if not (b & 0x80):
                break
        field_no, wire = key >> 3, key & 0x07
        if wire == 0:
            val, shift = 0, 0
            while i < n:
                b = data[i]; i += 1
                val |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields.setdefault(field_no, []).append(val)
        elif wire == 2:
            length, shift = 0, 0
            while i < n:
                b = data[i]; i += 1
                length |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields.setdefault(field_no, []).append(data[i:i + length])
            i += length
        elif wire == 5:
            fields.setdefault(field_no, []).append(data[i:i + 4]); i += 4
        elif wire == 1:
            fields.setdefault(field_no, []).append(data[i:i + 8]); i += 8
        else:
            break
    return fields


def pb_get_int(fields, no, default=0):
    """★proto3 默认值坑：值为 0 时不产生字节，故必须用缺省 0 读取。"""
    v = fields.get(no)
    if not v:
        return default
    x = v[0]
    if isinstance(x, int):
        return x
    if isinstance(x, (bytes, bytearray)) and len(x) <= 8:
        return int.from_bytes(x, "little")
    return default


def pb_get_str(fields, no, default=""):
    v = fields.get(no)
    if not v:
        return default
    x = v[0]
    return x.decode("utf-8", errors="replace") if isinstance(x, (bytes, bytearray)) else default


def pb_get_all_bytes(fields, no):
    return [x for x in fields.get(no, []) if isinstance(x, (bytes, bytearray))]


# ---------------------------------------------------------------------------
# Galaxy wire 帧
# ---------------------------------------------------------------------------
K_FLAG_GZIP = 0x01


def encode_frame(msg_id, payload=b"", flags=0, ser_type=0):
    length = 2 + 1 + 1 + len(payload)
    return (struct.pack("!I", length) + struct.pack("!H", msg_id) +
            struct.pack("!B", flags) + struct.pack("!B", ser_type) + payload)


def recv_exact(sock, n):
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed by peer")
        data.extend(chunk)
    return bytes(data)


def recv_frame(sock, timeout=10.0):
    sock.settimeout(timeout)
    header = recv_exact(sock, 4)
    length = struct.unpack("!I", header)[0]
    if length < 4:
        raise ValueError("frame length too short: %d" % length)
    body = recv_exact(sock, length)
    msg_id = struct.unpack("!H", body[0:2])[0]
    flags, ser_type = body[2], body[3]
    payload = body[4:]
    if flags & K_FLAG_GZIP:
        import gzip
        payload = gzip.decompress(payload)
    return msg_id, flags, ser_type, payload


# ---------------------------------------------------------------------------
# 结果收集
# ---------------------------------------------------------------------------
class Report(object):
    def __init__(self):
        self.items = []
        self.skipped = []

    def add(self, name, ok, detail):
        self.items.append((name, bool(ok), detail))
        print("[%s] %s\n      %s" % ("PASS" if ok else "FAIL", name, detail))

    def skip(self, name, detail):
        """不计入总数：条件不满足时明确跳过（如非自管模式拿不到运行时目录）。"""
        self.skipped.append(name)
        print("[SKIP] %s\n      %s" % (name, detail))

    @property
    def passed(self):
        return sum(1 for _, ok, _ in self.items if ok)

    @property
    def total(self):
        return len(self.items)

    def ok(self):
        return self.passed == self.total


class Server(object):
    """启动/停止 galaxy_server，并把 stdout+stderr 收集到内存供日志断言。

    ★为什么必须收集日志：方案书 6.3 的"截断/超限/坏 JSON 并**告警**"类判据，
      只断言结果无法证明告警真的发出去了。而"静默丢数据"（写了 60 条公告被
      悄悄丢掉 10 条且无任何记录）是运维最难排查的一类故障——告警是唯一的
      可观测出口，必须断言。本类与 S0/S1/S2 脚本的 Server 同构（线程泵）。
    """

    def __init__(self, server_bin, cwd, host, port):
        self.server_bin = server_bin
        self.cwd = cwd
        self.host = host
        self.port = port
        self.proc = None
        self.log_lines = []
        self._thread = None

    def _pump(self):
        try:
            for line in iter(self.proc.stdout.readline, b""):
                self.log_lines.append(line.decode("utf-8", "replace").rstrip())
        except Exception:
            pass

    def start(self, timeout=30.0):
        self.log_lines = []
        self.proc = subprocess.Popen(
            [self.server_bin], cwd=self.cwd,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            creationflags=(subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0),
        )
        self._thread = threading.Thread(target=self._pump, daemon=True)
        self._thread.start()
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("server exited early (code=%s):\n%s"
                                   % (self.proc.returncode, self.tail_log(30)))
            try:
                s = socket.create_connection((self.host, self.port), timeout=1)
                s.close()
                return
            except OSError:
                time.sleep(0.3)
        raise RuntimeError("server did not become ready within %.0fs" % timeout)

    def stop(self):
        if self.proc is None:
            return
        try:
            self.proc.terminate()
            self.proc.wait(timeout=10)
        except Exception:
            try:
                self.proc.kill()
                self.proc.wait(timeout=5)
            except Exception:
                pass
        self.proc = None

    def log_text(self):
        return "\n".join(self.log_lines)

    def tail_log(self, n=20):
        return "\n".join(self.log_lines[-n:])

    def wait_log(self, needle, timeout=5.0):
        """日志是异步泵入的，断言前先等它出现，避免时序抖动误判。"""
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.log_text():
                return True
            time.sleep(0.2)
        return False


def wait_port_free(port, host="127.0.0.1", timeout=15.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            s = socket.create_connection((host, port), timeout=0.5)
            s.close()
            time.sleep(0.3)
        except OSError:
            return True
    return False


def write_text(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def write_json(path, cfg):
    with open(path, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)


# ---------------------------------------------------------------------------
# 消息号与错误码
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_ANNOUNCEMENT_LIST = 0x1020
MSG_ANNOUNCEMENT_CHANGED = 0x1022

ERR_MSG_INTERCEPTED = 3
ERR_ANNOUNCEMENT_BAD_REQUEST = 10030


def connect(host, port, tls=False):
    s = socket.create_connection((host, port), timeout=10)
    if tls:
        import ssl
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        s = ctx.wrap_socket(s)
    return s


def do_version_check(sock, version, timeout=10.0):
    """发 0x0002。框架无论放行还是拒绝都会回一帧，故必须读掉。"""
    sock.sendall(encode_frame(MSG_VERSION_CHECK, pb_string_field(1, version)))
    msg_id, _, _, resp = recv_frame(sock, timeout)
    if msg_id != MSG_VERSION_CHECK:
        return False, {}
    f = pb_parse(resp)
    return bool(pb_get_int(f, 1, 0)), f


def register_login(host, port, email, password, tls=False, timeout=10.0):
    sock = connect(host, port, tls)
    ok, _ = do_version_check(sock, "1.0.0", timeout)
    if not ok:
        sock.close()
        raise RuntimeError("version check rejected")
    sock.sendall(encode_frame(MSG_REGISTER,
                              pb_string_field(1, email) + pb_string_field(2, password)))
    mid, _, _, _ = recv_frame(sock, timeout)
    if mid != MSG_REGISTER:
        sock.close()
        raise RuntimeError("register: unexpected msgId=0x%04X" % mid)
    sock.sendall(encode_frame(MSG_LOGIN,
                              pb_string_field(1, email) + pb_string_field(2, password)))
    mid, _, _, resp = recv_frame(sock, timeout)
    if mid != MSG_LOGIN:
        sock.close()
        raise RuntimeError("login: unexpected msgId=0x%04X" % mid)
    lg = pb_parse(resp)
    if pb_get_int(lg, 1, 0) != 0:
        sock.close()
        raise RuntimeError("login failed: error_code=%d" % pb_get_int(lg, 1, 0))
    return sock, pb_get_int(lg, 4, 0)


def req_rsp(sock, msg_id, payload, timeout=10.0):
    sock.sendall(encode_frame(msg_id, payload))
    mid, _, _, resp = recv_frame(sock, timeout)
    return mid, pb_parse(resp)


# 公告文件写入（UTF-8，含中文）
def write_announcements(path, items):
    write_text(path, json.dumps(items, ensure_ascii=False, indent=2))


def make_announcement(aid, title, content, publish_at, enabled=True):
    return {"id": aid, "title": title, "content": content,
            "publish_at": publish_at, "enabled": enabled}


# ---------------------------------------------------------------------------
# 场景
# ---------------------------------------------------------------------------
def scenario_pull(rep, sock):
    print("\n=== 场景 A：拉取公告列表（顺序 + enabled 过滤）===")
    mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 1))
    if mid != MSG_ANNOUNCEMENT_LIST:
        rep.add("A/0x1020 返回正确 msgId", False, "msgId=0x%04X" % mid)
        return None
    code = pb_get_int(f, 2, 0)
    rep.add("A/拉取成功", code == 0, "code=%d" % code)

    revision = pb_get_int(f, 3, 0)
    rep.add("A/revision = 1（首次成功加载后）", revision == 1, "revision=%d" % revision)

    items_raw = pb_get_all_bytes(f, 4)
    items = [pb_parse(x) for x in items_raw]
    rep.add("A/仅 enabled=true 下发（样例 3 条中 2 条 enabled）",
            len(items) == 2, "items=%d（期望 2）" % len(items))

    if len(items) >= 2:
        id0 = pb_get_int(items[0], 1, 0)
        id1 = pb_get_int(items[1], 1, 0)
        rep.add("A/按 publish_at 倒序（id=2 在前）",
                id0 == 2 and id1 == 1, "顺序 id: %d, %d（期望 2, 1）" % (id0, id1))
        t0 = pb_get_str(items[0], 2)
        rep.add("A/title 正确解码（中文）", t0 == "版本更新说明",
                "'%s'" % t0)
        pat0 = pb_get_int(items[0], 4, 0)
        rep.add("A/publish_at 为 ms epoch（非 0）", pat0 > 0, "publish_at=%d" % pat0)
    return revision


def scenario_bad_request(rep, sock):
    print("\n=== 场景 B：语义非法与空 payload ===")
    # req_id=0 但 payload 非空 → 能进 handler → 10030
    mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST,
                     pb_uint_field(1, 0) + pb_string_field(9, "pad"))
    code = pb_get_int(f, 2, 0)
    rep.add("B/req_id=0（payload 非空）→ 10030",
            mid == MSG_ANNOUNCEMENT_LIST and code == ERR_ANNOUNCEMENT_BAD_REQUEST,
            "msgId=0x%04X code=%d" % (mid, code))

    # 空 payload → 框架回错误码 3（4 字节大端），**不进 handler**
    sock.sendall(encode_frame(MSG_ANNOUNCEMENT_LIST, b""))
    mid, _, _, resp = recv_frame(sock, 10.0)
    if mid == MSG_ANNOUNCEMENT_LIST and len(resp) == 4:
        code3 = struct.unpack("!I", resp)[0]
        rep.add("B/空 payload → 错误码 3（被拦截，非 10030）",
                code3 == ERR_MSG_INTERCEPTED, "error_code=%d" % code3)
    else:
        rep.add("B/空 payload → 错误码 3（被拦截，非 10030）", False,
                "msgId=0x%04X len=%d" % (mid, len(resp)))


def drain_pending(sock, quiet_seconds=1.0):
    """
    清空接收缓冲区里**积压的推送帧**。

    ★为什么要这个函数（真实踩过的坑）：
      上一个场景改过公告文件后，定时器会把 0x1022 推给所有已登录连接。
      若那个场景没有消费这些帧（例如场景 I 用的是未登录连接、收不到），
      它们会一直积压在**已登录 sock** 的接收缓冲区里。下一个场景一开始
      wait_for_push 就会**立刻读到这条旧推送并立即返回**，于是不再等待
      60s 定时器，拉到的是旧表 —— 表现为"publish_at 不是 0"这类莫名失败。

    做法：把 socket 设为非阻塞，读空为止；随后静默 quiet_seconds 秒再读一次，
    尽量吃掉"即将到达"的帧。
    """
    try:
        sock.settimeout(0.05)
    except Exception:
        return 0
    n = 0
    deadline = time.time() + 0.5
    while time.time() < deadline:
        try:
            data = sock.recv(65536)
        except Exception:
            break
        if not data:
            break
        n += 1
    if quiet_seconds > 0:
        time.sleep(quiet_seconds)
        deadline = time.time() + 0.3
        while time.time() < deadline:
            try:
                data = sock.recv(65536)
            except Exception:
                break
            if not data:
                break
            n += 1
    return n


def wait_for_push(sock, expect_msg_id, timeout, collect_others=None):
    """在 timeout 秒内循环收帧，找到期望 msgId 返回其 fields；否则返回 None。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        remaining = deadline - time.time()
        if remaining <= 0:
            break
        try:
            mid, _, _, payload = recv_frame(sock, min(remaining, 5.0))
        except Exception:
            continue
        if mid == expect_msg_id:
            return pb_parse(payload)
        if collect_others is not None:
            collect_others.append(mid)
    return None


def scenario_hot_reload(rep, sock, ann_path):
    print("\n=== 场景 D：热加载（改文件后 ≤60s 收到 0x1022）===")
    # 先清空积压帧，避免读到历史推送而"提前返回"（详见 drain_pending 注释）
    drain_pending(sock)
    print("      （等待 60s 定时器，最长 75s…）")
    write_announcements(ann_path, [
        make_announcement(1, "开服公告", "内容已更新-壹",
                          "2026-09-01T10:00:00+08:00"),
        make_announcement(2, "版本更新说明", "新增公告系统",
                          "2026-09-20T18:30:00+08:00"),
        make_announcement(4, "新公告", "第四条", "2026-09-21T09:00:00+08:00"),
        make_announcement(3, "维护预告（已下线）", "不下发",
                          "2026-09-10T09:00:00+08:00", enabled=False),
    ])
    push = wait_for_push(sock, MSG_ANNOUNCEMENT_CHANGED, 75.0)
    if push is None:
        rep.add("D/收到 0x1022 推送", False, "75s 内未收到 AnnouncementChangedPush")
        return None
    rev = pb_get_int(push, 1, 0)
    cnt = pb_get_int(push, 2, 0)
    rep.add("D/收到 0x1022 推送", True, "revision=%d enabled_count=%d" % (rev, cnt))
    rep.add("D/revision 递增为 2", rev == 2, "revision=%d（期望 2）" % rev)
    rep.add("D/enabled_count = 3（3 条 enabled）", cnt == 3, "enabled_count=%d" % cnt)

    # 收到推送后再拉一次，验证内容已更新
    mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 2))
    items = [pb_parse(x) for x in pb_get_all_bytes(f, 4)]
    rep.add("D/拉取到新内容（3 条）", len(items) == 3, "items=%d（期望 3）" % len(items))
    if items:
        newest = pb_get_int(items[0], 1, 0)
        rep.add("D/按 publish_at 倒序，最新的是 id=4",
                newest == 4, "首条 id=%d（期望 4）" % newest)
    return rev


def scenario_touch(rep, sock, ann_path, prev_revision):
    print("\n=== 场景 E：touch（mtime 变、内容不变）→ 不推送 ===")
    # 场景 D 的推送可能仍有残留（如推送了多次），先清空
    drain_pending(sock)
    print("      （等待下一个 60s 周期，最长 75s…）")
    with open(ann_path, "a", encoding="utf-8") as fh:
        fh.write("\n")  # 只改 mtime 与尾部空白，JSON 内容语义不变
    others = []
    push = wait_for_push(sock, MSG_ANNOUNCEMENT_CHANGED, 75.0, collect_others=others)
    rep.add("E/touch 不推送 0x1022", push is None,
            "%s" % ("未收到推送（符合预期）" if push is None
                    else "意外收到 revision=%d" % pb_get_int(push, 1, 0)))
    mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 3))
    rev = pb_get_int(f, 3, 0)
    rep.add("E/touch 不递增 revision", rev == prev_revision,
            "revision=%d（期望保持 %d）" % (rev, prev_revision))


def scenario_broken_json(rep, sock, ann_path, prev_revision, srv=None):
    print("\n=== 场景 F：改坏 JSON → 保留旧表 + 不推送 ===")
    drain_pending(sock)
    print("      （等待下一个 60s 周期，最长 75s…）")
    write_text(ann_path, "{ this is not valid json ")
    others = []
    push = wait_for_push(sock, MSG_ANNOUNCEMENT_CHANGED, 75.0, collect_others=others)
    rep.add("F/坏 JSON 不推送 0x1022", push is None,
            "%s" % ("未收到推送（符合预期）" if push is None else "意外收到推送"))
    mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 4))
    rev = pb_get_int(f, 3, 0)
    items = [pb_parse(x) for x in pb_get_all_bytes(f, 4)]
    rep.add("F/坏 JSON 后 revision 不变", rev == prev_revision,
            "revision=%d（期望保持 %d）" % (rev, prev_revision))
    rep.add("F/坏 JSON 后旧表保留（仍 3 条）", len(items) == 3,
            "items=%d（期望 3）" % len(items))

    # ★A2：方案书 6.3 要求"保留旧表 + **告警**"。只断言结果无法证明告警真的
    #   发出去了；而"解析失败但玩家毫无察觉"是运维最难排查的一类故障。
    if srv is None:
        rep.skip("F/坏 JSON 有告警日志", "非自管模式拿不到服务器 stdout")
    else:
        rep.add("F/坏 JSON 有告警日志（保留旧表）",
                srv.wait_log("keeping previous table"),
                "日志应含 'keeping previous table'")


def scenario_unlogged(rep, host, port, tls, ann_path):
    print("\n=== 场景 I：broadcastGlobal 投递范围 ===")
    # 只做 TCP 连接 + 版本校验，**不登录** → 不在世界房 → 收不到 0x1022
    raw = connect(host, port, tls)
    do_version_check(raw, "1.0.0")
    write_announcements(ann_path, [
        make_announcement(9, "范围测试公告", "仅已登录玩家可见",
                          "2026-09-22T10:00:00+08:00"),
    ])
    print("      （等待 60s 定时器，最长 75s…）")
    got = wait_for_push(raw, MSG_ANNOUNCEMENT_CHANGED, 75.0)
    rep.add("I/未登录连接收不到 0x1022", got is None,
            "%s" % ("未收到（符合预期）" if got is None else "意外收到推送"))
    raw.close()


def scenario_limits(rep, srv, host, port, tls, ann_path):
    """
    场景 G/H：content 码点截断 + 生效条目 50 条上限。

    ★为什么用**重启**而不是热加载验证：这两条约束在**加载期**生效，
      若走热加载需再等 60s 定时器；重启一次只需几秒，且更贴近"首次加载"
      这一真实路径。
    """
    print("\n=== 场景 G/H：content 截断（4096 码点）与 50 条上限 ===")
    srv.stop()
    wait_port_free(port)

    # 60 条 enabled；最新的一条 content 为 4200 个汉字（应被截到 4096）
    long_content = "字" * 4200
    items = [make_announcement(9999, "超长公告", long_content,
                               "2026-12-31T23:59:59+08:00")]
    for i in range(1, 60):
        items.append(make_announcement(
            i, "公告%d" % i, "内容%d" % i,
            "2026-09-%02dT10:00:00+08:00" % ((i % 28) + 1)))
    write_announcements(ann_path, items)

    srv.start()
    try:
        email = "s3g%d@test.com" % (int(time.time() * 1000) % 1000000)
        sock, pid = register_login(host, port, email, "Passw0rd1", tls)
        mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 1))
        parsed = [pb_parse(x) for x in pb_get_all_bytes(f, 4)]
        rep.add("H/生效条目超 50 → 截断为 50", len(parsed) == 50,
                "items=%d（期望 50）" % len(parsed))
        if parsed:
            first = parsed[0]
            fid = pb_get_int(first, 1, 0)
            rep.add("H/截断后保留 publish_at 最新的（id=9999）",
                    fid == 9999, "首条 id=%d（期望 9999）" % fid)
            c = pb_get_str(first, 3)
            try:
                n_cps = len(c)
            except Exception:
                n_cps = -1
            rep.add("G/超长 content 按**码点**截断到 4096（下发仍是合法 UTF-8）",
                    n_cps == 4096, "content 码点数=%d（期望 4096，原 4200）" % n_cps)
        sock.close()

        # ★A2：方案书 6.3 的"截断并**告警**""超限并**告警**"。
        #   这两条都是**静默的数据丢失**——运维写了 60 条公告、系统悄悄丢掉
        #   10 条，或 4200 字的公告被截到 4096 字，若没有日志运维完全无从察觉。
        #   告警是唯一的可观测出口，必须断言。
        if srv is None:
            rep.skip("G/截断有告警日志", "非自管模式拿不到服务器 stdout")
            rep.skip("H/超 50 条有告警日志", "非自管模式拿不到服务器 stdout")
        else:
            rep.add("G/截断有告警日志（content truncated）",
                    srv.wait_log("content truncated for"),
                    "日志应含 'content truncated for N item(s)'")
            rep.add("H/超 50 条有告警日志（exceed limit）",
                    srv.wait_log("enabled items exceed limit, dropped"),
                    "日志应含 'enabled items exceed limit, dropped N'")
    except Exception as e:
        rep.add("G/H 体积约束验证", False, str(e))

    # 复原为原公告文件，供后续场景继续使用
    write_announcements(ann_path, [
        make_announcement(1, "开服公告", "欢迎来到三国杀身份局！",
                          "2026-09-01T10:00:00+08:00"),
        make_announcement(2, "版本更新说明", "新增公告系统",
                          "2026-09-20T18:30:00+08:00"),
        make_announcement(3, "维护预告（已下线）", "这条 enabled=false",
                          "2026-09-10T09:00:00+08:00", enabled=False),
    ])


def scenario_extreme_volume(rep, srv, host, port, tls, ann_path):
    """★A1：方案书 6.3「50 条（**每条取 4096 字符上限**）时 0x1020 正常返回」。

    为什么必须单独测：场景 H 虽然也有 60 条，但**只有第一条**是长文本，
    整体约 12KB——离 `server.max_message_size`（1048576）的硬限制还差两个数量级。
    方案书 6.2 第 8 条的核心风险恰恰是"Rsp 是**单帧**返回，受该上限约束"：
    真正会失败的场景是"大量**长**公告"，而它一次都没被验证过。
    本用例构造 50 条 × 4096 汉字 ≈ 600KB（压缩前），把这条边界真正压到。
    """
    print("\n=== 场景 K：极端体积（50 条 × 每条 4096 字符 ≈ 600KB）===")
    srv.stop()
    wait_port_free(port)

    body = "字" * 4096
    items = [make_announcement(i, "公告%d" % i, body,
                               "2026-09-%02dT10:00:00+08:00" % ((i % 28) + 1))
             for i in range(1, 51)]
    write_announcements(ann_path, items)

    srv.start()
    try:
        email = "s3k%d@test.com" % (int(time.time() * 1000) % 1000000)
        sock, pid = register_login(host, port, email, "Passw0rd1", tls)
        mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 1),
                         timeout=30.0)
        if mid != MSG_ANNOUNCEMENT_LIST:
            rep.add("K/极端体积（50×4096）0x1020 正常返回", False,
                    "msgId=0x%04X（未收到响应）" % mid)
            sock.close()
            return
        code = pb_get_int(f, 2, 0)
        rep.add("K/极端体积（50×4096）0x1020 正常返回 code=0", code == 0,
                "code=%d" % code)
        parsed = [pb_parse(x) for x in pb_get_all_bytes(f, 4)]
        rep.add("K/50 条全部下发（未因体积被截断）", len(parsed) == 50,
                "items=%d（期望 50）" % len(parsed))
        all_4096 = all(len(pb_get_str(x, 3)) == 4096 for x in parsed)
        rep.add("K/每条 content 均为 4096 码点（合法 UTF-8，未切半）", all_4096,
                "全部 4096 码点=%s" % all_4096)
        sock.close()
    except Exception as e:
        rep.add("K/极端体积验证", False, str(e))


def scenario_no_online(rep, srv, host, port, tls, ann_path, prev_revision):
    """★A3：方案书 6.3「0 人在线时为静默 no-op，不报错」。

    判据三件事：
      ① 改公告后等满一个 60s 周期，服务**不崩、不报错**（进程存活、端口可连）；
      ② `broadcastGlobal` 无接收者时直接 return（框架 galaxy_service.cpp:
         get_world_room_players() 为空即 return），不写任何日志、不抛异常；
      ③ `revision` **照常推进**——0 人在线只是"没人收到推送"，
         版本号语义不能因为没人在线就停摆，否则第一个上线的玩家会拿到旧版本。
    """
    print("\n=== 场景 L：0 人在线推送（静默 no-op）===")
    # 前置：本函数由调用方保证**所有客户端连接已关闭**
    write_announcements(ann_path, [
        make_announcement(101, "零在线公告", "无人在线时也应正常加载",
                          "2026-09-23T10:00:00+08:00"),
    ])
    print("      （0 人在线，等待 60s 定时器，最长 75s…）")
    time.sleep(75)

    # ① 服务仍存活
    alive = (srv.proc is not None and srv.proc.poll() is None)
    rep.add("L/0 人在线推送后服务仍存活", alive,
            "进程状态：%s" % ("存活" if alive else "已退出"))
    try:
        probe = connect(host, port, tls)
        probe.close()
        rep.add("L/0 人在线推送后端口仍可连接", True, "TCP 连接正常")
    except Exception as e:
        rep.add("L/0 人在线推送后端口仍可连接", False, str(e))
        return

    # ②③ 新客户端拉到的是新内容且 revision 已推进
    try:
        email = "s3l%d@test.com" % (int(time.time() * 1000) % 1000000)
        sock, pid = register_login(host, port, email, "Passw0rd1", tls)
        mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 1))
        items = [pb_parse(x) for x in pb_get_all_bytes(f, 4)]
        rep.add("L/0 人在线时也完成了加载（拉到新公告 id=101）",
                len(items) == 1 and pb_get_int(items[0], 1, 0) == 101,
                "items=%d 首条 id=%s（期望 1 条 / 101）"
                % (len(items), pb_get_int(items[0], 1, 0) if items else "无"))
        rev = pb_get_int(f, 3, 0)
        rep.add("L/revision 照常推进（0 人在线不停摆）", rev > prev_revision,
                "revision=%d（期望 > %d）" % (rev, prev_revision))
        sock.close()
    except Exception as e:
        rep.add("L/0 人在线后新客户端拉取", False, str(e))


def scenario_bad_time(rep, sock, ann_path):
    print("\n=== 场景 J：publish_at 解析失败 → 置 0，整表照常加载 ===")
    # ★必须 drain：场景 I 改过公告（id=9）并触发了一次推送，而 I 用的是
    #   未登录连接、收不到；那批推送会积压在**本 sock** 的缓冲区里。
    #   不 drain 的话 wait_for_push 会立刻读到旧推送并返回，导致拉到的是
    #   场景 I 的旧表（publish_at=1790042400000）而不是本场景的 id=77。
    drain_pending(sock)
    write_announcements(ann_path, [
        make_announcement(77, "时间格式错误", "整表仍应加载成功", "not-a-time"),
    ])
    print("      （等待 60s 定时器，最长 75s…）")
    push = wait_for_push(sock, MSG_ANNOUNCEMENT_CHANGED, 75.0)
    rep.add("J/时间格式错误不阻断整表加载（收到推送即证明加载成功）",
            push is not None,
            "%s" % ("收到推送" if push is not None else "75s 内未收到"))
    if push is not None:
        mid, f = req_rsp(sock, MSG_ANNOUNCEMENT_LIST, pb_uint_field(1, 5))
        items = [pb_parse(x) for x in pb_get_all_bytes(f, 4)]
        if items:
            # 先确认拉到的确实是本场景写入的 id=77（防止读到旧表却误判为通过）
            aid = pb_get_int(items[0], 1, 0)
            rep.add("J/拉取到本场景写入的公告（id=77）", aid == 77,
                    "id=%d（期望 77）" % aid)
            # ★proto3 默认值坑（第四次）：publish_at=0 是类型默认值，
            #   **不产生字节**，字段根本不存在，必须用缺省 0 读取；
            #   用 -1 当哨兵会读成 -1 而误判失败。
            pat = pb_get_int(items[0], 4, 0)
            rep.add("J/publish_at 置 0", pat == 0, "publish_at=%d（期望 0）" % pat)


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server-bin", default="")
    ap.add_argument("--cwd", default="")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--tls", action="store_true")
    ap.add_argument("--no-manage", action="store_true")
    args = ap.parse_args()

    rep = Report()
    manage = not args.no_manage
    if manage and (not args.server_bin or not args.cwd):
        print("错误：自管模式需要 --server-bin 与 --cwd；或加 --no-manage")
        return 2

    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json") if manage else ""
    ann_path = os.path.join(args.cwd, "config", "announcements.json") if manage else ""
    backup_cfg = cfg_path + ".bak" if manage else ""
    backup_ann = ann_path + ".bak" if manage else ""

    if manage:
        if os.path.exists(cfg_path):
            shutil.move(cfg_path, backup_cfg)
        if os.path.exists(ann_path):
            shutil.move(ann_path, backup_ann)
        write_json(cfg_path, {
            "debug_tools": True,
            "version": {"min_client_version": "1.0.0",
                        "reject_prerelease": True,
                        "min_client_version_beta": "1.0.0-beta.1"},
            "nickname": {
                "change_cooldown_days": 7,
                "filter_words_file": "config/filter_words.txt",
                "registry_file": "data/sgs_nickname_registry.tsv",
                "hot_reload_ms": 60000,
            },
            "announcements": {
                "file": "config/announcements.json",
                "max_items": 50,
                "max_content_chars": 4096,
            },
        })
        # 初始公告：3 条，其中 1 条 disabled
        write_announcements(ann_path, [
            make_announcement(1, "开服公告", "欢迎来到三国杀身份局！",
                              "2026-09-01T10:00:00+08:00"),
            make_announcement(2, "版本更新说明", "新增公告系统",
                              "2026-09-20T18:30:00+08:00"),
            make_announcement(3, "维护预告（已下线）", "这条 enabled=false",
                              "2026-09-10T09:00:00+08:00", enabled=False),
        ])
        print("已写入临时配置：%s" % cfg_path)
        print("已写入公告文件：%s" % ann_path)

    srv = Server(args.server_bin, args.cwd, args.host, args.port) if manage else None
    try:
        if manage:
            srv.start()
            print("服务器已启动\n")

        email = "s3a%d@test.com" % (int(time.time() * 1000) % 1000000)
        try:
            sock, pid = register_login(args.host, args.port, email, "Passw0rd1", args.tls)
        except Exception as e:
            rep.add("注册+登录", False, str(e))
            return 1
        rep.add("注册+登录成功", pid > 0, "player_id=%d" % pid)

        rev = scenario_pull(rep, sock)
        scenario_bad_request(rep, sock)
        rev2 = scenario_hot_reload(rep, sock, ann_path)
        if rev2 is None:
            rev2 = 2
        scenario_touch(rep, sock, ann_path, rev2)
        scenario_broken_json(rep, sock, ann_path, rev2, srv)
        if manage:
            scenario_unlogged(rep, args.host, args.port, args.tls, ann_path)
        scenario_bad_time(rep, sock, ann_path)

        # ★A3：0 人在线推送。必须先关掉所有客户端连接（含场景 I 的未登录连接
        #   已自行关闭），才能构造出"0 人在线"。
        if manage:
            sock.close()
            sock = None
            time.sleep(1)
            scenario_no_online(rep, srv, args.host, args.port, args.tls,
                               ann_path, rev2)
        else:
            rep.skip("L/0 人在线推送（静默 no-op）",
                     "需自管模式才能确认服务器进程状态与重启；"
                     "结论见文档 9.11 的人工审查")

        try:
            if sock is not None:
                sock.close()
        except Exception:
            pass

        # G/H/K 需要重启服务器（会断开上面所有连接），故放最后
        if manage:
            scenario_limits(rep, srv, args.host, args.port, args.tls, ann_path)
            scenario_extreme_volume(rep, srv, args.host, args.port, args.tls,
                                    ann_path)
    finally:
        if manage:
            try:
                srv.stop()
            except Exception:
                pass
            wait_port_free(args.port)
            if os.path.exists(backup_cfg):
                shutil.move(backup_cfg, cfg_path)
            if os.path.exists(backup_ann):
                shutil.move(backup_ann, ann_path)
            print("\n（已恢复原配置与公告文件）")

    print("\n" + "=" * 60)
    print("结果：%d/%d 通过" % (rep.passed, rep.total))
    if rep.skipped:
        print("跳过 %d 项（条件不满足，详见文档第 9 章人工审查结论）：%s"
              % (len(rep.skipped), "、".join(rep.skipped)))
    if rep.ok():
        print("S3 公告系统测试通过。")
        return 0
    print("存在失败用例，请检查上方 FAIL 项。")
    return 1


if __name__ == "__main__":
    sys.exit(main())
