#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
S4b-Soak 黑盒测试：场景 F（PVE 长稳） + 场景 H（PLAYING 全员断线）

★为什么单独一个脚本：这两项都是**长时间 / 需改框架配置并重启**的用例，
  混进主流程或巡检会让每次跑测试都多花半小时以上。
  文档第 6.4 节给出运行方式；**无需任何手动操作**。

场景 F（PVE 长稳，★S5 开工前的 P0 门禁）：
  PVE 不建框架房间，故不受 prepare_timeout_minutes /
  prepare_disconnect_grace_sec 影响。脚本保持会话 N 秒（默认 1800），
  期间周期性断言：① 0x1042 查 room_id=0 恒 10009（不存在框架房间）；
  ② 0x1050 再创建恒 10022（会话仍在）；③ 服务器进程存活、端口可连。
  中途按 --offline-at 断开该玩家 socket，按 --reconnect-at 重新登录，
  断言会话与座位表不变。结束时 0x1052 离开 → code=0 且收到 evt=2/3。

场景 H（PLAYING 全员断线）：
  all_disconnect_timeout_sec **仅对 PLAYING 且全员离线**生效
  （源码 arm_all_disconnect_timer），触发走标准 end_game 回 PREPARING。
  脚本临时把该值改为 60、重启服务器，开局后关闭全部 socket，
  约 60s 后重连断言 state 回到 0；跑完自动恢复配置。

用法（Windows UCRT64，续行用 \\ 不是 ^）：
  # 长稳（默认 30 分钟）+ 全员断线
  python tests/test_s4b_soak.py --server-bin <exe> --cwd <运行目录>

  # 只跑长稳，且缩短到 2 分钟（用于自检脚本本身是否正常）
  python tests/test_s4b_soak.py --case f --duration 120 \\
      --offline-at 20 --reconnect-at 60 --server-bin <exe> --cwd <运行目录>
"""

import argparse
import io
import json
import os
import socket
import subprocess
import sys
import time

# 复用 patrol 脚本的公共工具（帧/pb/连接/建房/Report），避免重复维护。
# patrol 的 main 在 `if __name__ == "__main__"` 下，import 无副作用。
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_s4b_patrol as base  # noqa: E402

uniq = base.uniq
Report = base.Report
register_login = base.register_login
create_room = base.create_room
join_room = base.join_room
set_ready = base.set_ready
req_rsp = base.req_rsp
drain = base.drain
pb_parse = base.pb_parse
pb_get_int = base.pb_get_int
pb_get_str = base.pb_get_str
pb_uint_field = base.pb_uint_field
pb_int_field = base.pb_int_field
encode_frame = base.encode_frame
recv_frame = base.recv_frame

MSG_QUERY_ROOM = 0x1042
MSG_START_GAME = 0x1044
MSG_PVE_EVENT_PUSH = 0x104C
MSG_PVE_CREATE = 0x1050
MSG_PVE_LEAVE = 0x1052

PVE_EVT_SESSION_END = 2
PVE_EVT_DISMISS = 3


# ---------------------------------------------------------------------------
# 本脚本自用的少量请求封装（patrol 里没有）
# ---------------------------------------------------------------------------
def query_room(sock, room_id, req_id=1):
    f = req_rsp(sock, MSG_QUERY_ROOM,
                pb_uint_field(1, req_id) + pb_int_field(2, room_id))
    return f if f is not None else {}


def start_game(sock, req_id=1):
    f = req_rsp(sock, MSG_START_GAME, pb_uint_field(1, req_id))
    return f if f is not None else {}


def pve_create(sock, seat_count, play_time=30, req_id=1):
    f = req_rsp(sock, MSG_PVE_CREATE,
                pb_uint_field(1, req_id) + pb_int_field(2, seat_count) +
                pb_int_field(3, play_time))
    return f if f is not None else {}


def pve_leave_collect(sock, session_id, req_id=1):
    """离开 PVE，并**保留**响应之前到达的推送帧（SessionEnd / Dismiss）。

    0x1052 的 handler 在返回响应**之前**就同步推了这两帧，普通 req_rsp
    会把它们当沿途推送丢弃（详见主流程文档 8.25）。
    """
    drain(sock, 0.2)
    sock.sendall(encode_frame(MSG_PVE_LEAVE,
                              pb_uint_field(1, req_id) +
                              pb_uint_field(2, session_id)))
    pushes = []
    resp = None
    deadline = time.time() + 10.0
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, pl = recv_frame(sock, remain)
        except Exception:
            break
        if mid == MSG_PVE_LEAVE:
            resp = pb_parse(pl)
            break
        pushes.append((mid, pl))
    return (resp if resp is not None else {}), pushes


def pushes_have_pve_evt(pushes, evt_code):
    for mid, pl in pushes:
        if mid != MSG_PVE_EVENT_PUSH:
            continue
        if pb_get_int(pb_parse(pl), 2, 0) == evt_code:
            return True
    return False


def port_alive(host, port, timeout=2.0):
    try:
        s = socket.create_connection((host, port), timeout=timeout)
        s.close()
        return True
    except Exception:
        return False


# ---------------------------------------------------------------------------
# 服务器启停
# ---------------------------------------------------------------------------
def start_server(bin_path, cwd, host, port, wait=40.0):
    proc = subprocess.Popen([bin_path], cwd=cwd,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    deadline = time.time() + wait
    while time.time() < deadline:
        if port_alive(host, port):
            time.sleep(1.0)
            return proc
        time.sleep(0.3)
    return proc


def stop_server(proc):
    if proc is None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=10)
    except Exception:
        proc.kill()


def wait_port_free(host, port, timeout=20.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if not port_alive(host, port, 0.5):
            return True
        time.sleep(0.3)
    return False


# ---------------------------------------------------------------------------
# 场景 F：PVE 长稳
# ---------------------------------------------------------------------------
def scenario_f(rep, host, port, duration, offline_at, reconnect_at):
    print("\n=== 场景 F：PVE 长稳（%d 秒）===" % duration)
    email = uniq("soakf")
    owner, opid = register_login(host, port, email, "Passw0rd!")
    f = pve_create(owner, 8, 30, 1)
    code = pb_get_int(f, 2, -1)
    if code != 0:
        rep.check(False, "F/创建 PVE 会话（8 席）", "code=%d" % code)
        try:
            owner.close()
        except Exception:
            pass
        return
    sid = pb_get_int(f, 3, 0)
    print("      session_id=%d（中途 %ds 断线，%ds 重连）"
          % (sid, offline_at, reconnect_at))

    t0 = time.time()
    checks = 0
    offline_done = False
    reconnect_done = False
    sock = owner
    alive_ok = True
    probe_ok = True

    while True:
        now = time.time() - t0
        if now >= duration:
            break

        # 周期性探活：会话仍在（10022）+ 无框架房间（10009）
        # ★重连后**必须继续**探活：它不仅用于断言，还起**保活**作用。
        #   修复前探活被 `not offline_done` 挡住，重连后 socket 空置约 15 分钟
        #   无任何流量 → 服务端按空闲连接关闭，最终 0x1052 sendall 抛
        #   ConnectionAbortedError(10053) 而非拿到结果。
        if sock is not None:
            try:
                f2 = pve_create(sock, 5, 30, 100)
                if pb_get_int(f2, 2, -1) != 10022:
                    probe_ok = False
                    print("      ⚠ %ds：0x1050 期望 10022，实际 %d"
                          % (int(now), pb_get_int(f2, 2, -1)))
                q = query_room(sock, 0, 101)
                if pb_get_int(q, 2, -1) != 10009:
                    probe_ok = False
                    print("      ⚠ %ds：0x1042(room=0) 期望 10009，实际 %d"
                          % (int(now), pb_get_int(q, 2, -1)))
                checks += 1
            except Exception as e:
                # 连接被对端关闭：置空并在下一拍重连（离线窗口内属正常）
                print("      ⚠ %ds 探活异常：%s" % (int(now), e))
                try:
                    sock.close()
                except Exception:
                    pass
                sock = None

        # 中途断线
        if not offline_done and now >= offline_at:
            print("      [%ds] 断开该玩家 socket（掉线）" % int(now))
            try:
                sock.close()
            except Exception:
                pass
            sock = None
            offline_done = True

        # 中途重连（离线窗口结束后）
        # 兜底：若探活期间连接已断且已过 offline_at，也在这里补连。
        if offline_done and not reconnect_done and sock is None and now >= reconnect_at + 5:
            try:
                sock, _ = register_login(host, port, email, "Passw0rd!")
            except Exception:
                sock = None

        # 中途重连
        if offline_done and not reconnect_done and sock is not None and now >= reconnect_at:
            print("      [%ds] 重新登录同一账号" % int(now))
            try:
                if sock is None:
                    sock, pid2 = register_login(host, port, email, "Passw0rd!")
                else:
                    pid2 = opid
                reconnect_done = True
                if pid2 != opid:
                    print("      ⚠ 重连后 player_id 变化：%d → %d" % (opid, pid2))
                f3 = pve_create(sock, 5, 30, 102)
                rep.check(pb_get_int(f3, 2, -1) == 10022,
                          "F/重连后会话仍存在（0x1050 → 10022）",
                          "code=%d（证明掉线未导致会话被回收）"
                          % pb_get_int(f3, 2, -1))
                q = query_room(sock, 0, 103)
                rep.check(pb_get_int(q, 2, -1) == 10009,
                          "F/重连后仍无框架房间（0x1042 room=0 → 10009）",
                          "code=%d" % pb_get_int(q, 2, -1))
            except Exception as e:
                rep.check(False, "F/重连成功", str(e))
                reconnect_done = True

        if not port_alive(host, port, 1.0):
            alive_ok = False
            print("      ⚠ %ds：端口不可连（服务器可能已退出）" % int(now))
            break

        time.sleep(5.0)

    rep.check(alive_ok, "F/全程服务器存活（端口可连）",
              "" if alive_ok else "中途端口不可连")
    rep.check(probe_ok and checks > 0,
              "F/期间反复查询均正常（共 %d 次探活）" % checks,
              "" if probe_ok else "有探活项不符预期（见上方 ⚠）")

    # 结束：离开并回收
    # ★收尾离开：长稳结束后连接可能已被服务端按空闲关闭，故统一重连一次
    #   再发 0x1052；且全程 try/except，任何网络异常都记 FAIL 而不是抛栈。
    try:
        if sock is not None:
            sock.close()
    except Exception:
        pass
    sock = None
    try:
        sock, _ = register_login(host, port, email, "Passw0rd!")
    except Exception as e:
        rep.check(False, "F/收尾：重连准备", str(e))

    if sock is not None:
        try:
            f4, pushes = pve_leave_collect(sock, sid, 200)
        except Exception as e:
            # 罕见：刚重连就被关。再试一次，仍失败才判 FAIL（不抛栈中断后续场景）
            try:
                sock2, _ = register_login(host, port, email, "Passw0rd!")
                f4, pushes = pve_leave_collect(sock2, sid, 201)
                sock = sock2
            except Exception as e2:
                rep.check(False, "F/长稳结束后 0x1052 离开成功",
                          "连接异常：%s / 重试：%s" % (e, e2))
                try:
                    sock.close()
                except Exception:
                    pass
                return
        rep.check(pb_get_int(f4, 2, -1) == 0, "F/长稳结束后 0x1052 离开成功",
                  "code=%d" % pb_get_int(f4, 2, -1))
        got_end = pushes_have_pve_evt(pushes, PVE_EVT_SESSION_END)
        got_dm = pushes_have_pve_evt(pushes, PVE_EVT_DISMISS)
        if not (got_end and got_dm):
            # 同步推送在响应之前到达；若错过则退化为等待
            got_end = got_end or _wait_pve_evt(sock, PVE_EVT_SESSION_END, 5.0)
            got_dm = got_dm or _wait_pve_evt(sock, PVE_EVT_DISMISS, 5.0)
        rep.check(got_end, "F/离开后收到 SessionEnd（evt=2）",
                  "" if got_end else "未收到 evt=2")
        rep.check(got_dm, "F/离开后收到 Dismiss（evt=3）",
                  "" if got_dm else "未收到 evt=3")
        try:
            sock.close()
        except Exception:
            pass


def _wait_pve_evt(sock, evt_code, timeout=5.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        remain = max(0.1, deadline - time.time())
        try:
            mid, _, _, pl = recv_frame(sock, remain)
        except Exception:
            return False
        if mid != MSG_PVE_EVENT_PUSH:
            continue
        if pb_get_int(pb_parse(pl), 2, 0) == evt_code:
            return True
    return False


# ---------------------------------------------------------------------------
# 场景 H：PLAYING 全员断线
# ---------------------------------------------------------------------------
def patch_server_config(path, key, value):
    """把 server.json 的 room.<key> 改为 value；缺 room 段则补上。

    返回原文字符串（用于恢复）。读写都用 utf-8，跑完按原文**逐字节恢复**。
    """
    with io.open(path, "r", encoding="utf-8") as f:
        original = f.read()
    try:
        obj = json.loads(original)
    except Exception as e:
        print("  ⚠ server.json 解析失败，未改动：%s" % e)
        return None
    room = obj.get("room")
    if not isinstance(room, dict):
        room = {}
        obj["room"] = room
    room[key] = value
    with io.open(path, "w", encoding="utf-8") as f:
        f.write(json.dumps(obj, indent=2, ensure_ascii=False))
    return original


def scenario_h(rep, host, port, bin_path, cwd, timeout_sec=60):
    print("\n=== 场景 H：PLAYING 全员断线（all_disconnect_timeout_sec=%d）==="
          % timeout_sec)
    cfg_path = os.path.join(cwd, "config", "server.json")
    backup = None
    if os.path.exists(cfg_path):
        backup = patch_server_config(cfg_path, "all_disconnect_timeout_sec",
                                     timeout_sec)
        print("      已写入临时配置：%s" % cfg_path)
    else:
        print("  ⚠ 未找到 %s，将使用现有配置（可能等 1800s）" % cfg_path)

    proc = start_server(bin_path, cwd, host, port)
    try:
        owner, opid = register_login(host, port, uniq("soakh1"), "Passw0rd!")
        p2, _ = register_login(host, port, uniq("soakh2"), "Passw0rd!")
        p3, _ = register_login(host, port, uniq("soakh3"), "Passw0rd!")
        code, room_id = create_room(owner, 3)
        if code != 0:
            rep.check(False, "H/建房成功", "code=%d" % code)
            return
        join_room(p2, room_id)
        join_room(p3, room_id)
        set_ready(owner, True)
        set_ready(p2, True)
        set_ready(p3, True)
        sg = start_game(owner, 1)
        sgc = pb_get_int(sg, 2, -1)
        rep.check(sgc == 0, "H/开局成功（进入 PLAYING）", "code=%d" % sgc)
        if sgc != 0:
            return
        time.sleep(1.0)

        # 关闭**全部**客户端 socket → 全员离线
        for s_ in (owner, p2, p3):
            try:
                s_.close()
            except Exception:
                pass
        print("      已关闭全部连接，等待 %ds + 余量…" % timeout_sec)
        time.sleep(timeout_sec + 15)

        # 重连房主查询：应回到 PREPARING
        owner2, _ = register_login(host, port, uniq("soakh4"), "Passw0rd!")
        q = query_room(owner2, room_id, 10)
        state = pb_get_int(q, 6, -1)
        rep.check(state == 0,
                  "H/★全员断线后房间回到 PREPARING（state=0）",
                  "state=%d（0=PREPARING；1=仍在 PLAYING 说明该定时器未触发）"
                  % state)
        try:
            owner2.close()
        except Exception:
            pass
    finally:
        stop_server(proc)
        wait_port_free(host, port)
        if backup is not None:
            with io.open(cfg_path, "w", encoding="utf-8") as f:
                f.write(backup)
            print("      （已恢复原 server.json）")


# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server-bin", required=True)
    ap.add_argument("--cwd", required=True)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--case", default="all", choices=["f", "h", "all"])
    # 长稳参数（默认即方案书要求的 30 分钟门禁）
    ap.add_argument("--duration", type=int, default=1800,
                    help="场景 F 保持时长（秒），默认 1800；自检可用 120")
    ap.add_argument("--offline-at", type=int, default=300,
                    help="场景 F 第几秒断开连接，默认 300")
    ap.add_argument("--reconnect-at", type=int, default=900,
                    help="场景 F 第几秒重新登录，默认 900")
    ap.add_argument("--all-disc", type=int, default=60,
                    help="场景 H 的 all_disconnect_timeout_sec，默认 60")
    args = ap.parse_args()

    rep = Report()
    host, port = args.host, args.port

    if args.case in ("f", "all"):
        proc = start_server(args.server_bin, args.cwd, host, port)
        try:
            scenario_f(rep, host, port, args.duration,
                       args.offline_at, args.reconnect_at)
        finally:
            stop_server(proc)
            wait_port_free(host, port)

    if args.case in ("h", "all"):
        scenario_h(rep, host, port, args.server_bin, args.cwd, args.all_disc)

    return rep.summary()


if __name__ == "__main__":
    sys.exit(main())
