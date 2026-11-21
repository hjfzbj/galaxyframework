# -*- coding: utf-8 -*-
"""S10 第 12 章 L2 运行期验收：录像回放（F-49 / 12.1…12.3 / 12.5）。

用法：
  python tests/check_s10_ch12_runtime.py [--replay <真实整局录像.sgsr>]

前置：
  1) 客户端已编译并安装（examples/install-release/sanguosha_client/bin/sgs_replay_viewer.exe）；
  2) 存在一份**真实整局**录像（由 sgs_headless / 正式客户端录制，禁止手工伪造）：
     默认取 examples/build-release/sanguosha_client/ch12_replays 下最新的 *.sgsr。

退出码：0 = 全部 PASS；1 = 有 FAIL / 缺少前置。

判据纪律：
  · 每个 PASS 都附退出码与关键输出，不以"没崩"判通过；
  · 三类坏文件均由**真实录像**做最小字节修改生成（版本/CRC/fp），并显式断言错误码；
  · 版本门禁必须在 CRC 之前：版本坏文件的输出里不得出现 CRC 失败。
"""
import io
import json
import os
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(CLIENT))
BIN = os.path.join(ROOT, "examples", "install-release", "sanguosha_client", "bin")
EXE = os.path.join(BIN, "sgs_replay_viewer.exe")
DEFAULT_REPLAY_DIR = os.path.join(ROOT, "examples", "build-release", "sanguosha_client",
                                  "ch12_replays")
# ★V12-5：含 SnapshotPush(0x110A) 的整局录像目录（由 sgs_headless --snapshot-interval 录制）
SNAPSHOT_REPLAY_DIRS = [
    os.path.join(ROOT, "examples", "build-release", "sanguosha_client",
                 "ch12_replays_snapshot"),
]
# ★V12-1 要求「普通场 + PVE 各一」：普通场由 3 个真实无头客户端打 identity_normal 录制
NORMAL_REPLAY_DIRS = [
    os.path.join(ROOT, "examples", "build-release", "sanguosha_client",
                 "ch12_replays_normal"),
]
WORK = os.path.join(ROOT, "examples", "build-release", "sanguosha_client", "ch12_verify")


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def section(self, title):
        print("\n== %s ==" % title)

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            print("  [PASS] %s" % name)
        else:
            self.failed += 1
            print("  [FAIL] %s  %s" % (name, detail))


# ---------------------------------------------------------------- 运行/解析

def run(args, timeout=240, offscreen=True):
    env = os.environ.copy()
    if offscreen:
        env["QT_QPA_PLATFORM"] = "offscreen"
    else:
        # 截图必须是真窗口：offscreen 的 grabWindow() 取不到内容（shot.ok=0）
        env.pop("QT_QPA_PLATFORM", None)
    env["QT_QPA_FONTDIR"] = r"C:\Windows\Fonts"
    p = subprocess.run([EXE] + args, cwd=BIN, env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode("utf-8", "replace")


def kv_of(out):
    d = {}
    for line in out.splitlines():
        if "=" in line and not line.startswith(" "):
            k, v = line.split("=", 1)
            k = k.strip()
            if k and all(ch.isalnum() or ch in "._" for ch in k):
                d[k] = v.strip()
    return d


def qml_warnings(out):
    bad = []
    for line in out.splitlines():
        low = line.lower()
        if "createplatformopenglcontext" in low:
            continue  # offscreen 插件的已知无害告警
        if "qml:" in low or "typeerror" in low or "referenceerror" in low \
           or "is not defined" in low or "unable to assign" in low:
            bad.append(line)
    return bad


# ---------------------------------------------------------------- 录像字节手术

def be16(b, o):
    return struct.unpack(">H", b[o:o + 2])[0]


def be32(b, o):
    return struct.unpack(">I", b[o:o + 4])[0]


def parse_sgsr(path):
    data = bytearray(open(path, "rb").read())
    assert bytes(data[:4]) == b"SGSR", "bad magic"
    assert be16(data, 4) == 2, "bad fmt"
    off = 6
    meta = {}

    def vs():
        nonlocal off
        n = be16(data, off)
        s = bytes(data[off + 2:off + 2 + n])
        start = off
        off += 2 + n
        return s, start, n

    meta["client_version"], meta["client_off"], meta["client_len"] = vs()
    meta["core_version"], meta["core_off"], meta["core_len"] = vs()
    meta["proto_version"], meta["proto_off"], meta["proto_len"] = vs()
    vs()  # mode_id
    seat = data[off]; off += 1
    off += 4 + 4 + 4  # play_time + ask_preset + ask_default
    off += 1 + 8       # lord_seat + start_ts
    pc = data[off]; off += 1
    for _ in range(pc):
        off += 1 + 8
        n = be16(data, off); off += 2 + n
        off += 1
    off += seat * 24
    header_end = off
    footer_size = 4 + 1 + 1 + seat * 7 + 4 + 4
    records_end = len(data) - footer_size
    assert records_end >= header_end, "bad records region"

    frames = []
    p = header_end
    while p < records_end:
        seq = struct.unpack(">Q", data[p:p + 8])[0]; p += 8
        msg = be16(data, p); p += 2
        plen = be32(data, p); p += 4
        p += plen
        fp_off = p
        fp = struct.unpack(">Q", data[p:p + 8])[0]; p += 8
        p += 4
        frames.append({"seq": seq, "msg": msg, "fp": fp, "fp_off": fp_off})
    meta.update({"data": data, "seat": seat, "header_end": header_end,
                 "records_end": records_end, "footer_size": footer_size,
                 "frames": frames})
    return meta


def fix_crc(d):
    crc = zlib.crc32(bytes(d[:-8])) & 0xFFFFFFFF
    d[-8:-4] = struct.pack(">I", crc)


def write_version_bad(src, dst):
    m = parse_sgsr(src)
    d = m["data"]
    n = m["client_len"]
    d[m["client_off"] + 2:m["client_off"] + 2 + n] = b"9" * n   # 等长篡改，CRC 不动
    open(dst, "wb").write(d)


def write_version_bad_at(src, dst, prefix):
    """按字段（client/core/proto）等长篡改版本串，CRC 不动。

    ★V12-3 要求三版本任一不匹配即拒绝；只测 client 会漏掉 core/proto 比较。
    """
    m = parse_sgsr(src)
    d = m["data"]
    off = m[prefix + "_off"]
    n = m[prefix + "_len"]
    d[off + 2:off + 2 + n] = b"9" * n
    open(dst, "wb").write(d)


def write_crc_bad(src, dst):
    m = parse_sgsr(src)
    d = m["data"]
    pos = (m["header_end"] + m["records_end"]) // 2
    d[pos] ^= 0xFF
    open(dst, "wb").write(d)


def write_fp_bad(src, dst):
    m = parse_sgsr(src)
    d = m["data"]
    frames = m["frames"]
    pick = None
    for i in range(len(frames) // 2, len(frames)):
        if frames[i]["fp"] != 0 and frames[i]["msg"] in (0x1104, 0x1108, 0x110A, 0x110E):
            pick = i
            break
    assert pick is not None, "no frame with state_fp"
    o = frames[pick]["fp_off"]
    d[o:o + 8] = struct.pack(">Q", frames[pick]["fp"] ^ 1)
    fix_crc(d)
    open(dst, "wb").write(d)
    return pick


def write_empty(src, dst):
    m = parse_sgsr(src)
    d = m["data"]
    header = bytes(d[:m["header_end"]])
    seat = m["seat"]
    body = struct.pack(">I", 0) + bytes([0, seat]) + bytes(seat * 7)
    crc = zlib.crc32(header + body) & 0xFFFFFFFF
    open(dst, "wb").write(header + body + struct.pack(">I", crc) + b"END.")


def find_snapshot_replay():
    """在快照录像目录里找一份含 0x110A 的真实整局录像（取最新）。

    返回 (mtime, path, snapshot_frames, total_frames)；找不到返回 None。
    """
    best = None
    for d in SNAPSHOT_REPLAY_DIRS:
        if not os.path.isdir(d):
            continue
        for n in os.listdir(d):
            if not n.lower().endswith(".sgsr"):
                continue
            path = os.path.join(d, n)
            try:
                m = parse_sgsr(path)
            except Exception:  # noqa: BLE001 —— 半截文件直接跳过，不参与判定
                continue
            n_snap = sum(1 for f in m["frames"] if f["msg"] == 0x110A)
            if n_snap <= 0:
                continue
            key = os.path.getmtime(path)
            if best is None or key > best[0]:
                best = (key, path, n_snap, len(m["frames"]))
    return best


def find_normal_replay():
    """在普通场录像目录里找一份真实 identity_normal 整局录像（取最新）。

    ★V12-1 明确要求「普通场 + PVE 各一」，只跑 PVE 样本属覆盖缺口。
    返回 (mtime, path, total_frames)；找不到返回 None。
    """
    best = None
    for d in NORMAL_REPLAY_DIRS:
        if not os.path.isdir(d):
            continue
        for n in os.listdir(d):
            if not n.lower().endswith(".sgsr") or not n.startswith("identity_normal"):
                continue
            path = os.path.join(d, n)
            try:
                m = parse_sgsr(path)
            except Exception:  # noqa: BLE001 —— 半截文件直接跳过
                continue
            if not m["frames"]:
                continue
            key = os.path.getmtime(path)
            if best is None or key > best[0]:
                best = (key, path, len(m["frames"]))
    return best


# ---------------------------------------------------------------- 主流程

def main():
    c = Checker()
    if not os.path.isfile(EXE):
        print("缺少查看器：%s" % EXE)
        return 1
    os.makedirs(WORK, exist_ok=True)

    replay = None
    if "--replay" in sys.argv:
        replay = sys.argv[sys.argv.index("--replay") + 1]
    elif os.path.isdir(DEFAULT_REPLAY_DIR):
        cands = [os.path.join(DEFAULT_REPLAY_DIR, n) for n in os.listdir(DEFAULT_REPLAY_DIR)
                 if n.lower().endswith(".sgsr")]
        if cands:
            replay = max(cands, key=os.path.getmtime)
    if not replay or not os.path.isfile(replay):
        print("缺少真实整局录像：请先用 sgs_headless --record-dir 打一局，"
              "或用 --replay 指定。")
        return 1
    print("真实录像：%s (%d bytes)" % (replay, os.path.getsize(replay)))

    ver_bad = os.path.join(WORK, "bad_version.sgsr")
    crc_bad = os.path.join(WORK, "bad_crc.sgsr")
    fp_bad = os.path.join(WORK, "bad_fp.sgsr")
    empty = os.path.join(WORK, "empty.sgsr")
    write_version_bad(replay, ver_bad)
    write_crc_bad(replay, crc_bad)
    bad_idx = write_fp_bad(replay, fp_bad)
    write_empty(replay, empty)

    # ---------------- C12-2 正常回放 + C12-6 跳转一致 + C12-7 导出 ----------------
    c.section("C12-2 / C12-6 / C12-7 正常回放、跳转一致性、JSON 导出")
    export = os.path.join(WORK, "battle_report.json")
    if os.path.exists(export):
        os.remove(export)
    rc, out = run(["--replay-dump", "--replay", replay, "--replay-export", export])
    print(out.strip())
    d = kv_of(out)
    frames = int(d.get("replay.frames", "0"))
    c.check("C12-2 退出码 0", rc == 0, "rc=%d" % rc)
    c.check("C12-2 帧数 > 0", frames > 0, "frames=%d" % frames)
    c.check("C12-2 逐帧 fp 零失配", d.get("replay.mismatch") == "0",
            "mismatch=%s" % d.get("replay.mismatch"))
    c.check("C12-2 first_bad = -1", d.get("replay.first_bad") == "-1")
    c.check("C12-2 result=ok", d.get("replay.result") == "ok")
    turns = int(d.get("replay.turns", "0"))
    c.check("C12-6 回合索引 > 0", turns > 0, "turns=%d" % turns)
    c.check("C12-6 正/逆序跳转全部一致", d.get("replay.seek.bad") == "0"
            and int(d.get("replay.seek.total", "0")) == turns * 2,
            "seek=%s/%s" % (d.get("replay.seek.bad"), d.get("replay.seek.total")))
    c.check("C12-7 导出成功", d.get("replay.export") == "ok" and os.path.isfile(export))
    if os.path.isfile(export):
        try:
            rep = json.load(io.open(export, "r", encoding="utf-8"))
            ok_json = True
        except Exception as exc:  # noqa
            rep, ok_json = {}, False
            print("  json error: %s" % exc)
        c.check("C12-7 JSON 可解析", ok_json)
        c.check("C12-7 JSON 含 header/turns/frames/footer",
                all(k in rep for k in ("header", "turns", "frames", "footer")))
        c.check("C12-7 JSON 帧数与回放一致",
                len(rep.get("frames", [])) == frames
                and len(rep.get("turns", [])) == turns,
                "json_frames=%d json_turns=%d" %
                (len(rep.get("frames", [])), len(rep.get("turns", []))))
        c.check("C12-7 JSON 记录三版本与结果",
                "client_version" in rep.get("header", {})
                and "total_frames" in rep.get("footer", {}))

    # ---------------- C12-3 版本门禁 ----------------
    c.section("C12-3 版本门禁（必须先于 CRC）")
    rc, out = run(["--replay-dump", "--replay", ver_bad])
    d = kv_of(out)
    c.check("C12-3 退出码 3", rc == 3, "rc=%d" % rc)
    c.check("C12-3 error_code=3", d.get("replay.error_code") == "3")
    c.check("C12-3 提示升级", "升级" in out)
    c.check("C12-3 未报 CRC（证明门禁在 CRC 之前）", "CRC" not in out)

    # ★三版本逐一验证：core / proto 任一不匹配也必须拒绝（V12-3 原文）
    for field, label in (("core", "core"), ("proto", "proto")):
        p = os.path.join(WORK, "bad_version_%s.sgsr" % field)
        write_version_bad_at(replay, p, field)
        rc2, out2 = run(["--replay-dump", "--replay", p])
        d2 = kv_of(out2)
        print("C12-3(%s) rc=%d error_code=%s" % (label, rc2, d2.get("replay.error_code")))
        c.check("C12-3 %s 版本不匹配被拒（rc=3）" % label, rc2 == 3, "rc=%d" % rc2)
        c.check("C12-3 %s 版本不匹配提示升级且无 CRC" % label,
                "升级" in out2 and "CRC" not in out2, out2.strip()[:160])

    # ---------------- C12-4 CRC ----------------
    c.section("C12-4 CRC 校验")
    rc, out = run(["--replay-dump", "--replay", crc_bad])
    d = kv_of(out)
    c.check("C12-4 退出码 2", rc == 2, "rc=%d" % rc)
    c.check("C12-4 error_code=2", d.get("replay.error_code") == "2")
    c.check("C12-4 错误文本含 CRC", "CRC" in out)

    # ---------------- C12-5 fp 失配 ----------------
    c.section("C12-5 单帧 fp 失配立即中止")
    rc, out = run(["--replay-dump", "--replay", fp_bad])
    d = kv_of(out)
    print(out.strip())
    c.check("C12-5 退出码 1", rc == 1, "rc=%d" % rc)
    c.check("C12-5 mismatch>=1", int(d.get("replay.mismatch", "0")) >= 1,
            "mismatch=%s" % d.get("replay.mismatch"))
    c.check("C12-5 first_bad 定位到篡改帧", d.get("replay.first_bad") == str(bad_idx),
            "first_bad=%s expect=%d" % (d.get("replay.first_bad"), bad_idx))
    c.check("C12-5 错误含 seq 与期望/实际 fp",
            "seq=" in out and "期望 fp=" in out and "实际 fp=" in out)
    c.check("C12-5 中止后未继续走完（result=error）", d.get("replay.result") == "error")

    # ---------------- C12-8 空录像 ----------------
    c.section("C12-8 0 帧必须判失败")
    rc, out = run(["--replay-dump", "--replay", empty])
    d = kv_of(out)
    c.check("C12-8 退出码 1", rc == 1, "rc=%d" % rc)
    c.check("C12-8 frames=0", d.get("replay.frames") == "0")
    c.check("C12-8 明确报空录像", "空录像" in out)

    # ---------------- C12-9 GUI 取证 ----------------
    c.section("C12-9 GUI 画面取证（正常态 / 错误态）")
    shot_ok = os.path.join(WORK, "replay_normal.png")
    shot_err = os.path.join(WORK, "replay_error.png")
    for label, path, args in (
            ("正常态", shot_ok, ["--replay", replay]),
            ("错误态", shot_err, ["--replay", crc_bad])):
        for f in (path,):
            if os.path.exists(f):
                os.remove(f)
        rc, out = run(args + ["--dump-shot", path, "--shot-size", "1280x800",
                              "--shot-delay", "3000"], timeout=180, offscreen=False)
        d = kv_of(out)
        c.check("C12-9 %s 截图成功" % label,
                rc == 0 and d.get("shot.ok") == "1", "rc=%d shot.ok=%s" % (rc, d.get("shot.ok")))
        c.check("C12-9 %s 截图非空白" % label,
                os.path.isfile(path) and os.path.getsize(path) > 8000,
                "%d bytes" % (os.path.getsize(path) if os.path.isfile(path) else 0))
        warns = qml_warnings(out)
        c.check("C12-9 %s 零 QML 告警" % label, not warns, "; ".join(warns[:3]))

    # ---------------- C12-11 断线重连录像（SnapshotPush 重置） ----------------
    #   ★V12-5 的可自动执行版本：录像中必须**真实含 0x110A**（由服务端对 0x1206 的
    #     应答产生，不是手工伪造）。判据 = 逐帧 fp 零失配 + 该帧前后状态继续可推进。
    c.section("C12-11 快照重置录像（真实 0x110A SnapshotPush）")
    found = find_snapshot_replay()
    c.check("C12-11 存在含 0x110A 的真实整局录像", found is not None,
            "未找到：请用 sgs_headless --debug-tools --snapshot-interval 1 "
            "--record-dir examples/build-release/sanguosha_client/ch12_replays_snapshot 录一局")
    if found is not None:
        _, snap_replay, snap_n, snap_total = found
        print("快照录像：%s（0x110A=%d 帧 / 共 %d 帧）" % (snap_replay, snap_n, snap_total))
        rc, out = run(["--replay-dump", "--replay", snap_replay])
        print(out.strip())
        d = kv_of(out)
        c.check("C12-11 退出码 0", rc == 0, "rc=%d" % rc)
        c.check("C12-11 全帧回放（frames=%d）" % snap_total,
                int(d.get("replay.frames", "0")) == snap_total,
                "frames=%s" % d.get("replay.frames"))
        c.check("C12-11 跨快照逐帧 fp 零失配", d.get("replay.mismatch") == "0",
                "mismatch=%s" % d.get("replay.mismatch"))
        c.check("C12-11 first_bad = -1", d.get("replay.first_bad") == "-1")
        c.check("C12-11 快照后跳转仍一致",
                d.get("replay.seek.bad") == "0"
                and int(d.get("replay.seek.total", "0"))
                == int(d.get("replay.turns", "0")) * 2,
                "seek=%s/%s turns=%s" % (d.get("replay.seek.bad"),
                                         d.get("replay.seek.total"), d.get("replay.turns")))
        c.check("C12-11 result=ok", d.get("replay.result") == "ok")

    # ---------------- C12-12 普通场样本回放（V12-1 的“普通场”一半） ----------------
    c.section("C12-12 普通场（identity_normal）录像回放一致")
    normal = find_normal_replay()
    c.check("C12-12 存在真实普通场整局录像", normal is not None,
            "未找到：请用 3 个真实客户端打 identity_normal 并用 --record-dir 录制到 "
            "examples/build-release/sanguosha_client/ch12_replays_normal")
    if normal is not None:
        _, npath, ntotal = normal
        print("普通场录像：%s（%d 帧）" % (npath, ntotal))
        rc, out = run(["--replay-dump", "--replay", npath])
        print(out.strip())
        d = kv_of(out)
        c.check("C12-12 退出码 0", rc == 0, "rc=%d" % rc)
        c.check("C12-12 全帧回放（frames=%d）" % ntotal,
                int(d.get("replay.frames", "0")) == ntotal,
                "frames=%s" % d.get("replay.frames"))
        c.check("C12-12 逐帧 fp 零失配", d.get("replay.mismatch") == "0",
                "mismatch=%s" % d.get("replay.mismatch"))
        c.check("C12-12 first_bad = -1", d.get("replay.first_bad") == "-1")
        c.check("C12-12 回合跳转仍一致",
                d.get("replay.seek.bad") == "0"
                and int(d.get("replay.seek.total", "0"))
                == int(d.get("replay.turns", "0")) * 2,
                "seek=%s/%s turns=%s" % (d.get("replay.seek.bad"),
                                         d.get("replay.seek.total"), d.get("replay.turns")))
        c.check("C12-12 result=ok", d.get("replay.result") == "ok")

    print("\n------ 汇总 ------")
    print("PASS=%d FAIL=%d" % (c.passed, c.failed))
    return 0 if c.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
