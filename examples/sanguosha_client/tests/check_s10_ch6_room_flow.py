#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""tests/check_s10_ch6_room_flow.py —— 第 6 章房间链路真机自动化（M6-3/M6-4/M6-5/M6-10/M6-13）

为什么要这个脚本：
    第 6 章的手动项（M6-3/4/5/10/13）判据是「客户端与服务端真实往返的行为」，
    既不是纯静态文本（L1 能查），也不是单页渲染（L2 能查）。原先只能人开两个
    GUI 客户端对点。本脚本用两个 `sgs_headless.exe` 进程 + 真实 `galaxy_server.exe`
    把这段链路跑成可复跑的门禁：房主侧建房 → 客侧三类密码回执 → 入房 →
    改配置 1s 同步 → 踢人 → 离开。

前置：
    1) galaxy_server.exe 已从 install-release/windows-x64-mingw 启动（空房间状态）；
    2) 客户端已安装（scripts 用 install-release/sanguosha_client/bin/sgs_headless.exe）。

用法：
    python tests/check_s10_ch6_room_flow.py
    python tests/check_s10_ch6_room_flow.py --keep-logs
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_HEADLESS = os.path.join(
    ROOT, "examples", "install-release", "sanguosha_client", "bin", "sgs_headless.exe")

PASS, FAIL = [], []


def check(name, ok, detail=""):
    (PASS if ok else FAIL).append(name)
    print(("  [PASS] " if ok else "  [FAIL] ") + name + ("" if ok else "  " + detail))


def run_script(exe, script_path, wait=True):
    """跑一个剧本，返回 (rc, stdout_text)。"""
    p = subprocess.Popen([exe, "--script", script_path],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if not wait:
        return p, None
    out, _ = p.communicate(timeout=180)
    return p.returncode, out.decode("utf-8", "replace")


def wait_for(pattern, path, timeout=60):
    rx = re.compile(pattern)
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8", errors="replace") as f:
                txt = f.read()
            m = rx.search(txt)
            if m:
                return m
        time.sleep(0.2)
    return None


def prepare_script(src, dst, run_tag, room_id=None):
    """把仓库里的样例剧本复制成临时副本，改写账号与 room_id。

    为什么要改账号：框架对「断线但未归零」的座位有 120s 宽限期，固定账号在
    120s 内复跑会撞 AlreadyInRoom(2005)，脚本就不再可复跑。每次用带时间戳的
    账号，任何时刻都能重跑，且不依赖先清空服务端。
    """
    with open(src, "r", encoding="utf-8") as f:
        doc = json.load(f)
    for st in doc.get("steps", []):
        user = st.get("user")
        if isinstance(user, str) and "@" in user:
            name, domain = user.split("@", 1)
            st["user"] = "%s_%s@%s" % (name, run_tag, domain)
        if room_id is not None and st.get("action") in ("room_join", "room_join_expect"):
            st["room_id"] = room_id
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, indent=2)
    return dst


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--headless", default=DEFAULT_HEADLESS)
    ap.add_argument("--keep-logs", action="store_true")
    args = ap.parse_args()

    if not os.path.exists(args.headless):
        print("headless not found: " + args.headless)
        return 2

    tmp = tempfile.mkdtemp(prefix="s10ch6_")
    run_tag = time.strftime("%H%M%S")

    # ---------------- M6-4 场景①：无可加入房间时 quickJoin 必须回 2001 ----------------
    print("\n[M6-4 快速加入无房不自动建房]")
    probe = prepare_script(os.path.join(HERE, "m6_probe_noroom.json"),
                           os.path.join(tmp, "m6_probe_noroom.json"), run_tag)
    rc, out = run_script(args.headless, probe)
    check("M6-4a/无房 quickJoin 回 2001", "quick_join_expect got=2001 want=2001" in out, out[-400:])
    counts = [int(x) for x in re.findall(r"room_list count=(\d+)", out)]
    check("M6-4b/失败前后房间数不变（未自动建房）",
          len(counts) >= 2 and counts[0] == counts[1],
          "counts=%r" % (counts,))
    check("M6-4c/剧本正常退出", rc == 0, "rc=%d" % rc)

    # ---------------- 房主：建房 + 改配置 + 踢人 + 离开 ----------------
    print("\n[M6-2 / M6-5 / M6-10 房主侧建房与房主功能]")
    host_script = prepare_script(os.path.join(HERE, "m6_room_host.json"),
                                 os.path.join(tmp, "m6_room_host_%s.json" % run_tag), run_tag)
    host_log = os.path.join(tmp, "host.log")
    hf = open(host_log, "w", encoding="utf-8")
    host = subprocess.Popen([args.headless, "--script", host_script],
                            stdout=hf, stderr=subprocess.STDOUT)
    m = wait_for(r"room_create_ok room_id=(\d+)", host_log, timeout=40)
    if m is None:
        hf.close()
        host.kill()
        print(open(host_log, encoding="utf-8", errors="replace").read())
        check("M6-2a/建房成功（拿到 room_id）", False, "no room_create_ok")
        return 1
    room_id = int(m.group(1))
    print("  room_id=%d" % room_id)

    # 客侧：把 room_id 回填进剧本副本（不修改仓库里的样例文件）
    guest_path = prepare_script(os.path.join(HERE, "m6_room_guest.json"),
                                os.path.join(tmp, "m6_room_guest_%d.json" % room_id),
                                run_tag, room_id=room_id)

    time.sleep(1.5)
    print("\n[M6-3 客侧：三类密码回执与入房]")
    grc, gout = run_script(args.headless, guest_path)
    host.wait(timeout=180)
    hf.close()
    hout = open(host_log, encoding="utf-8", errors="replace").read()

    check("M6-2b/建房请求字段（encrypted=1, allow_chat=0, allow_spectate=1）",
          "encrypted=1 allow_chat=0 allow_spectate=1" in hout, hout[:600])
    check("M6-3a/错密码回 2004（不跳页、连接不断）",
          "room_join_expect got=2004 want=2004" in gout, gout[:800])
    check("M6-3b/超长密码（>32 字节）回 2014",
          "room_join_expect got=2014 want=2014" in gout, gout[:800])
    check("M6-3c/正确密码入房成功", "room_join_ok" in gout, gout[:800])
    check("M6-4d/房间列表行带 encrypted=1（锁徽数据源）",
          re.search(r"room_row .*encrypted=1", gout) is not None, gout[:800])

    print("\n[M6-5 建房参数落地与改配置 1s 同步]")
    check("M6-5a/建房参数即时落地（play_time=90 / allow_chat=0 / allow_spectate=1）",
          re.search(r"room_dump .*play_time=90 allow_chat=0 allow_spectate=1", hout) is not None,
          hout[:1200])
    check("M6-5b/改配置回执 ok + 服务端推 evt=7 + 值=15/聊天开",
          re.search(r"room_config_ack ok=1 code=0 .*play_time=15 allow_chat=1", hout) is not None
          and "room_event evt=7" in hout,
          hout[:1600])
    check("M6-5c/客侧 1s 内看到配置变更（真值，非乐观值）",
          re.search(r"room_dump .*play_time=15 allow_chat=1", gout) is not None, gout[:1600])

    print("\n[M6-10 / M6-13 事件与离开]")
    check("M6-10a/客侧收到 PlayerKicked(evt=4)", "waited_room_event evt=4" in gout, gout[-600:])
    check("M6-10b/房主侧座位表减员到 1",
          re.search(r"room_dump .*players=1", hout) is not None, hout[-800:])
    check("M6-13/等待房离开直接成功（无二次确认）", "room_leave_ok" in hout, hout[-400:])

    print("\n==== 结果：%d 通过 / %d 失败 ====" % (len(PASS), len(FAIL)))
    if not args.keep_logs:
        try:
            for f in os.listdir(tmp):
                os.remove(os.path.join(tmp, f))
            os.rmdir(tmp)
        except OSError:
            pass
    return 0 if not FAIL else 1


if __name__ == "__main__":
    sys.exit(main())
