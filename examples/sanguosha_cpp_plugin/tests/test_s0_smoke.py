#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
三国杀卡牌游戏 —— S0 阶段黑盒测试（方案书 3.3）。

【测试纪律（红线）】
    本项目**禁止白盒单元测试**：不存在链接 sgs_core 内部函数/类的测试目标，
    sgs_core/tests/ 目录不存在。本脚本是**端到端黑盒协议测试**——连接真实
    服务器、走 TCP 发真实 wire 帧、断言回包与服务端日志。黑盒测不到的项
    （源码级不变量）由 docs/S0_测试与验收.md 第 9 节"人工源码审查清单"
    给出结论，不靠写代码验证。

【用例（--case）】
    smoke            默认。5 个检查点：连接 → 版本校验 0x0002 → 注册 0x0011
                     → 登录 0x0010 → dev_ping 0x14FF 收到 pong:<SGS_CORE_VERSION>
    dev-ping-off     负面：debug_tools=false → 0x14FF 未注册 → 客户端**无回包**
                     （不是错误码），且服务端日志出现
                     `no handler registered for msg 0x14ff`
    config-missing   负面：删掉 config/sanguosha.json → 服务器**照常启动**
                     （WARN + 缺省兜底），日志出现 `not found; using defaults`
    plugin-missing   负面：logic.path 指向不存在的文件 → 服务器**异常终止**，
                     日志出现 FATAL `failed to load plugin`
    all              依次跑以上全部（后三个需要 --server-bin/--cwd 自管模式）

【两种运行模式】
    1) 手动模式（不带 --server-bin）：服务器由你手动启动，脚本只跑协议用例。
    2) 自管模式（带 --server-bin 与 --cwd）：脚本自己启动/停止服务器，可跑
       需要"重启"或"改配置"的负面用例（会临时改配置，结束后自动恢复）。

用法：
    python tests/test_s0_smoke.py
    python tests/test_s0_smoke.py --host 127.0.0.1 --port 7777
    python tests/test_s0_smoke.py --tls                 # 服务端启用 TLS 时
    python tests/test_s0_smoke.py --email a@b.com --password 'Sgs@12345'

    # 自管模式（Linux）
    python tests/test_s0_smoke.py --case all \
        --server-bin ../../install-debug/linux-x64-gcc/galaxy_server \
        --cwd ../../install-debug/linux-x64-gcc

    # 自管模式（Windows UCRT64）
    python tests/test_s0_smoke.py --case all \
        --server-bin /d/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
        --cwd /d/trae_project/GalaxyFramework/install-release/windows-x64-mingw

退出码：0 = 全部通过；1 = 有失败项。
"""

import argparse
import json
import os
import re
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time

# ---------------------------------------------------------------------------
# 消息号（框架 proto/framework/*.proto）
# ---------------------------------------------------------------------------
MSG_HEARTBEAT = 0x0001
MSG_VERSION_CHECK = 0x0002
MSG_LOGIN = 0x0010
MSG_REGISTER = 0x0011
MSG_DEV_PING = 0x14FF   # 插件调试通道（仅 debug_tools=true 时注册）

# 错误码
ERR_OK = 0
ERR_EMAIL_ALREADY_EXISTS = 1003


# ---------------------------------------------------------------------------
# Protobuf 最小编解码（只够本脚本使用）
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
    """string 字段 = tag(field<<3|2) + len + utf8 bytes。"""
    raw = text.encode("utf-8")
    return pb_varint((field_no << 3) | 2) + pb_varint(len(raw)) + raw


def pb_parse(data):
    """解析为 {field_no: value}；value 为 int（varint）或 bytes（length-delimited）。"""
    fields = {}
    i = 0
    n = len(data)
    while i < n:
        key = 0
        shift = 0
        while i < n:
            b = data[i]
            i += 1
            key |= (b & 0x7F) << shift
            shift += 7
            if not (b & 0x80):
                break
        field_no = key >> 3
        wire = key & 0x07
        if wire == 0:  # varint
            val = 0
            shift = 0
            while i < n:
                b = data[i]
                i += 1
                val |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields[field_no] = val
        elif wire == 2:  # length-delimited
            length = 0
            shift = 0
            while i < n:
                b = data[i]
                i += 1
                length |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
            fields[field_no] = data[i:i + length]
            i += length
        elif wire == 5:  # fixed32
            fields[field_no] = data[i:i + 4]
            i += 4
        elif wire == 1:  # fixed64
            fields[field_no] = data[i:i + 8]
            i += 8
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
    if isinstance(v, (bytes, bytearray)):
        return v.decode("utf-8", errors="replace")
    return default


# ---------------------------------------------------------------------------
# Galaxy wire 帧（方案书 2.5 / 框架源码 src/net/frame.cpp）
#   [4B length BE] = 2 + 1 + 1 + N（不含自身 4 字节）
#   [2B msgId BE][1B flags][1B ser_type][NB payload]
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
    flags = body[2]
    ser_type = body[3]
    payload = body[4:]
    if flags & K_FLAG_GZIP:
        import gzip
        payload = gzip.decompress(payload)
    return msg_id, flags, ser_type, payload


def connect(host, port, tls=False, timeout=10.0):
    raw = socket.create_connection((host, port), timeout=timeout)
    if tls:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        return ctx.wrap_socket(raw, server_hostname="localhost")
    return raw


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
        """不计入总数：条件不满足（如缺 --server-bin）时明确跳过，不算失败。"""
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


def read_core_version(plugin_root):
    """从 sgs_core/include/sgs/version.h 读取 SGS_CORE_VERSION，避免手抄漂移。"""
    path = os.path.join(plugin_root, "sgs_core", "include", "sgs", "version.h")
    try:
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
    except OSError:
        return None
    m = re.search(r'#define\s+SGS_CORE_VERSION\s+"([^"]+)"', text)
    return m.group(1) if m else None


# ---------------------------------------------------------------------------
# 服务器生命周期管理（仅自管模式使用）
# ---------------------------------------------------------------------------
class Server(object):
    """启动/停止 galaxy_server，并把 stdout+stderr 收集到内存供日志断言。"""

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


def strip_json_comments(text):
    """去掉 // 与 /* */ 注释（字符串内不动）。

    ★配置文件是 JSONC（方案书 8.2：数据文件允许 // 与 /* */ 注释，插件侧
      nlohmann 解析一律 ignore_comments=true）。测试若用严格 json.loads 读
      带注释的 config/sanguosha.json 会直接 JSONDecodeError 崩掉（2026-11-16
      实测：s0 自管模式 rc=1 且无任何 PASS/FAIL——死在第一个用例之前）。
    """
    out = []
    i, n = 0, len(text)
    in_str = False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if c == '"':
                in_str = False
            i += 1
            continue
        if c == '"':
            in_str = True
            out.append(c)
            i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                i += 1
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def loads_jsonc(text):
    """JSONC 容忍版 json.loads（配置文件一律走这里）。"""
    return json.loads(strip_json_comments(text))


def read_json(path):
    with open(path, "r", encoding="utf-8") as f:
        return loads_jsonc(f.read())


def write_json(path, obj):
    with open(path, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=2)


# ---------------------------------------------------------------------------
# 用例一：冒烟（方案书 3.3 第 2 条）
# ---------------------------------------------------------------------------
def case_smoke(rep, host, port, tls, timeout, email, password, core_version,
               expect_pong=True):
    """走完 5 个检查点。expect_pong=False 时第 ⑤ 项断言"无回包"（负面用例）。"""
    sock = None
    try:
        try:
            sock = connect(host, port, tls, timeout)
            rep.add("① 建立连接", True,
                    "connected to %s:%d (%s)" % (host, port,
                                                 "TLS" if tls else "明文 TCP"))
        except Exception as e:
            rep.add("① 建立连接", False,
                    "无法连接：%s —— 请先启动 galaxy_server（CWD 必须是运行时目录）" % e)
            return False

        # ---------- ② 版本校验 0x0002 ----------
        try:
            sock.sendall(encode_frame(MSG_VERSION_CHECK, pb_string_field(1, "1.0.0")))
            msg_id, flags, ser_type, payload = recv_frame(sock, timeout)
            f = pb_parse(payload)
            success = pb_get_int(f, 1)
            err = pb_get_int(f, 2)
            ok = (msg_id == MSG_VERSION_CHECK and success == 1)
            rep.add("② 版本校验 0x0002 发送 '1.0.0'", ok,
                    "回包 msgId=0x%04X success=%d error_code=%d（S1 起本钩子是"
                    " SemVer 门禁；发 1.0.0 ≥ 门槛 1.0.0，故放行）"
                    % (msg_id, success, err))
            if not ok:
                return False
        except Exception as e:
            rep.add("② 版本校验 0x0002 发送 '1.0.0'", False, "异常：%s" % e)
            return False

        # ---------- ③ 注册 0x0011 ----------
        try:
            sock.sendall(encode_frame(MSG_REGISTER,
                                      pb_string_field(1, email) +
                                      pb_string_field(2, password)))
            msg_id, flags, ser_type, payload = recv_frame(sock, timeout)
            f = pb_parse(payload)
            err = pb_get_int(f, 1)
            player_id = pb_get_int(f, 4)
            if err == ERR_OK:
                rep.add("③ 注册 0x0011", True,
                        "error_code=0（成功），player_id=%d" % player_id)
            elif err == ERR_EMAIL_ALREADY_EXISTS:
                rep.add("③ 注册 0x0011", True,
                        "error_code=1003（账号已存在）—— 视为通过，继续登录")
            else:
                rep.add("③ 注册 0x0011", False,
                        "error_code=%d，message=%s" % (err, pb_get_str(f, 5)))
        except Exception as e:
            rep.add("③ 注册 0x0011", False, "异常：%s" % e)

        # ---------- ④ 登录 0x0010 ----------
        try:
            sock.sendall(encode_frame(MSG_LOGIN,
                                      pb_string_field(1, email) +
                                      pb_string_field(2, password)))
            msg_id, flags, ser_type, payload = recv_frame(sock, timeout)
            f = pb_parse(payload)
            err = pb_get_int(f, 1)
            player_id = pb_get_int(f, 4)
            ok = (msg_id == MSG_LOGIN and err == ERR_OK and player_id > 0)
            rep.add("④ 登录 0x0010（绑定会话）", ok,
                    "error_code=%d，player_id=%d" % (err, player_id))
            if not ok:
                rep.add("⑤ dev_ping 0x14FF", False, "跳过：登录未成功")
                return False
        except Exception as e:
            rep.add("④ 登录 0x0010（绑定会话）", False, "异常：%s" % e)
            rep.add("⑤ dev_ping 0x14FF", False, "跳过：登录异常")
            return False

        # ---------- ⑤ dev_ping 0x14FF ----------
        expect = ("pong:" + core_version).encode("utf-8")
        try:
            sock.sendall(encode_frame(MSG_DEV_PING, b"ping"))
            msg_id, flags, ser_type, payload = recv_frame(sock, timeout)
            if not expect_pong:
                rep.add("⑤ dev_ping 0x14FF（期望无回包）", False,
                        "却收到了回包 msgId=0x%04X payload=%r —— 说明 0x14FF 仍被注册"
                        % (msg_id, payload[:32]))
                return False
            if msg_id != MSG_DEV_PING:
                rep.add("⑤ dev_ping 0x14FF", False,
                        "回包 msgId=0x%04X（期望 0x14FF）" % msg_id)
            elif payload == expect:
                rep.add("⑤ dev_ping 0x14FF", True,
                        "收到 '%s'，与 version.h 一致" % payload.decode("utf-8", "replace"))
            else:
                rep.add("⑤ dev_ping 0x14FF", False,
                        "内容不符：收到 '%s'，期望 '%s'"
                        % (payload.decode("utf-8", "replace"), expect.decode("utf-8")))
        except socket.timeout:
            if expect_pong:
                # ★关键区分：无回包 ≠ 错误码。debug_tools=false 时 0x14FF 未注册，
                #   框架只打 WARN 并丢弃，客户端就是"超时"。
                rep.add("⑤ dev_ping 0x14FF", False,
                        "超时：未收到任何回包 —— 最可能是运行时 config/sanguosha.json "
                        "的 debug_tools 不为 true（0x14FF 未注册）。请确认配置后重启服务端。")
            else:
                rep.add("⑤ dev_ping 0x14FF（期望无回包）", True,
                        "超时未收到任何字节 —— 与预期一致（未注册 = 静默丢弃，不是错误码）")
        except Exception as e:
            rep.add("⑤ dev_ping 0x14FF", False, "异常：%s" % e)
        return True
    finally:
        if sock is not None:
            try:
                sock.close()
            except Exception:
                pass


# ---------------------------------------------------------------------------
# 自管模式下的冒烟：脚本自己拉起服务器（默认冒烟假设服务器已在运行）
# ---------------------------------------------------------------------------
class TempConfig(object):
    """临时改写运行时配置文件，退出时原样恢复（含"原本不存在"的情形）。"""

    def __init__(self, path):
        self.path = path
        self.backup = None
        self.existed = os.path.exists(path)

    def __enter__(self):
        if self.existed:
            with open(self.path, "r", encoding="utf-8") as f:
                self.backup = f.read()
        return self

    def set(self, key, value):
        cfg = loads_jsonc(self.backup) if self.backup else {}
        cfg[key] = value
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump(cfg, f, ensure_ascii=False, indent=2)

    def __exit__(self, *exc):
        if self.existed and self.backup is not None:
            with open(self.path, "w", encoding="utf-8") as f:
                f.write(self.backup)
        elif not self.existed:
            try:
                os.remove(self.path)
            except OSError:
                pass
        return False


def case_smoke_managed(rep, args, core_version):
    """自管模式跑冒烟：拉起服务器 + 确保 debug_tools=true，跑完恢复。"""
    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json")
    with TempConfig(cfg_path) as tc:
        tc.set("debug_tools", True)
        srv = Server(args.server_bin, args.cwd, args.host, args.port)
        srv.start(timeout=args.start_timeout)
        try:
            case_smoke(rep, args.host, args.port, args.tls, args.timeout,
                       args.email, args.password, core_version, expect_pong=True)
        finally:
            srv.stop()
            wait_port_free(args.port, args.host)


# ---------------------------------------------------------------------------
# 用例二：dev_ping 未注册的负面用例（方案书 3.3 第 4 条）
# ---------------------------------------------------------------------------
def case_dev_ping_off(rep, args, core_version):
    if not args.server_bin:
        rep.skip("负面：dev_ping 未注册",
                 "本用例需要重启服务器，请提供 --server-bin 与 --cwd（自管模式）")
        return
    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json")
    backup = None
    if os.path.exists(cfg_path):
        with open(cfg_path, "r", encoding="utf-8") as f:
            backup = f.read()
    try:
        cfg = loads_jsonc(backup) if backup else {}
        cfg["debug_tools"] = False
        write_json(cfg_path, cfg)

        srv = Server(args.server_bin, args.cwd, args.host, args.port)
        srv.start(timeout=args.start_timeout)
        try:
            rep.add("负面：debug_tools=false 启动",
                    srv.has_log("dev_ping (0x14FF) NOT registered"),
                    "日志应含 'dev_ping (0x14FF) NOT registered'"
                    + ("" if srv.has_log("dev_ping (0x14FF) NOT registered")
                       else "；实际尾部日志：\n" + srv.tail_log(10)))
            case_smoke(rep, args.host, args.port, args.tls, args.timeout,
                       args.email or ("sgs_s0_off_%d@example.com" % int(time.time())),
                       args.password, core_version, expect_pong=False)
            rep.add("负面：服务端 WARN 记录",
                    srv.has_log("no handler registered for msg 0x14ff") or
                    srv.has_log("no handler registered for msg 0x14FF"),
                    "日志应含 'no handler registered for msg 0x14ff'（未注册即静默丢弃）")
        finally:
            srv.stop()
            wait_port_free(args.port, args.host)
    finally:
        if backup is not None:
            with open(cfg_path, "w", encoding="utf-8") as f:
                f.write(backup)
        else:
            try:
                os.remove(cfg_path)
            except OSError:
                pass


# ---------------------------------------------------------------------------
# 用例三：插件配置缺失 → WARN + 缺省兜底（方案书 3.3 第 6 条）
# ---------------------------------------------------------------------------
def case_config_missing(rep, args):
    if not args.server_bin:
        rep.skip("负面：sanguosha.json 缺失",
                 "本用例需要重启服务器，请提供 --server-bin 与 --cwd（自管模式）")
        return
    cfg_path = os.path.join(args.cwd, "config", "sanguosha.json")
    tmp_path = cfg_path + ".s0test.bak"
    have = os.path.exists(cfg_path)
    try:
        if have:
            os.rename(cfg_path, tmp_path)
        srv = Server(args.server_bin, args.cwd, args.host, args.port)
        srv.start(timeout=args.start_timeout)
        try:
            ok = srv.has_log("not found; using defaults")
            rep.add("负面：配置缺失仍正常启动", ok,
                    "日志应含 \"config file 'config/sanguosha.json' not found; "
                    "using defaults\"" + ("" if ok else "；实际尾部日志：\n" + srv.tail_log(10)))
            # 兜底后 debug_tools=false → 0x14FF 未注册，服务器仍能接受连接与登录
            try:
                sock = connect(args.host, args.port, args.tls, args.timeout)
                sock.close()
                rep.add("负面：配置缺失后服务仍可用", True, "TCP 连接与端口监听正常")
            except Exception as e:
                rep.add("负面：配置缺失后服务仍可用", False, "异常：%s" % e)
        finally:
            srv.stop()
            wait_port_free(args.port, args.host)
    finally:
        if have and os.path.exists(tmp_path):
            os.rename(tmp_path, cfg_path)


# ---------------------------------------------------------------------------
# 用例四：logic.path 错误 → 启动即中止（方案书 3.3 第 5 条）
# ---------------------------------------------------------------------------
def case_plugin_missing(rep, args):
    if not args.server_bin:
        rep.skip("负面：logic.path 错误",
                 "本用例需要重启服务器，请提供 --server-bin 与 --cwd（自管模式）")
        return
    srv_json = os.path.join(args.cwd, "config", "server.json")
    if not os.path.exists(srv_json):
        rep.add("负面：logic.path 错误", False, "找不到运行时 config/server.json：%s" % srv_json)
        return
    with open(srv_json, "r", encoding="utf-8") as f:
        backup = f.read()
    try:
        cfg = loads_jsonc(backup)
        cfg.setdefault("logic", {})["path"] = "plugins/__no_such_plugin_file__.so"
        write_json(srv_json, cfg)

        srv = Server(args.server_bin, args.cwd, args.host, args.port)
        srv.start(timeout=args.start_timeout, expect_ready=False)
        code = srv.wait_exit(timeout=args.start_timeout)
        has_fatal = srv.has_log("failed to load plugin")
        ok = (code is not None and code != 0 and has_fatal)
        rep.add("负面：logic.path 错误 → 异常终止", ok,
                "退出码=%s（判据：非 0 即异常终止；实测 Linux=134=128+SIGABRT，"
                "Windows/UCRT64=3221226505=0xC0000409 STATUS_STACK_BUFFER_OVERRUN，"
                "不同 CRT/编译器可能不同，不要只认数字），"
                "日志含 'failed to load plugin'：%s%s"
                % (code, has_fatal, "" if has_fatal else "；实际日志：\n" + srv.tail_log(15)))
        srv.stop()
        wait_port_free(args.port, args.host)
    finally:
        with open(srv_json, "w", encoding="utf-8") as f:
            f.write(backup)


# ---------------------------------------------------------------------------
def finish(rep):
    print("=" * 68)
    print("结果：%d/%d 通过" % (rep.passed, rep.total))
    if rep.skipped:
        print("跳过 %d 项（条件不满足）：%s" % (len(rep.skipped), "、".join(rep.skipped)))
    if rep.ok():
        print("S0 黑盒测试通过。")
        return 0
    print("S0 黑盒测试未通过，请按上面 FAIL 项的说明排查。")
    return 1


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    plugin_root = os.path.normpath(os.path.join(here, ".."))
    default_core = read_core_version(plugin_root) or "0.1.0"

    ap = argparse.ArgumentParser(description="S0 黑盒测试（冒烟 + 负面场景）")
    ap.add_argument("--case", default="smoke",
                    choices=["smoke", "dev-ping-off", "config-missing",
                             "plugin-missing", "all"],
                    help="要跑的用例；后三个需自管模式（默认 smoke）")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--tls", action="store_true", help="服务端启用 TLS 时（自签证书）")
    ap.add_argument("--email", default=None, help="测试账号邮箱；缺省按时间戳自动生成")
    ap.add_argument("--password", default="Sgs@12345")
    ap.add_argument("--core-version", default=default_core,
                    help="期望的 SGS_CORE_VERSION（缺省自动读 version.h = %s）" % default_core)
    ap.add_argument("--timeout", type=float, default=10.0, help="单帧收发超时（秒）")
    ap.add_argument("--start-timeout", type=float, default=30.0,
                    help="自管模式下等待服务器就绪/退出的超时（秒）")
    ap.add_argument("--server-bin", default=os.environ.get("SGS_SERVER_BIN", ""),
                    help="galaxy_server 可执行文件路径（提供则进入自管模式）")
    ap.add_argument("--cwd", default=os.environ.get("SGS_SERVER_CWD", ""),
                    help="服务器运行时目录（CWD），必须与 --server-bin 配套")
    args = ap.parse_args()

    if args.server_bin and not os.path.exists(args.server_bin):
        print("警告：--server-bin 指向的文件不存在：%s（转为手动模式）" % args.server_bin)
        args.server_bin = ""
    if args.server_bin and not args.cwd:
        print("错误：提供了 --server-bin 但缺少 --cwd（服务器必须在其运行时目录启动）")
        return 2

    email = args.email or ("sgs_s0_%d@example.com" % int(time.time()))
    args.email = email
    rep = Report()

    print("=" * 68)
    print("三国杀插件 S0 黑盒测试")
    print("  目标      : %s:%d (%s)" % (args.host, args.port,
                                        "TLS" if args.tls else "明文 TCP"))
    print("  用例      : %s" % args.case)
    print("  模式      : %s" % ("自管（脚本启停服务器）" if args.server_bin else "手动（服务器已在运行）"))
    print("  测试账号  : %s" % email)
    print("  期望版本  : SGS_CORE_VERSION = %s" % args.core_version)
    print("=" * 68)

    # 自管模式前置检查：端口必须空闲，否则 Popen 起来的第二个进程 binds 失败，
    # 表现为"连接被拒绝"——这类失败与被测功能无关，提前拦下更省事。
    if args.server_bin and not wait_port_free(args.port, args.host, timeout=2.0):
        print("错误：端口 %d 已被占用，自管模式无法拉起服务器。" % args.port)
        print("      请先停掉已在运行的 galaxy_server（或改用手动模式：不带 --server-bin）。")
        return 2

    case = args.case
    if case in ("smoke", "all"):
        if args.server_bin:
            case_smoke_managed(rep, args, args.core_version)
        else:
            case_smoke(rep, args.host, args.port, args.tls, args.timeout,
                       email, args.password, args.core_version, expect_pong=True)
    if case in ("dev-ping-off", "all"):
        print("\n=== 负面用例：debug_tools=false（0x14FF 未注册）===")
        case_dev_ping_off(rep, args, args.core_version)
    if case in ("config-missing", "all"):
        print("\n=== 负面用例：config/sanguosha.json 缺失（缺省兜底）===")
        case_config_missing(rep, args)
    if case in ("plugin-missing", "all"):
        print("\n=== 负面用例：logic.path 指向不存在文件（启动中止）===")
        case_plugin_missing(rep, args)

    return finish(rep)


if __name__ == "__main__":
    sys.exit(main())
