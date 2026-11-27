#!/usr/bin/env python3
# tests/check_s10_ch2.py —— S10 第 2 章「契约补齐与 GUI 数据通道」L1 静态验收
#
# 对应《三国杀客户端UI开发方案书》2.6 验收表 V2-1…V2-25 中**可静态判定**的项，
# 并合并 check_i18n_keys.py 的文案差集（V2-15 / V2-18）。
#
# ★本脚本只扫源码文本，不链接 C++、不起服务端、不建 CMake test 目标
#   （方案书 1.5 第 5 条：禁止白盒单元测试）。端到端与真机项见 V2-2 / V2-3 等，
#   由 test_s9_all.py 与人工步骤承担。
#
# 用法（可在仓库任意 CWD 下执行）：
#   python examples/sanguosha_client/tests/check_s10_ch2.py
# 退出码 0 = 全绿；非 0 = 存在 FAIL。
import hashlib
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
EXAMPLES = os.path.dirname(CLIENT)
REPO = os.path.dirname(EXAMPLES)
PLUGIN = os.path.join(EXAMPLES, "sanguosha_cpp_plugin")

sys.path.insert(0, HERE)

P = {
    "gc": os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp"),
    "gh": os.path.join(CLIENT, "modules", "game", "include", "game_client.h"),
    "mc": os.path.join(CLIENT, "modules", "game", "src", "mock_game_client.cpp"),
    "mh": os.path.join(CLIENT, "modules", "game", "include", "mock_game_client.h"),
    "hcm": os.path.join(CLIENT, "modules", "game", "src", "hand_cards_model.cpp"),
    "apd": os.path.join(CLIENT, "modules", "game", "src", "auto_play_driver.cpp"),
    "i18n": os.path.join(CLIENT, "apps", "sgs_qt", "qml", "js", "i18n.js"),
    "qtmain": os.path.join(CLIENT, "apps", "sgs_qt", "main.cpp"),
    "hlmain": os.path.join(CLIENT, "apps", "sgs_headless", "main.cpp"),
    "sess": os.path.join(PLUGIN, "src", "game", "session.cpp"),
    "codec": os.path.join(PLUGIN, "src", "codec", "game.cpp"),
    "proto_s": os.path.join(PLUGIN, "sgs_core", "src", "proto", "sgs_game.proto"),
    "proto_c": os.path.join(CLIENT, "sgs_core", "src", "proto", "sgs_game.proto"),
    "ver_s": os.path.join(PLUGIN, "sgs_core", "include", "sgs", "version.h"),
    "ver_c": os.path.join(CLIENT, "sgs_core", "include", "sgs", "version.h"),
}

MOCK_ONLY_INVOKABLE = {"setEventIntervalMs", "pauseMockEvents", "resetMock"}
# Mock 专有的**驱动内部**信号（askResolved / logLine / mockEventPushed）。
# 它们不参与 QML 绑定，不破坏「QML 零改动切换」，故从契约差异中排除；
# 除此之外的属性 / 信号 / Q_INVOKABLE 集合必须零差异（2.4 / V2-17）。
MOCK_ONLY_SIGNALS = {"askResolved", "logLine", "mockEventPushed"}
ASK_STATE_KEYS = {"askSeq", "deciderSeat", "actorSeat", "askType",
                  "timeoutMs", "turnSeat", "phaseId"}
DATA_JSON = ["cards_standard.json", "heroes_standard.json",
             "cards_desc_identity.json", "ai_cooperation.json", "ai_weights.json"]
PROTO_FILES = ["sgs_game.proto", "sgs_room.proto", "sgs_account.proto",
               "sgs_announce.proto", "sgs_leaderboard.proto"]
SHARED_HEADERS = ["version.h", "event.h", "ask.h"]


def read(path):
    try:
        with open(path, encoding="utf-8", errors="ignore") as f:
            return f.read()
    except OSError:
        return ""


def sha(path):
    try:
        with open(path, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()
    except OSError:
        return ""


def body(text, signature):
    """取 C++ 函数体（从签名后第一个 { 到配对的 }）。"""
    m = re.search(signature, text)
    if not m:
        return ""
    start = text.find("{", m.end())
    if start < 0:
        return ""
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    return ""


def props(text):
    return set(re.findall(r'Q_PROPERTY\s*\(\s*[^()\n]*?\b(\w+)\s+READ\b', text))


def invokables(text):
    out = set()
    for m in re.finditer(r'Q_INVOKABLE\s+(.{0,200}?)\(', text, re.S):
        name = re.search(r'(\w+)\s*$', m.group(1).strip())
        if name:
            out.add(name.group(1))
    return out


def signals(text):
    m = re.search(r'\b(?:signals|Q_SIGNALS)\s*:', text)
    if not m:
        return set()
    tail = text[m.end():]
    # 必须把 `private slots:` 也当作 signals 段的结束，否则槽函数
    # （onMockTick / onMatchTick）会被误算成 Mock 专有信号。
    end = re.search(r'\b(?:public|private|protected)(?:\s+slots)?\s*:|^\}\s*;',
                    tail, re.M)
    seg = tail[:end.start()] if end else tail
    return set(re.findall(r'\bvoid\s+(\w+)\s*\(', seg))


def version_macros(text):
    return dict(re.findall(r'#define\s+(SGS_\w*VERSION\w*)\s+"([^"]+)"', text))


class Report:
    def __init__(self):
        self.ok = 0
        self.bad = 0

    def check(self, vid, cond, good, bad):
        if cond:
            self.ok += 1
            print("[PASS] %s → %s" % (vid, good))
        else:
            self.bad += 1
            print("[FAIL] %s → %s" % (vid, bad))


def main():
    r = Report()
    t = {k: read(v) for k, v in P.items()}
    for key in ("gc", "gh", "mc", "mh", "sess", "codec", "proto_s", "ver_s"):
        if not t[key]:
            print("FATAL: 缺少源码文件 %s" % P[key])
            return 2

    gc, gh, mc, mh = t["gc"], t["gh"], t["mc"], t["mh"]
    de = body(gc, r'bool decode_event\(')
    ae = body(gc, r'void GameClient::applyEvent\(')
    oa = body(gc, r'void GameClient::onAsk\(')
    rp = body(gc, r'void GameClient::refreshPlayersFromState\(')
    rsi = body(gc, r'void GameClient::refreshSelfSeatInfo\(')
    onstate = body(gc, r'void GameClient::onAskStatePush\(')
    enc = body(t["codec"], r'bool encode_ask_state_push\(')
    ia = body(t["sess"], r'void GameSession::issue_ask\(')

    # ---- V2-3：真实联机字段的契约侧（解码实现） ----
    r.check("V2-3a/G-01+G-02",
            'fld_i64(p, 9' in oa and '"timeout_ms"' in oa and
            'fld_i64(p, 4' in oa and '"actor"' in oa,
            "onAsk 读 field9 timeout_ms / field4 actor_seat",
            "onAsk 未读 timeout_ms 或 actor")
    r.check("V2-3b/G-05+G-06",
            'equipSlotRows.push_back(cm)' in rp
            and 'sizeof(ps.equip_slots)' in rp and 'si < kSlotCount' in rp
            and '"judgeArea"' in rp and '"equipSlots"' in rp,
            "equipSlots 行数由核心数组长度推导且 judgeArea 已进座位行",
            "equipSlots / judgeArea 契约缺失")

    # ---- V2-4 / V2-6：座位刷新顺序与 fp 零影响 ----
    pos = [ae.find(x) for x in ("refreshPlayersFromState()",
                                "refreshSelfSeatInfo()",
                                "emit playersUpdated()",
                                "emit eventPushed(em)")]
    r.check("V2-4a/G-04",
            all(0 <= x < pos[3] for x in pos[:3]),
            "三刷新均在 emit eventPushed 之前",
            "座位刷新顺序不对或不在 applyEvent 内")
    writes = re.findall(r'state_->\w+\s*=|state_->data_\.\w+\s*=', rp)
    r.check("V2-6a/G-04 不写 state_",
            bool(rp) and not writes,
            "refreshPlayersFromState 只写模型，不触碰 state_",
            "检测到写 state_ 的语句: %s" % writes)

    # ---- V2-5：Ask 超时通知 ----
    r.check("V2-5a/G-03",
            'onAskTimeout' in gc and 'askTimedOut' in gh and
            'currentAsk_ = QVariant()' in gc,
            "onAskTimeout 清 currentAsk_ 并发 askTimedOut(quint64)",
            "Ask 超时通知契约缺失")

    # ---- V2-7：GUI / 无头共用数据加载 + 降级 ----
    r.check("V2-7a/G-07",
            'loadGameData' in t["qtmain"] and 'loadGameData' in t["hlmain"] and
            'qCritical' in t["qtmain"] and 'sgs_load_game_data' in gc and
            'SGS_DATA_DIR' in gc,
            "两 app 共用 sgs_load_game_data，缺失时 qCritical 降级",
            "GUI 数据通道未共用或降级提示缺失")
    data_ok = all(os.path.isfile(os.path.join(CLIENT, "sgs_core", "data", f))
                  for f in DATA_JSON)
    r.check("V2-7b/规则数据齐备", data_ok,
            "sgs_core/data 五个规则 JSON 齐备（含 cards_desc_identity）",
            "五个规则 JSON 有缺失")

    # ---- V2-8：QML 可调入口 ----
    inv = invokables(gh)
    need_inv = {"getModeInfo", "createPveSession", "leavePveSession",
                "debugEndGame", "devPing", "listAnnouncements",
                "queryLeaderboard", "requestToggleTrustee"}
    r.check("V2-8a/G-08",
            need_inv <= inv,
            "模式/公告/PVE/排行/托管/调试入口均为 Q_INVOKABLE",
            "缺少 Q_INVOKABLE: %s" % sorted(need_inv - inv))

    # ---- V2-9：CHOOSE_OPTIONS 选项下发（跨端三处） ----
    opt_files = set()
    for base in (os.path.join(PLUGIN, "sgs_core", "src"),
                 os.path.join(PLUGIN, "src")):
        for dirpath, _d, files in os.walk(base):
            for fn in files:
                if fn.endswith((".cpp", ".h", ".hpp")) and \
                        "option_ids" in read(os.path.join(dirpath, fn)):
                    opt_files.add(os.path.relpath(os.path.join(dirpath, fn), PLUGIN))
    codec_ok = all(t["codec"].count(x) >= 2
                   for x in ("add_uint32(3,", "add_string(7,", "add_string(8,"))
    decode_ok = all(x in oa for x in ('fld_i64(sub, 3', 'fld_str(sub, 7)',
                                      'fld_str(sub, 8)'))
    r.check("V2-9a/G-09+G-10",
            len(opt_files) >= 5 and codec_ok and decode_ok and 'option_skill_ids' in ia,
            "5 处填充点 + write_ask/encode_ask_push 两处编码 + 客户端解码齐全",
            "option_ids 填充点=%d 两处编码=%s 客户端解码=%s" %
            (len(opt_files), codec_ok, decode_ok))

    # ---- V2-10：三版本与双端一致性 ----
    vs, vc = version_macros(t["ver_s"]), version_macros(t["ver_c"])
    ver_ok = bool(vs) and vs == vc
    pv = vs.get("SGS_PROTOCOL_VERSION", "0.0")
    try:
        major, minor = (int(x) for x in pv.split("."))
        minor_ok = (major, minor) >= (1, 2)
    except ValueError:
        minor_ok = False
    proto_note = re.search(r'SGS_PROTOCOL_VERSION\s*=\s*"([^"]+)"', t["proto_s"])
    note_ok = bool(proto_note) and proto_note.group(1) == pv
    r.check("V2-10a/三版本一致 + MINOR",
            ver_ok and minor_ok and note_ok,
            "双端 version.h 一致，协议 %s 已 MINOR 递增，proto 注释同步" % pv,
            "版本不一致 / 未 MINOR 递增 / proto 注释不同步：双端=%s proto注释=%s" %
            (vs == vc, proto_note.group(1) if proto_note else "无"))

    pairs = []
    for f in SHARED_HEADERS:
        pairs.append((f, os.path.join("include", "sgs", f)))
    for f in PROTO_FILES:
        pairs.append((f, os.path.join("src", "proto", f)))
    for f in DATA_JSON:
        pairs.append((f, os.path.join("data", f)))
    mismatch = [name for name, rel in pairs
                if sha(os.path.join(PLUGIN, "sgs_core", rel)) !=
                sha(os.path.join(CLIENT, "sgs_core", rel))]
    r.check("V2-10b/sgs_core 双端同步",
            not mismatch,
            "13 个共享文件（3 头文件 + 5 proto + 5 规则 JSON）哈希一致",
            "双端不一致: %s" % mismatch)

    # ---- V2-11 / V2-12 / V2-13 / V2-14：数据查询与展示字段 ----
    heroes = read(os.path.join(CLIENT, "sgs_core", "data", "heroes_standard.json"))
    r.check("V2-11a/G-12",
            all(x in gh and x in mh for x in ("heroInfo(", "heroSkills(")) and
            "liubei" in heroes and "rende" in heroes and "jijiang" in heroes,
            "heroInfo/heroSkills 双端存在，刘备与【仁德】【激将】数据齐备",
            "武将查询接口或 liubei 数据缺失")
    r.check("V2-12a/G-11",
            '"marks"' in rsi and '"grantedSkills"' in rsi and
            re.search(r'\bcase\s+15\s*:', de) is not None,
            "selfSeatInfo 含 marks/grantedSkills，EVT_MARK_CHANGE 已放行",
            "标记 / 获得技能契约缺失")
    desc_s = os.path.join(PLUGIN, "sgs_core", "data", "cards_desc_identity.json")
    desc_c = os.path.join(CLIENT, "sgs_core", "data", "cards_desc_identity.json")
    r.check("V2-13a/G-13",
            sha(desc_s) == sha(desc_c) and sha(desc_s) != "" and
            "cardDesc(" in gh,
            "cards_desc_identity.json 双端一致且 cardDesc() 可读",
            "卡牌描述数据或接口缺失")
    hl = body(gc, r'int GameClient::handLimitOf\(')
    mhl = body(mc, r'int MockGameClient::handLimitOf\(')
    r.check("V2-14a/G-14+G-17",
            '"range"' in t["hcm"] and '"range"' in rp and
            'AskType::DISCARD' in hl and '"type"' in hl and 'seat == mySeat_' in hl and
            'kAskTypeDiscard' in mhl and '"type"' in mhl,
            "手牌模型与 equipSlots 均带 range；handLimitOf 双端仅在 ASK_DISCARD(5) "
            "且 decider==mySeat 时反推手牌上限",
            "攻击范围字段缺失，或手牌上限反推缺 ask_type 守卫（会把选牌误算成弃牌）")

    # ---- V2-16：选将期零新增契约 ----
    gp = props(gh)
    r.check("V2-16a/G-20",
            "hero_candidates" in oa and "fld_all_bytes(p, 13)" in oa and
            not ({"heroPicking", "matching", "heroPickPage"} & gp),
            "选将期复用现有契约（field13 候选 + currentAsk），无新增属性",
            "选将期契约或候选解码异常，或误加 UI 本地态属性")

    # ---- V2-17 / V4-4：契约一致性 ----
    mp = props(mh)
    gi, mi = invokables(gh), invokables(mh)
    gs, ms = signals(gh), signals(mh)
    only_real_p, only_mock_p = gp - mp, mp - gp
    only_real_i, only_mock_i = gi - mi, mi - gi - MOCK_ONLY_INVOKABLE
    only_real_s, only_mock_s = gs - ms, ms - gs - MOCK_ONLY_SIGNALS
    contract_ok = not (only_real_p or only_mock_p or only_real_i or
                       only_mock_i or only_real_s or only_mock_s)
    # ★契约数量也必须进门禁：只判"集合零差异"时，双端同时增删同一成员会假通过。
    #   Mock 专有白名单 = 3 个 Q_INVOKABLE + 3 个信号（12.9 假数据规范所需，合理保留）。
    # ★计数随协议扩展递增，扩展时**同批**改这里（否则就是漏改门禁）：
    #   第 4 章 C-16 改密 → Q_INVOKABLE 41→43、信号 51→52（属性不变）。
    #   第 5 章 5.2 版本门禁 → 属性 31→32（versionOk）、信号 52→53（versionOkChanged）。
    #   第 6 章 C-12/C-14 → 属性 32→33（roomTimer）、信号 53→57
    #     （roomTimerUpdated / roomTimerReceived / askLeaveReceived / kickSuggestReceived）。
    #   第 7 章 C-13 → 属性 33→34（pveEcho）、信号 57→58（pveConfigEchoed）、
    #     Q_INVOKABLE 43→47（createPveSessionWithConfig / heroCatalog /
    #     cardCountOfPack / heroPackId）。
    #   S10 昵称早判修复 → 属性 34→35（selfProfileLoaded）、信号 58→59
    #     （selfProfileLoadedChanged）。
    #   2026-11-13 录像列表（4.5.7 先选文件）→ Q_INVOKABLE 47→48（recordDir，
    #     双端同契约：GameClient 与 MockGameClient 各有一份只读实现）。
    #   2026-11-16 契约扩项① AOE 卡名 → Q_INVOKABLE 48→49（cardName(raw)，
    #     双端同签名；Mock 恒返回空串，走与正式环境完全相同的「查不到 → 回落」分支）。
    #   第 12 章录像回放 → 属性 35→47（replay* 12 项）、信号 59→63
    #     （replayStateChanged / replayFrameChanged / replayPlaybackChanged /
    #      replayErrorChanged）、Q_INVOKABLE 49→58（openReplay / closeReplay /
    #     replayStep / replaySeekFrame / replaySeekTurn / replayPlay / replayPause /
    #     replaySetSpeed / exportReplayJson×2）。
    #     Mock 为同签名「不可用」镜像（errorCode=1），保证 GameClient ⊆ MockGameClient。
    #   2026-11-23 服务端定时横幅（0x1023）→ 属性 47→51（bannerText/bannerSeq/
    #     bannerRepeat/bannerSpeed）、信号 63→64（bannerChanged）；双端同契约。
    #   2026-11-24 官方选将流程 → 属性 51→52（heroPickDone）、信号 64→65
    #     （heroPickDoneChanged）；双端同契约。
    counts_ok = (len(gp) == 52 and len(gs) == 65 and len(gi) == 58 and
                 len(mp) == 52 and
                 len(ms) - len(MOCK_ONLY_SIGNALS) == 65 and
                 len(mi) - len(MOCK_ONLY_INVOKABLE) == 58)
    r.check("V2-17a/契约一致性",
            contract_ok and counts_ok,
            "GameClient 契约 属性47/信号63/Q_INVOKABLE58（C-16 改密 + ch5 versionOk + ch6 roomTimer + ch7 C-13 + S10 selfProfileLoaded + recordDir + 契约扩项① cardName + 第 12 章 replay* 已含），"
            "Mock 为其超集（专有白名单 3 方法+3 信号）；实测 属性(%d)、信号(%d)、Q_INVOKABLE(%d)"
            % (len(gp), len(gs), len(gi)),
            "差异 属性+实:%s/仅Mock:%s 方法+实:%s/仅Mock:%s 信号+实:%s/仅Mock:%s" %
            (sorted(only_real_p), sorted(only_mock_p), sorted(only_real_i),
             sorted(only_mock_i), sorted(only_real_s), sorted(only_mock_s)))

    # ---- V2-19：Mock 选将假数据 ----
    # ★同时校验"真实 currentAsk 键"已同步到 Mock，否则 QML 零改动切换失效。
    mock_real_keys = ['"type"', '"seq"', '"min_choose"', '"max_choose"',
                      '"target_min"', '"target_max"', '"depth"', '"hero_candidates"']
    r.check("V2-19a/Mock 选将",
            "HERO_PICK" in mc and "timeout_ms" in mc and
            "hero_candidates" in mc and "option_id" in mc and
            all('QStringLiteral(%s)' % k in mc for k in mock_real_keys),
            "Mock 假 Ask 含 type=17 / 候选 / 倒计时 / option_id，且 currentAsk 真实键齐备",
            "Mock 选将假数据不完整或 currentAsk 键集与 GameClient 不一致")

    # ---- V2-20：21 个事件码全放行 ----
    cases = set(int(x) for x in re.findall(r'\bcase\s+(\d+)\s*:', de))
    r.check("V2-20a/C-01",
            cases == set(range(1, 22)),
            "decode_event 覆盖 1..21 全部事件码",
            "缺码: %s 多码: %s" % (sorted(set(range(1, 22)) - cases),
                                   sorted(cases - set(range(1, 22)))))

    # ---- V2-21：msg_id 全放行 + 展示键 ----
    # ★切片到 default: 而非 case 21:，避免依赖 case 的物理先后顺序（case 21 写在
    #   case 20 之前时旧写法会得空串、回退到"整个函数尾部"，判据范围漂移）。
    case20 = de[de.find("case 20:"):]
    if case20.find("default:") >= 0:
        case20 = case20[:case20.find("default:")]
    msgid_tbl = re.search(r'var\s+msgIdMap\s*=\s*\{(.*?)\n\};', t["i18n"], re.S)
    msgid_keys = set(re.findall(r'"([a-z_0-9]+)"\s*:', msgid_tbl.group(1))) if msgid_tbl else set()
    ap = body(gc, r'void GameClient::applyEvent\(')
    r.check("V2-21a/C-02+C-05",
            'round_start' in case20 and '!= QLatin1String' not in case20 and
            '!= "round_start"' not in case20 and
            '"msgId"' in ap and '"args"' in ap and
            len(msgid_keys) == 18 and 'evt' in msgid_keys and
            'var msgIdMap' in t["i18n"] and 'function msgText' in t["i18n"],
            "case 20 全放行，applyEvent 带 msgId/args，msgIdMap 独立分表 18 键含 evt",
            "msg_id 仍被过滤 / 展示键不在 applyEvent / msgIdMap 键数=%d 无 evt / 混表"
            % len(msgid_keys))

    # ---- V2-21b：Mock 假 msg_id 必须同为 18 个（含兜底 evt）----
    mock_ids = re.search(r'kMsgIds\[\]\s*=\s*\{(.*?)\};', mc, re.S)
    mock_id_keys = set(re.findall(r'"([a-z_0-9]+)"', mock_ids.group(1))) if mock_ids else set()
    r.check("V2-21b/Mock msg_id 全集",
            len(mock_id_keys) == 18 and mock_id_keys == msgid_keys,
            "Mock 假 EVT_MESSAGE(20) 与 msgIdMap 同为 18 键且逐项一致（含 evt）",
            "Mock 假 msg_id 集合=%d 项，与 msgIdMap 差集=%s" %
            (len(mock_id_keys), sorted(mock_id_keys ^ msgid_keys)))

    # ---- V2-22：C-03 扩展键 ----
    need_em = ['"targets"', '"costs"', '"cards"', '"fromArea"', '"toArea"']
    r.check("V2-22a/C-03",
            all('QStringLiteral(%s)' % k in gc for k in need_em) and
            "fld_all_bytes(payload, 3)" in gc,
            "em 透出 targets/costs/cards/fromArea/toArea，多目标全量解析",
            "em 扩展键缺失")

    # ---- V2-23：默认 Ask 时长 ----
    r.check("V2-23a/C-04",
            "askTimeMsDefault" in gh and "askTimeMsDefault" in mh and
            "askTimeMsDefault_ = 15000" in gh and "askTimeMsDefault_ = 15000" in mh and
            bool(re.search(r'fld_i64\([^,]+,\s*11\s*,', gc)) and
            bool(re.search(r'fld_i64\([^,]+,\s*8\s*,', gc)),
            "双端 askTimeMsDefault 缺省 15000，解析 field11/field8",
            "默认 Ask 时长属性或字段解析缺失")

    # ---- V2-24：AskStatePush 脱敏广播 ----
    enc_fields = set(int(x) for x in re.findall(
        r'\.add_(?:uint64|uint32|int64|int32|string)\s*\(\s*(\d+)\s*,', enc))
    private_words = ("option", "prompt", "card", "hero_candidates", "skill_id")
    r.check("V2-24a/脱敏白名单",
            enc_fields == set(range(1, 8)) and
            not any(w in enc for w in private_words),
            "encode_ask_state_push 仅写 field1..7，零私有字段",
            "字段号集合=%s 或含私有关键字" % sorted(enc_fields))

    dec_fields = set(int(x) for x in re.findall(
        r'fld_i64\s*\(\s*p\s*,\s*(\d+)\s*,', onstate))
    pm = re.search(r'message AskStatePush\s*\{(.*?)\}', t["proto_s"], re.S)
    proto_fields = set(int(x) for x in re.findall(r'=\s*(\d+)\s*;', pm.group(1))) if pm else set()
    const_ok = ("0x1114" in t["sess"] and "0x1114" in gc and
                "kMsgAskStatePush" in t["sess"] and "kMsgAskStatePush" in gc)
    r.check("V2-24b/双端字段一致",
            dec_fields == set(range(1, 8)) and
            proto_fields == set(range(1, 8)) and const_ok and
            all('"%s"' % k in onstate for k in ASK_STATE_KEYS),
            "0x1114 双端一致，proto / 编码 / 解码均 field1..7，7 键齐全",
            "解码=%s proto=%s 常量=%s" %
            (sorted(dec_fields), sorted(proto_fields), const_ok))

    r.check("V2-24c/广播落点",
            "deliver_to_seat" in ia and "deliver_public" in ia and
            "kMsgAskStatePush" in ia and "st.timeout_ms = a.timeout_ms" in ia,
            "issue_ask 保留私有单播 + 新增全体脱敏广播（同源 timeout_ms）",
            "AskStatePush 广播未落地或私有单播被改")

    # ---- V2-25：清条与 Mock 假推送 ----
    # ★清条时机除超时/应答事件/回合切换外，还必须覆盖离房复位、对局结束、
    #   应答成功、重连快照 4 处，否则他人倒计时条会残留（2.7 C-06 / V2-25）。
    clear_sites = all(
        "clearAskState()" in body(gc, pat) for pat in (
            r'void GameClient::onGameOverPush\(',
            r'void GameClient::resetRoomState\(',
            r'void GameClient::applySnapshot\(',
            r'void GameClient::onAnswerRsp\('))
    r.check("V2-25a/清条 + Mock 假推送",
            "clearAskState()" in gc and clear_sites and
            ("updateAskState(QVariantMap())" in mc or
             "askState_ = QVariantMap()" in mc) and
            "askStateReceived" in mh and "askStateReceived" in gh and
            all('"%s"' % k in mc for k in ASK_STATE_KEYS) and
            "code == 1 || code == 19" in gc,
            "超时/应答/回合切换/离房复位/对局结束/重连快照 6 处清条，Mock 同步 7 键假推送",
            "清条逻辑缺时机或 Mock 假 AskStatePush 缺失")

    # ---- V2-26：空 ask 广播不得被 AutoPlayDriver / ScriptDriver 应答 ----
    # ★4.5.5 红线 2：answerAsk() 应答后 emit askReceived(空 QVariant) 供 QML
    #   绑定刷新/浮层自动消失。消费者（AutoPlayDriver / ScriptDriver）必须
    #   跳过空 ask，否则发 AnswerReq 被服务端拒（10021 ask_type=-1）。
    apd = t.get("apd", "")
    hl = t["hlmain"]
    apd_onask = body(apd, r'void AutoPlayDriver::onAsk\(')
    hl_onask = body(hl, r'void onAsk\(const QVariant& ask\)')
    apd_filter = ("!ask.isValid()" in apd_onask or "ask.isNull()" in apd_onask or
                  "m.isEmpty()" in apd_onask or "atype < 0" in apd_onask)
    hl_filter = ("!ask.isValid()" in hl_onask or "ask.isNull()" in hl_onask or
                 "am.isEmpty()" in hl_onask or "toInt() < 0" in hl_onask)
    # 同时确认 GameClient::answerAsk 确实发空 ask 广播（契约源头）
    aa = body(gc, r'void GameClient::answerAsk\(')
    emits_empty = "emit askReceived(" in aa
    r.check("V2-26a/AutoPlayDriver 跳过空 ask",
            apd_filter,
            "AutoPlayDriver::onAsk 对空 ask（无效/空 map/type<0）直接 return",
            "AutoPlayDriver::onAsk 缺少空 ask 过滤")
    r.check("V2-26b/ScriptDriver 跳过空 ask",
            hl_filter,
            "ScriptDriver::onAsk 对空 ask（无效/空 map/type<0）直接 return",
            "ScriptDriver::onAsk 缺少空 ask 过滤")
    r.check("V2-26c/answerAsk 空 ask 广播契约",
            emits_empty,
            "GameClient::answerAsk 应答后 emit askReceived(空) 供 QML 刷新",
            "answerAsk 未发空 ask 广播（4.5.5 红线 2）")

    # ---- V2-15 / V2-18：文案差集（复用独立脚本） ----
    try:
        import check_i18n_keys
        i18n_ok, lines = check_i18n_keys.run(verbose=False)
        for ln in lines:
            if ln.startswith("[PASS]"):
                r.ok += 1
            elif ln.startswith("[FAIL]"):
                r.bad += 1
            print(ln)
    except Exception as exc:  # 不让导入失败吞掉其它结论
        r.bad += 1
        print("[FAIL] V2-15/V2-18 → check_i18n_keys 不可用: %s" % exc)

    print("=" * 66)
    print("第 2 章 L1 静态验收：%d 通过 / %d 失败" % (r.ok, r.bad))
    print("（V2-1 / V2-2 由 test_s9_all.py 承担；真机/界面项见验收文档人工章节）")
    return 0 if r.bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
