#!/usr/bin/env python3
# tests/check_i18n_keys.py —— 第 2 章 V2-15 / V2-18：文案键差集静态检查
#
# 方案书 2.5 第 5 条 / 2.6 验收表：
#   枚举服务端源码中的全部 prompt / option_label / msg_id / reason 字面量，
#   与 apps/sgs_qt/qml/js/i18n.js 的四张表求差集，**差集非空即 FAIL**。
#   msg_id 单独对 msgIdMap 求差集，不得拿 reasonMap 混表假通过。
#
# 用法（可在仓库任意 CWD 下执行）：
#   python examples/sanguosha_client/tests/check_i18n_keys.py
#
# ★本脚本只做纯文本静态检查，不链接任何 C++ 代码（禁止白盒测试，方案书 1.5 第 5 条）。
import os
import re
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(ROOT)
PLUGIN = os.path.join(os.path.dirname(CLIENT), "sanguosha_cpp_plugin")
I18N = os.path.join(CLIENT, "apps", "sgs_qt", "qml", "js", "i18n.js")

# 服务端四类字面量的实际形态（实测 sgs_core/src/** 与 src/**）：
#   prompt        : ac.prompt = "ganglie" / ctx.prompt = "play_phase" / prompt = "pick_hero"
#   option_labels : ac.option_labels = {"spade", "heart", ...}（初始化列表，占多数）
#                   labels.push_back("discard2")（【刚烈】用局部变量后整体赋值）
#   reason        : e.reason = "draw" / ev.reason = "punish"（同时充当 EVT_MESSAGE 的 msg_id）
#   msg_id        : 变量名字面量 + session.cpp 的空 reason 兜底 "evt"
PROMPT_RE = re.compile(r'\b\w*prompt\w*\s*=\s*"([a-z_0-9]+)"')
LABEL_BLOCK_RE = re.compile(r'\boption_labels\s*=\s*\{([^}]*)\}', re.S)
LABEL_PUSH_RE = re.compile(
    r'\b\w*labels?\w*\s*\.\s*(?:push_back|emplace_back)\s*\(\s*"([^"]+)"\s*\)')
STR_RE = re.compile(r'"([a-z_0-9]+)"')
REASON_RE = re.compile(r'\b\w*reason\w*\s*=\s*"([a-z_0-9]+)"')
MSGID_RE = re.compile(r'\b\w*msg_id\w*\s*=\s*"([a-z_0-9]+)"')

# 四张表：promptMap / optionLabelMap / reasonMap / msgIdMap（★msgIdMap 独立分表）
BLOCK_RE = re.compile(
    r'var\s+(promptMap|optionLabelMap|reasonMap|msgIdMap)\s*=\s*\{(.*?)\n\};', re.S)
KEY_RE = re.compile(r'"([a-z_0-9]+)"\s*:')

# 方案书 2.5 表实测的 EVT_MESSAGE msg_id 全集（18 个，含兜底键 evt）。
# ★"evt" 是 session.cpp::encode_event_payload 中 e.reason 为空时的兜底 msg_id，
#   也必须在 msgIdMap 登记，否则界面会出现英文裸串（方案书 2.5 表原漏列，已同步补入）。
MSG_ID_BASELINE = {
    "round_start", "turn_start", "turn_before", "turn_after", "turn_end",
    "game_start", "skip_phase", "draw", "reshuffle", "judge_replace",
    "delayed_enter", "delayed_flow", "equip_replace", "gain", "steal",
    "wugu", "liuli", "evt",
}

# 方案书 2.5 表「源码枚举」的权威全集。静态正则不可能穷举服务端所有赋值形态
#   （例如 reason 由函数参数传入），因此差集口径 = 方案书基线 ∪ 实际扫到的字面量，
#   两者都必须在 i18n.js 登记 —— 避免「扫不到 = 差集为空」的假通过。
PROMPT_BASELINE = {
    "play_phase", "discard_phase", "dying_peach", "pick_hero", "respond",
    "card_second", "duel", "wuxie", "wugu",
    "guohe", "shunshou", "jiedao", "zhiheng", "rende", "lijian", "guicai",
    "guanxing", "ganglie", "yaowu", "fankui", "tuxi", "jieyin", "qingnang",
    "liuli", "cixiong", "qinglong", "yiji", "fanjian", "fanjian_target",
}
LABEL_BASELINE = {
    "recover", "draw", "spade", "heart", "club", "diamond",
    "to_top", "to_bottom", "discard_one", "source_draw_one",
    # 【刚烈】xiahoudun.cpp 用局部 labels 向量组装，方案书 2.5 表原漏列
    "discard2", "damage1",
}
REASON_BASELINE = {
    "draw", "discard", "steal", "gain", "give", "equip_replace", "reshuffle",
    "draw_empty", "judge_replace", "delayed_enter", "delayed_flow",
    "delayed_resolved", "skip_phase", "reorder_top", "reorder_bottom",
    "turn_start", "turn_end", "round_start", "damage", "punish", "death",
    "game_start", "after_heroes", "before_deal", "extra_sha", "biyue",
    "sha", "juedou", "nanman", "wanjian", "shandian", "fanjian", "ganglie",
    "bagua", "cixiong", "guanshi", "hanbing", "qinglong", "zhugelian",
    "liuli", "rende", "tuxi", "wuxie", "wugu", "taoyuan",
    "evt",   # session.cpp 空 reason 兜底（方案书 2.5 表的第 46 个）
}


def server_sources():
    """遍历插件侧 src/ 与 sgs_core/src/ 的 C++ 文本，返回拼接后的源码。"""
    chunks = []
    for base in ("src", os.path.join("sgs_core", "src")):
        d = os.path.join(PLUGIN, base)
        if not os.path.isdir(d):
            continue
        for dirpath, _dirs, files in os.walk(d):
            for fn in files:
                if fn.endswith((".cpp", ".h", ".hpp")):
                    with open(os.path.join(dirpath, fn), encoding="utf-8",
                              errors="ignore") as f:
                        chunks.append(f.read())
    return "\n".join(chunks)


def parse_i18n():
    with open(I18N, encoding="utf-8") as f:
        text = f.read()
    tables = {}
    for name, body in BLOCK_RE.findall(text):
        tables[name] = set(KEY_RE.findall(body))
    return tables


def run(verbose=True):
    """返回 (ok, lines)。被 check_s10_ch2.py 复用，也可独立执行。"""
    lines = []
    if not os.path.isfile(I18N):
        return False, ["FAIL: i18n.js not found: %s" % I18N]
    src = server_sources()
    if not src:
        return False, ["FAIL: 未找到插件侧服务端源码（%s）" % PLUGIN]
    tables = parse_i18n()

    prompts = tables.get("promptMap", set())
    labels = tables.get("optionLabelMap", set())
    reasons = tables.get("reasonMap", set())
    msgids = tables.get("msgIdMap", set())

    srv_prompts = set(PROMPT_RE.findall(src))
    srv_labels = set(LABEL_PUSH_RE.findall(src))
    for block in LABEL_BLOCK_RE.findall(src):
        srv_labels.update(STR_RE.findall(block))
    srv_reasons = set(REASON_RE.findall(src))
    srv_msgid = set(MSGID_RE.findall(src))
    # MessageEvt 的 msg_id 由 e.reason 充当；空的兜底为 "evt"
    if 'e.reason.empty() ? "evt"' in src:
        srv_msgid.add("evt")

    # V2-15：prompt / option_label / reason 三类差集（方案书基线 ∪ 源码字面量）
    miss_prompt = sorted((PROMPT_BASELINE | srv_prompts) - prompts)
    miss_label = sorted((LABEL_BASELINE | srv_labels) - labels)
    miss_reason = sorted((REASON_BASELINE | srv_reasons) - (reasons | msgids))
    # V2-18：msg_id 单独对 msgIdMap 求差集（**不拿 reasonMap 混表**）
    miss_msgid = sorted((MSG_ID_BASELINE | srv_msgid) - msgids)
    missing_tables = [t for t in ("promptMap", "optionLabelMap", "reasonMap", "msgIdMap")
                      if t not in tables]

    checks = [
        ("V2-15/prompt 差集", miss_prompt,
         "%d 个 prompt（基线∪源码）全部登记" % len(PROMPT_BASELINE | srv_prompts)),
        ("V2-15/option_label 差集", miss_label,
         "%d 个 option_label（基线∪源码）全部登记" % len(LABEL_BASELINE | srv_labels)),
        ("V2-15/reason 差集", miss_reason,
         "%d 个 reason（基线∪源码）全部登记（reasonMap|msgIdMap）"
         % len(REASON_BASELINE | srv_reasons)),
        ("V2-18/msg_id 差集", miss_msgid,
         "%d 个 msg_id 全部登记进独立 msgIdMap" % len(MSG_ID_BASELINE | srv_msgid)),
        ("V2-18/四表齐备", missing_tables,
         "promptMap / optionLabelMap / reasonMap / msgIdMap 均存在"),
    ]
    ok = True
    for name, miss, good in checks:
        if miss:
            ok = False
            lines.append("[FAIL] %s → 未登记 %d 个: %s"
                         % (name, len(miss), ", ".join(miss)))
        else:
            lines.append("[PASS] %s → %s" % (name, good))

    lines.append("i18n 表键数: prompt=%d label=%d reason=%d msgId=%d | "
                 "服务端字面量: prompt=%d label=%d reason=%d msgId=%d"
                 % (len(prompts), len(labels), len(reasons), len(msgids),
                    len(srv_prompts), len(srv_labels), len(srv_reasons),
                    len(MSG_ID_BASELINE | srv_msgid)))
    if verbose:
        for ln in lines:
            print(ln)
    return ok, lines


def main():
    ok, _ = run()
    print("PASS: 第 2 章文案差集为空" if ok else "FAIL: 第 2 章文案差集非空，验收不通过")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
