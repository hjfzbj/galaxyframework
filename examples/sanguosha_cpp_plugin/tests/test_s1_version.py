#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S1 阶段 · 客户端版本验证 黑盒测试（方案书 4.3）

覆盖：
  A. 生产模式（reject_prerelease=true）的正式版门禁与非法串拒绝
  B. beta 模式（reject_prerelease=false）的预发布门禁语义
  C. 版本被拒后的连接行为（先收到响应再断链 / 无法发 0x0010+）
  D. 0x1008 ServerVersions 查询
  E. 配置非法值 → 服务器启动失败（fail-fast）

用法（推荐：脚本自管服务器生命周期）：
  python3 tests/test_s1_version.py --server-bin <galaxy_server路径> --cwd <运行时目录>

若你已手动启动了服务器（只想跑协议用例，不切换配置）：
  python3 tests/test_s1_version.py --no-manage

说明：自管模式下脚本会备份并临时改写 <cwd>/config/sanguosha.json，
      结束后自动恢复（异常也会恢复）。
"""
import argparse
import json
import os
import re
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


def pb_parse(data):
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
            fields[field_no] = val
        elif wire == 2:
            length, shift = 0, 0
            while i < n:
                b = data[i]; i += 1
                length |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields[field_no] = data[i:i + length]
            i += length
        elif wire == 5:
            fields[field_no] = data[i:i + 4]; i += 4
        elif wire == 1:
            fields[field_no] = data[i:i + 8]; i += 8
        else:
            break
    return fields


def pb_get_int(fields, no, default=0):
    v = fields.get(no)
    if isinstance(v, int):
        return v
    if isinstance(v, (bytes, bytearray)) and len(v) <= 8:
        return int.from_bytes(v, "little")
    return default


def pb_get_str(fields, no, default=""):
    v = fields.get(no)
    return v.decode("utf-8", errors="replace") if isinstance(v, (bytes, bytearray)) else default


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
        """不计入总数：条件不满足（如非自管模式拿不到服务器日志）时明确跳过。"""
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


# ---------------------------------------------------------------------------
# 连接与版本校验
# ---------------------------------------------------------------------------
MSG_VERSION_CHECK = 0x0002
MSG_REGISTER = 0x0011
MSG_LOGIN = 0x0010
MSG_SERVER_VERSIONS = 0x1008
ERR_VERSION_REJECTED = 4
ERR_MSG_INTERCEPTED = 3


def connect(host, port, tls=False):
    s = socket.create_connection((host, port), timeout=10)
    if tls:
        import ssl
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        s = ctx.wrap_socket(s)
    return s


def do_version_check(host, port, version, tls=False, timeout=10.0):
    """发 0x0002 版本校验。返回 (accepted, resp_fields, sock)。

    ★框架**放行与拒绝都会发 VersionCheckResponse**（源码
    src/net/session.cpp: handle_version_check）：
      - ok     -> send_version_check_response(true, 0, "ok")，phase 进 Phase2
      - 拒绝   -> 先发 {success=false, error_code=4} 再 close(kVersionRejected)
    故无论放行与否都必须读掉这一帧，否则后续 recv_frame 会先读到它。
    """
    sock = connect(host, port, tls)
    try:
        payload = pb_string_field(1, version)
        sock.sendall(encode_frame(MSG_VERSION_CHECK, payload))
        try:
            msg_id, _, _, resp = recv_frame(sock, timeout)
        except (socket.timeout, ConnectionError, ValueError):
            # 框架总会回一帧，收不到即异常，不能假定"没响应=放行"。
            return False, {"_error": "no VersionCheckResponse"}, sock
        if msg_id != MSG_VERSION_CHECK:
            return False, {"_error": "msgId=0x%04X" % msg_id}, sock
        f = pb_parse(resp)
        accepted = bool(pb_get_int(f, 1, 0))
        return accepted, f, sock
    except Exception:
        try:
            sock.close()
        except Exception:
            pass
        raise


def version_check_raw(host, port, payload, tls=False, timeout=10.0):
    """发 0x0002，payload 为**原始字节**（传 b"" 可构造真 0 字节请求）。

    返回 (got_response, accepted, fields, sock)。

    ★为什么必须能拿到 got_response（方案书 4.2 / 4.3 第 4 条）：
      0x0002 走框架内建路由、不经 onBeforeMessage，故**空 payload 也应照常进钩子**。
      但"进钩子被拒"与"被协议层丢弃"在"是否放行"上都表现为 False，无法区分；
      二者的**唯一可观测差异是"有没有收到 VersionCheckResponse"**：
        - 进钩子 → 钩子返回 0 → 框架先发 {success=false, error_code=4} 再断链 → **有回包**
        - 被协议层丢弃 → 直接 close()，**无任何回包**
      因此必须断言"收到了回包"才能证明拒绝原因是"非法串"而非"被协议层丢弃"。

    ★为什么空串要用 b"" 而不是 pb_string_field(1, "")：
      proto3 下空 string 字段值等于类型默认值，**不产生任何字节**；
      pb_string_field(1, "") 会产出 0x0A 0x00 共 **2 字节**，并非真正的 0 字节请求。
      方案书点名的是 0 字节场景，故此处直接发原始空字节。
    """
    sock = connect(host, port, tls)
    try:
        sock.sendall(encode_frame(MSG_VERSION_CHECK, payload))
        try:
            msg_id, _, _, resp = recv_frame(sock, timeout)
        except (socket.timeout, ConnectionError, ValueError):
            return False, False, {"_error": "no VersionCheckResponse"}, sock
        if msg_id != MSG_VERSION_CHECK:
            return False, False, {"_error": "msgId=0x%04X" % msg_id}, sock
        f = pb_parse(resp)
        return True, bool(pb_get_int(f, 1, 0)), f, sock
    except Exception:
        try:
            sock.close()
        except Exception:
            pass
        raise


def version_check_only(host, port, version, tls=False):
    """只关心放行结果，用完即关连接。"""
    try:
        accepted, fields, sock = do_version_check(host, port, version, tls)
        try:
            sock.close()
        except Exception:
            pass
        return accepted, fields
    except Exception as e:
        return False, {"_error": str(e)}


def read_core_version(plugin_root):
    for rel in ("sgs_core/include/sgs/version.h",):
        path = os.path.join(plugin_root, rel)
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8") as f:
                text = f.read()
            m = re.search(r'#define\s+SGS_CORE_VERSION\s+"([^"]+)"', text)
            if m:
                return m.group(1)
    return None


def read_protocol_version(plugin_root):
    path = os.path.join(plugin_root, "sgs_core", "include", "sgs", "version.h")
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
        m = re.search(r'#define\s+SGS_PROTOCOL_VERSION\s+"([^"]+)"', text)
        if m:
            return m.group(1)
    return None


# ---------------------------------------------------------------------------
# 服务器生命周期管理
# ---------------------------------------------------------------------------
class Server(object):
    """启动/停止 galaxy_server，并把 stdout+stderr 收集到内存供日志断言。

    ★为什么必须收集日志：方案书 4.3 第 4 条要求"非法版本串被拒绝**且日志记录**"，
      只断言"被拒绝"无法区分"钩子拒绝"与"日志被降级/删除"。本类与 S0 脚本
      的 Server 同构（线程泵读 stdout），保证两个阶段的日志断言能力一致。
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

    def start(self, timeout=30.0, expect_ready=True):
        self.log_lines = []
        self.proc = subprocess.Popen(
            [self.server_bin], cwd=self.cwd,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            creationflags=(subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0),
        )
        self._thread = threading.Thread(target=self._pump, daemon=True)
        self._thread.start()
        if not expect_ready:
            return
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

    def wait_exit(self, timeout=30.0):
        """等待进程自行退出（用于"启动即中止"的负面用例）。"""
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                time.sleep(0.5)      # 给日志泵一点收尾时间
                return self.proc.returncode
            time.sleep(0.3)
        return None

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

    def has_log(self, needle):
        return needle in self.log_text()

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


def write_config(cfg_path, cfg):
    with open(cfg_path, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)


# ---------------------------------------------------------------------------
# 各场景用例
# ---------------------------------------------------------------------------
def scenario_production(rep, host, port, tls, srv=None):
    print("\n=== 场景 A：生产模式（min=1.0.0, reject_prerelease=true）===")
    cases = [
        ("0.9.0", False, "低于最低版本 → 拒绝"),
        ("1.0.0", True, "等于最低版本 → 放行"),
        ("1.0.1", True, "高于最低版本 → 放行"),
        ("2.0.0", True, "大版本高于 → 放行"),
        ("1.0.0+build.x", True, "build 元数据不参与比较 → 等价 1.0.0 放行"),
        ("1.0.0-beta.1", False, "预发布版本：生产模式直接拒绝"),
        ("1.0.0-rc.1", False, "预发布版本（rc）：生产模式直接拒绝"),
    ]
    for ver, expect, desc in cases:
        ok, _ = version_check_only(host, port, ver, tls)
        rep.add("A/%s %s" % (ver, desc), ok == expect,
                "期望 %s，实际 %s" % ("放行" if expect else "拒绝", "放行" if ok else "拒绝"))

    print("\n--- 非法版本串（一律拒绝 + 日志记录 + 确认进钩子）---")
    # ★四项断言缺一不可（方案书 4.2 / 4.3 第 4 条）：
    #   ① 被拒绝；② **收到了 VersionCheckResponse**（证明请求进了钩子，
    #      而不是被协议层当空 payload 丢弃）；③ error_code=4；④ 服务端记日志。
    bad = ["abc", "", "1.x.2", "01.2.3", "1.0", "1.2.3.4", "1.0.0-", "1.0.0-beta.01"]
    for ver in bad:
        label = ver if ver else "<空串/0字节>"
        # 空串发**真 0 字节**；其余按正常 string 字段编码。
        payload = b"" if ver == "" else pb_string_field(1, ver)
        got_resp, ok, fields, sock = version_check_raw(host, port, payload, tls)
        try:
            rep.add("A/非法串 '%s' 被拒绝" % label, ok is False,
                    "实际 %s（期望 拒绝）" % ("放行" if ok else "拒绝"))
            rep.add("A/非法串 '%s' 收到 VersionCheckResponse（证明进钩子）" % label,
                    got_resp is True,
                    "%s（期望 收到回包；无回包说明被协议层丢弃而非钩子拒绝）"
                    % ("收到回包" if got_resp else "无回包 %s" % fields.get("_error", "")))
            rep.add("A/非法串 '%s' error_code=4" % label,
                    pb_get_int(fields, 2, -1) == ERR_VERSION_REJECTED,
                    "error_code=%s（期望 4）" % pb_get_int(fields, 2, -1))
            if srv is None:
                rep.skip("A/非法串 '%s' 日志记录" % label,
                         "非自管模式拿不到服务器 stdout，改为人工审查（见文档第 9 章）")
            else:
                needle = "invalid version string '%s'" % ver
                rep.add("A/非法串 '%s' 日志记录" % label,
                        srv.wait_log(needle),
                        "日志应含 %s（服务端记 '<串>' 与来源 IP）" % needle)
        finally:
            try:
                sock.close()
            except Exception:
                pass

    print("\n--- 被拒后连接行为 ---")
    accepted, fields, sock = do_version_check(host, port, "0.9.0", tls)
    try:
        rep.add("A/被拒时收到 VersionCheckResponse 且 error_code=4",
                (not accepted) and pb_get_int(fields, 2, -1) == ERR_VERSION_REJECTED,
                "success=%s error_code=%s" % (bool(pb_get_int(fields, 1, 0)), pb_get_int(fields, 2, -1)))
        # 方案书 4.3 第 5 条要求断言完整响应 {success=false, error_code=4,
        # message="version rejected"}。message 由框架固定写入（session.cpp:332），
        # 插件无法自定义，断言它可防止框架侧文案变更未被察觉。
        rep.add("A/被拒响应 message='version rejected'",
                pb_get_str(fields, 3, "") == "version rejected",
                "message='%s'（期望 'version rejected'）" % pb_get_str(fields, 3, ""))
        # 再发 0x0010+（注册）应无任何响应
        try:
            sock.sendall(encode_frame(MSG_REGISTER, pb_string_field(1, "a@b.com") + pb_string_field(2, "Sgs@12345")))
            sock.settimeout(3.0)
            _ = recv_frame(sock, 3.0)
            got = True
        except (socket.timeout, ConnectionError, ValueError):
            got = False
        rep.add("A/被拒连接无法发送 0x0010+（无任何响应）", got is False,
                "实际 %s（期望 无响应/超时）" % ("收到响应" if got else "无响应"))
    finally:
        try:
            sock.close()
        except Exception:
            pass


def scenario_beta(rep, host, port, tls):
    print("\n=== 场景 B：beta 模式（reject_prerelease=false, min_beta=1.0.0-beta.1）===")
    cases = [
        ("1.0.0-beta.1", True, "等于 beta 门槛 → 放行"),
        ("1.0.0-beta.2", True, "高于 beta 门槛 → 放行"),
        ("1.0.0-beta.10", True, "beta.10 > beta.1（数值比较，非字典序）→ 放行"),
        ("1.0.0-beta", False, "beta < beta.1（标识符更少者更小）→ 拒绝"),
        ("1.0.0-beta.0", False, "beta.0 < beta.1 → 拒绝"),
        ("1.0.0-alpha.9", False, "alpha < beta → 拒绝"),
        ("1.0.0", True, "正式版在 beta 模式仍走 min_client_version → 放行"),
        ("0.9.0", False, "正式版低于 min_client_version → 拒绝"),
    ]
    for ver, expect, desc in cases:
        ok, _ = version_check_only(host, port, ver, tls)
        rep.add("B/%s %s" % (ver, desc), ok == expect,
                "期望 %s，实际 %s" % ("放行" if expect else "拒绝", "放行" if ok else "拒绝"))


def scenario_versions_query(rep, host, port, tls, core_ver, proto_ver):
    print("\n=== 场景 C：0x1008 ServerVersions 查询 ===")
    # 先注册+登录（S0 流程）
    email = "s1_%d@test.com" % int(time.time())
    password = "Sgs@12345"

    sock = connect(host, port, tls)
    try:
        sock.sendall(encode_frame(MSG_VERSION_CHECK, pb_string_field(1, "1.0.0")))
        # ★放行时框架也发 VersionCheckResponse{success=true}（session.cpp），
        #   必须先读掉，否则下面 recv_frame 会先读到它（误判成注册响应）。
        mid_vc, _, _, resp_vc = recv_frame(sock, 10.0)
        if mid_vc != MSG_VERSION_CHECK:
            rep.add("C/版本校验放行并收到响应", False,
                    "收到 msgId=0x%04X（期望 0x0002）" % mid_vc)
            return
        vf = pb_parse(resp_vc)
        rep.add("C/版本校验放行并收到 success=true", bool(pb_get_int(vf, 1, 0)),
                "success=%s error_code=%s" % (pb_get_int(vf, 1, 0), pb_get_int(vf, 2, -1)))
        if not pb_get_int(vf, 1, 0):
            return

        sock.sendall(encode_frame(MSG_REGISTER,
                                  pb_string_field(1, email) + pb_string_field(2, password)))
        mid, _, _, resp = recv_frame(sock, 10.0)
        if mid != MSG_REGISTER:
            rep.add("C/注册", False, "收到 msgId=0x%04X（期望 0x0011）" % mid)
            return
        rf = pb_parse(resp)
        # ★框架消息是 proto3：error_code=0（成功）是类型默认值，**不产生任何字节**，
        #   故"字段不存在"就等于成功。必须用缺省 0 读取，用 -1 做哨兵会把
        #   成功误判成失败（这与 0x1008 不同——本插件的 0x1008 无条件写 req_id/code）。
        reg_err = pb_get_int(rf, 1, 0)
        if reg_err != 0:
            rep.add("C/注册", False, "error_code=%s" % reg_err)
            return
        rep.add("C/注册", True, "error_code=%s（缺省 0 即成功）" % reg_err)

        sock.sendall(encode_frame(MSG_LOGIN,
                                  pb_string_field(1, email) + pb_string_field(2, password)))
        mid, _, _, resp = recv_frame(sock, 10.0)
        lf = pb_parse(resp)
        player_id = pb_get_int(lf, 4, 0)
        login_err = pb_get_int(lf, 1, 0)
        rep.add("C/登录成功", login_err == 0 and player_id > 0,
                "error_code=%s player_id=%s" % (login_err, player_id))

        # 0x1008 正常查询
        req = pb_uint_field(1, 1)
        sock.sendall(encode_frame(MSG_SERVER_VERSIONS, req))
        mid, _, _, resp = recv_frame(sock, 10.0)
        rep.add("C/0x1008 回包 msgId 正确", mid == MSG_SERVER_VERSIONS,
                "实际 0x%04X" % mid)
        f = pb_parse(resp)
        got_core = pb_get_str(f, 3, "")
        got_proto = pb_get_str(f, 4, "")
        got_server = pb_get_str(f, 5, "")
        got_min = pb_get_str(f, 6, "")
        rep.add("C/0x1008 req_id 回显=1", pb_get_int(f, 1, -1) == 1,
                "req_id=%s" % pb_get_int(f, 1, -1))
        rep.add("C/0x1008 code=0", pb_get_int(f, 2, -1) == 0, "code=%s" % pb_get_int(f, 2, -1))
        rep.add("C/0x1008 sgs_core_version 与源码一致",
                core_ver is None or got_core == core_ver,
                "服务端='%s' 源码='%s'" % (got_core, core_ver))
        rep.add("C/0x1008 sgs_protocol_version 与源码一致",
                proto_ver is None or got_proto == proto_ver,
                "服务端='%s' 源码='%s'" % (got_proto, proto_ver))
        rep.add("C/0x1008 server_version 非空（框架版本）", got_server != "",
                "server_version='%s'" % got_server)
        rep.add("C/0x1008 min_client_version 非空", got_min != "",
                "min_client_version='%s'" % got_min)

        # 空 payload → onBeforeMessage 拦截，回错误码 3
        sock.sendall(encode_frame(MSG_SERVER_VERSIONS, b""))
        try:
            mid, _, _, resp = recv_frame(sock, 10.0)
            # 拦截响应：用原 msgId 回包，payload = 4 字节 BE 错误码
            code = struct.unpack("!i", resp[:4])[0] if len(resp) >= 4 else -1
            rep.add("C/空 payload 被拦截回错误码 3", code == ERR_MSG_INTERCEPTED,
                    "错误码=%s（期望 3）" % code)
        except (socket.timeout, ConnectionError, ValueError) as e:
            rep.add("C/空 payload 被拦截回错误码 3", False, "未收到响应: %s" % e)
    finally:
        try:
            sock.close()
        except Exception:
            pass


def scenario_bad_config(rep, server_bin, cwd, cfg_path, host, port):
    print("\n=== 场景 D：配置非法值 → 服务器启动失败（fail-fast）===")
    if not server_bin or not os.path.exists(server_bin):
        rep.add("D/min_client_version 非法 → 启动失败", False,
                "未提供 --server-bin 或路径不存在，跳过")
        return
    bad_cfg = {"debug_tools": True, "version": {"min_client_version": "not-a-version"}}
    write_config(cfg_path, bad_cfg)
    srv = Server(server_bin, cwd, host, port)
    code = None
    try:
        # expect_ready=False：进程预期**立即中止**，不要等端口就绪。
        srv.start(timeout=8.0, expect_ready=False)
        code = srv.wait_exit(timeout=8.0)
    finally:
        srv.stop()
    # ★判据是"非 0 退出 + FATAL 日志"，**不要只认数字**：
    #   实测 Linux=134（128+SIGABRT=6）；Windows/UCRT64=3221226505（0xC0000409）。
    #   不同 CRT/编译器版本数值可能变化。
    rep.add("D/min_client_version 非法 → 服务器启动失败",
            code is not None and code != 0,
            "退出码=%s（期望 非 0 即异常终止；Linux 常见 134，Windows/UCRT64 常见 3221226505）"
            % code)
    needle = "version.min_client_version = 'not-a-version'"
    rep.add("D/启动失败前记录 FATAL 日志", srv.wait_log(needle),
            "日志应含 %s（fail-fast 的可观测证据）" % needle)
    rep.add("D/启动失败非端口占用误判（端口最终空闲）", wait_port_free(port, timeout=5.0),
            "端口 %d 已释放" % port)

    print("\n--- 缺 version 段 → 缺省 1.0.0 正常启动 ---")
    write_config(cfg_path, {"debug_tools": True})
    srv = Server(server_bin, cwd, host, port)
    started = False
    try:
        srv.start(timeout=20.0)
        started = True
    except RuntimeError as e:
        rep.add("D/缺 version 段 → 缺省 1.0.0 正常启动", False, str(e)[:300])
    finally:
        if started:
            ok, _ = version_check_only(host, port, "1.0.0")
            rep.add("D/缺 version 段 → 缺省 1.0.0 正常启动", ok,
                    "1.0.0 %s（期望 放行）" % ("放行" if ok else "拒绝"))
            ok_low, _ = version_check_only(host, port, "0.9.0")
            rep.add("D/缺省门槛下 0.9.0 被拒", ok_low is False,
                    "0.9.0 %s（期望 拒绝）" % ("放行" if ok_low else "拒绝"))
        srv.stop()
    wait_port_free(port)


# ---------------------------------------------------------------------------
def main():
    here = os.path.dirname(os.path.abspath(__file__))
    plugin_root = os.path.normpath(os.path.join(here, ".."))
    core_ver = read_core_version(plugin_root)
    proto_ver = read_protocol_version(plugin_root)

    ap = argparse.ArgumentParser(description="S1 version gate test")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--tls", action="store_true")
    ap.add_argument("--server-bin", default=os.environ.get("SGS_SERVER_BIN", ""),
                    help="galaxy_server 可执行文件路径（自管模式必需）")
    ap.add_argument("--cwd", default=os.environ.get("SGS_SERVER_CWD", ""),
                    help="服务器运行时目录（含 config/ data/ logs/）")
    ap.add_argument("--no-manage", action="store_true",
                    help="不启停服务器，假定已按当前配置在运行")
    args = ap.parse_args()

    rep = Report()
    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json") if args.cwd else ""
    backup = None
    if cfg_path and os.path.exists(cfg_path):
        backup = cfg_path + ".s1bak"
        shutil.copy2(cfg_path, backup)

    try:
        if args.no_manage or not (args.server_bin and args.cwd):
            print("（非自管模式：假定服务器已按当前配置运行）")
            scenario_production(rep, args.host, args.port, args.tls)
            scenario_versions_query(rep, args.host, args.port, args.tls, core_ver, proto_ver)
        else:
            # 场景 A：生产模式
            write_config(cfg_path, {
                "debug_tools": True,
                "version": {"min_client_version": "1.0.0",
                            "reject_prerelease": True,
                            "min_client_version_beta": "1.0.0-beta.1"},
            })
            srv = Server(args.server_bin, args.cwd, args.host, args.port)
            srv.start()
            try:
                # 传 srv：非法串用例要断言服务端日志（方案书 4.3 第 4 条）。
                scenario_production(rep, args.host, args.port, args.tls, srv=srv)
                scenario_versions_query(rep, args.host, args.port, args.tls, core_ver, proto_ver)
            finally:
                srv.stop()
            wait_port_free(args.port)

            # 场景 B：beta 模式
            write_config(cfg_path, {
                "debug_tools": True,
                "version": {"min_client_version": "1.0.0",
                            "reject_prerelease": False,
                            "min_client_version_beta": "1.0.0-beta.1"},
            })
            srv = Server(args.server_bin, args.cwd, args.host, args.port)
            srv.start()
            try:
                scenario_beta(rep, args.host, args.port, args.tls)
            finally:
                srv.stop()
            wait_port_free(args.port)

            # 场景 D：配置非法 / 缺省
            scenario_bad_config(rep, args.server_bin, args.cwd, cfg_path,
                                args.host, args.port)
    finally:
        if backup and os.path.exists(backup):
            shutil.move(backup, cfg_path)
            print("\n（已恢复原配置 %s）" % cfg_path)

    print("\n" + "=" * 60)
    print("结果：%d/%d 通过" % (rep.passed, rep.total))
    if rep.skipped:
        print("跳过 %d 项（条件不满足，详见文档第 9 章人工审查结论）：%s"
              % (len(rep.skipped), "、".join(rep.skipped)))
    if rep.ok():
        print("S1 版本门禁测试通过。")
        return 0
    print("存在失败用例，请检查上方 FAIL 项。")
    return 1


if __name__ == "__main__":
    sys.exit(main())
