// qml/ask/ask_answer.js —— Ask 面板映射表 + 应答构造（方案书第 9 章唯一实现）
//
// ★为什么单独抽一个纯函数库：9.3「应答构造红线」7 条如果散落在 10 个面板里，
//   必然各写一套（下标 / 卡牌 / 目标 / 转化技 / 分组），静态判据也只能查字面量。
//   集中到本文件后：
//     · 面板只做「渲染 options + 把点击变成 sel 里的一次增删」，零规则、零应答构造；
//     · 应答 payload 只由 buildAnswer() 生成，红线 1–6 各有一条可断言的实现；
//     · L1 脚本直接扫本文件即可核对「下标语义仅四处」「转化技原样回传」「分组整组提交」。
// ★禁止在本文件做任何合法性判断（能不能出这张牌 / 这个目标是否合法）：
//   合法性唯一来源是服务端 options 与 gameClient.queryXxx()，本文件只做**数量**校验
//   （9.3 第 6 条：min/max 属展示约束，不是规则判断）。
.pragma library

// ---------------------------------------------------------------------------
// 9.2 AskType 数值（sgs_core/include/sgs/ask.h 权威值，QML 侧禁止另定义别名）
// ---------------------------------------------------------------------------
var T = {
    YES_NO: 0,
    CHOOSE_CARD: 1,
    CHOOSE_TARGET: 2,
    CHOOSE_CARD_AND_TARGET: 3,
    CHOOSE_OPTIONS: 4,
    DISCARD: 5,
    RESPOND_SHAN: 6,
    RESPOND_SHAN_DUAL: 7,
    RESPOND_SHA_FOR_DUEL: 8,
    RESPOND_TAO_SELF: 9,
    RESPOND_TAO_OTHER: 10,
    RESPOND_WUXIE: 11,
    RESPOND_GIVE: 12,
    USE_CARD: 13,
    USE_SKILL: 14,
    PLAY_CARD_PINDIAN: 15,
    JUDGE_REPLACE: 16,
    HERO_PICK: 17,
    TRUSTEE_CONFIRM: 18,
    MOUYI: 0x40,
    MISSION_CHOICE: 0x41
};

// ---------------------------------------------------------------------------
// 9.2 面板工厂映射（type → 面板组件 + 应答语义 + 是否在中央浮层渲染）
//   kind: "indices" 选项下标 | "cards" 选牌 | "targets" 选目标 | "both" 牌+目标
//   center: 是否需要在中央 Ask 浮层里画内容（选将走整页、纯手牌类走手牌区）
//   ★extra（S10 第 9 章审查补齐）：need 需要什么牌 / dual 需几张 / trustee 托管文案 /
//     idlePlay 出牌阶段空闲 / victim 需提示被救者 / hosted 由整页承载。
//     这些「类型 → 文案 / 语义」的映射**只允许**写在这里：QML 里一旦写
//     `askType === 6` 之类的分支，加一个类型就要改页面（9.2 实现约束 / 14.6 第 1 条）。
// ---------------------------------------------------------------------------
function P(id, name, file, kind, center, extra) {
    var p = { id: id, name: name, file: file, kind: kind, center: center,
              need: "", dual: 1, trustee: false, idlePlay: false,
              victim: false, hosted: false };
    if (extra) {
        for (var k in extra) {
            if (extra.hasOwnProperty(k)) p[k] = extra[k];
        }
    }
    return p;
}

var PANELS = {
    0:  P("yesNo",         "YesNoPanel",         "YesNoPanel.qml",         "indices", true),
    1:  P("askCard",       "AskCardPanel",       "AskCardPanel.qml",       "cards",   true),
    2:  P("askTarget",     "AskTargetPanel",     "AskTargetPanel.qml",     "targets", true),
    3:  P("askCardTarget", "AskCardTargetPanel", "AskCardTargetPanel.qml", "both",    true),
    4:  P("askOptions",    "AskOptionsPanel",    "AskOptionsPanel.qml",    "indices", true),
    5:  P("discard",       "DiscardPanel",       "DiscardPanel.qml",       "cards",   true),
    6:  P("respondShan",   "RespondPanel",       "RespondPanel.qml",       "cards",   true,
           { need: "需要【闪】" }),
    7:  P("respondShan2",  "RespondPanel",       "RespondPanel.qml",       "cards",   true,
           { need: "需要【闪】", dual: 2 }),
    8:  P("respondSha",    "RespondPanel",       "RespondPanel.qml",       "cards",   true,
           { need: "需要【杀】" }),
    9:  P("respondTao",    "RespondPanel",       "RespondPanel.qml",       "cards",   true,
           { need: "需要【桃】或【酒】" }),
    10: P("respondTaoOther", "RespondPanel",     "RespondPanel.qml",       "cards",   true,
           { need: "需要【桃】救助队友", victim: true }),
    11: P("respondWuxie",  "RespondPanel",       "RespondPanel.qml",       "cards",   true,
           { need: "需要【无懈可击】" }),
    12: P("respondGive",   "AskCardTargetPanel", "AskCardTargetPanel.qml", "both",    true),
    13: P("mainPlay",      "MainPlayPanel",      "MainPlayPanel.qml",      "both",    true,
           { idlePlay: true }),
    14: P("skill",         "SkillPanel",         "SkillPanel.qml",         "indices", true),
    15: P("pindian",       "AskCardPanel",       "AskCardPanel.qml",       "cards",   true),
    16: P("judgeReplace",  "AskCardPanel",       "AskCardPanel.qml",       "cards",   true),
    17: P("heroPick",      "HeroPickPanel",      "HeroPickPanel.qml",      "indices", false,
           { hosted: true }),
    18: P("trustee",       "YesNoPanel",         "YesNoPanel.qml",         "indices", true,
           { trustee: true }),
    0x40: P("mouyi",       "GenericAskPanel",    "GenericAskPanel.qml",    "indices", true),
    0x41: P("mission",     "GenericAskPanel",    "GenericAskPanel.qml",    "indices", true)
};

// F-39：未登记类型一律落 GenericAskPanel（未知 type 不得白屏、不得崩溃）
var GENERIC = P("generic", "GenericAskPanel", "GenericAskPanel.qml", "indices", true);

// 9.2 表里 type=17 的宿主是整页 HeroPickPage，对局页浮层不得重复弹出
//   ★映射来源改为 PANELS[type].hosted —— 页面侧只调本函数，不再写 `ask.type !== 17`。
function pageHosted(type) {
    return !!panelFor(Number(type)).hosted;
}

// 9.2 type=13 出牌阶段空闲 Ask（决定 PromptStrip 是否创建「结束出牌」）
function isIdlePlay(ask) {
    if (!ask || !panelFor(typeOf(ask)).idlePlay) return false;
    return String(ask.prompt) === "play_phase";
}

// 响应类表头文案（需要什么牌 / 需几张 / 被救者座位）——面板不再写 switch(type)
function respondHeadline(ask) {
    var p = panelFor(typeOf(ask));
    var s = p.need.length > 0 ? p.need : "需要响应牌";
    if (p.dual > 1) s += "，需要 " + p.dual + " 张";
    // ★D9-14：座位号在标题与副行**各出现一次**是故意的 —— 浮层标题行与计数徽标挤在
    //   一行，长句必然被 elide 掉尾部（实测「救助队友（2 ·…」把座位号吃掉），
    //   而 9.2 第 10 行要求「提示被救者座位」，故副行必须独立带座位号。
    if (p.victim && ask && ask.actor !== undefined && Number(ask.actor) >= 0)
        s += "（" + (Number(ask.actor) + 1) + " 号位）";
    return s;
}

// ★D9-14（真机取证）：服务端对 9（自救）与 10（救他人）下发的是**同一个 prompt key**
//   `dying_peach`（sgs_core/src/engine.cpp:978），i18n 只有一条文案
//   「濒死求桃：是否使用【桃】救回自己？」→ 救队友时标题与语义相反。
//   救他人时改用本函数给出的整句覆盖标题（AskPanelBase.captionOverride）；
//   自救仍走 i18n（那条文案本来就是对自救说的）。座位号取 ask.actor（濒死者座位）。
function respondCaption(ask) {
    var p = panelFor(typeOf(ask));
    if (!p.victim) return "";
    var who = (ask && ask.actor !== undefined && Number(ask.actor) >= 0)
              ? ("（" + (Number(ask.actor) + 1) + " 号位）") : "";
    return "濒死求桃：是否使用【" + p.need.replace(/^需要【|】.*$/g, "") + "】救助队友" + who + "？";
}

function needLabel(type) { return panelFor(Number(type)).need; }function dualCount(type) { return panelFor(Number(type)).dual; }
function isTrustee(type) { return !!panelFor(Number(type)).trustee; }

// 9.3 第 1 条：合法目标集合 = 服务端 options[].target_seat；无 options 时用
//   C++ queryLegalTargets() 的结果（同样来自服务端快照，不是 QML 自算）。
//   座位环点击由 GamePage 用本函数判定「点到的是不是合法目标」。
function targetSeats(ask, legalFallback) {
    var out = [];
    var opts = (ask && ask.options) ? ask.options : [];
    for (var i = 0; i < opts.length; ++i) {
        var o = opts[i];
        if (!o || o.target_seat === undefined) continue;
        var s = Number(o.target_seat);
        if (out.indexOf(s) < 0) out.push(s);
    }
    if (out.length === 0 && legalFallback) {
        for (var j = 0; j < legalFallback.length; ++j) out.push(Number(legalFallback[j]));
    }
    return out;
}

// 花色上屏文案：sgs::to_string(Suit) 给的是 SPADE/HEART/CLUB/DIAMOND（内部枚举名），
//   **不得直接上屏**（中文界面出现英文枚举名）。数值优先，英文名只作旧数据兜底。
function suitCn(suit) {
    var n = Number(suit);
    if (n === 0) return "黑桃";
    if (n === 1) return "红桃";
    if (n === 2) return "梅花";
    if (n === 3) return "方块";
    var s = (suit === undefined || suit === null) ? "" : String(suit).toUpperCase();
    if (s === "SPADE") return "黑桃";
    if (s === "HEART") return "红桃";
    if (s === "CLUB") return "梅花";
    if (s === "DIAMOND") return "方块";
    return "";
}

function typeOf(ask) {
    if (!ask || ask.type === undefined) return -1;
    return Number(ask.type);
}

function panelFor(type) {
    var t = Number(type);
    var p = PANELS[t];
    return p ? p : GENERIC;
}

// 9.3 第 2 条：下标语义**仅**四处：YES_NO / CHOOSE_OPTIONS / HERO_PICK / TRUSTEE_CONFIRM
function isIndexSemantics(type) {
    var t = Number(type);
    return t === T.YES_NO || t === T.CHOOSE_OPTIONS || t === T.HERO_PICK
        || t === T.TRUSTEE_CONFIRM;
}

// 单击即应答（无「确定」二次确认）：是/否 与 多选项 —— 9.2 交互要点原话
function isImmediate(type) {
    var t = Number(type);
    return t === T.YES_NO || t === T.CHOOSE_OPTIONS || t === T.TRUSTEE_CONFIRM;
}

// 手牌类 Ask：牌从 HandArea 选（不在 options 里），应答走 chosen_cards
function isHandChoice(type) {
    var t = Number(type);
    return t === T.DISCARD || t === T.USE_CARD
        || t === T.RESPOND_SHAN || t === T.RESPOND_SHAN_DUAL
        || t === T.RESPOND_SHA_FOR_DUEL || t === T.RESPOND_TAO_SELF
        || t === T.RESPOND_TAO_OTHER || t === T.RESPOND_WUXIE;
}

// ---------------------------------------------------------------------------
// 数量约束（9.3 第 6 条：只做数量校验，不做规则判断）
// ---------------------------------------------------------------------------
function minChoose(ask) {
    if (!ask || ask.min_choose === undefined) return 0;
    return Math.max(0, Number(ask.min_choose));
}

function maxChoose(ask) {
    if (!ask || ask.max_choose === undefined) return 0;
    return Math.max(0, Number(ask.max_choose));
}

function minTarget(ask) {
    if (!ask || ask.target_min === undefined) return 0;
    return Math.max(0, Number(ask.target_min));
}

function maxTarget(ask) {
    if (!ask || ask.target_max === undefined) return 0;
    return Math.max(0, Number(ask.target_max));
}

function depth(ask) {
    if (!ask || ask.depth === undefined) return 0;
    return Math.max(0, Number(ask.depth));
}

// 空 sel 的唯一构造入口（面板与宿主共用，避免各写一套键名）
function emptySelection() {
    return { indices: [], cards: [], targets: [], skill: "" };
}

// 选中数量（用于「已选 k/M」文案与确定按钮启用）
//   ★kind="both" 的主维度是**牌**：目标数单独走 target_min/max，绝不与牌数相加
//     （相加会让「1 张杀 + 1 个目标」= 2 > max_choose=1 → 确定按钮被永久禁用）。
function countOf(ask, sel, handSel, handModel) {
    var p = panelFor(typeOf(ask));
    if (p.kind === "indices") return sel && sel.indices ? sel.indices.length : 0;
    if (p.kind === "targets") return sel && sel.targets ? sel.targets.length : 0;
    return usedCardCount(ask, effectiveCards(ask, sel, handSel, handModel));
}

// 9.3 第 4 条的数量口径：group_id ≥ 1 的多张牌是**一次**使用（丈八蛇矛两张当杀），
//   故「已选张数」按 1 计；其余按实体张数。
function usedCardCount(ask, cards) {
    if (!cards || cards.length === 0) return 0;
    var opts = (ask && ask.options) ? ask.options : [];
    var gid = -1;
    for (var i = 0; i < cards.length; ++i) {
        var raw = cards[i] && cards[i].id !== undefined ? Number(cards[i].id) : -1;
        var g = 0;
        for (var k = 0; k < opts.length; ++k) {
            var o = opts[k];
            if (!o || !o.card || o.card.id === undefined) continue;
            if (Number(o.card.id) === raw) { g = Number(o.group_id ? o.group_id : 0); break; }
        }
        if (g < 1) return cards.length;          // 有任一张不在多牌组里 → 按实体张数
        if (gid < 0) gid = g;
        else if (gid !== g) return cards.length; // 跨组 → 按实体张数
    }
    return gid >= 1 ? 1 : cards.length;
}

function canConfirm(ask, sel, handSel, handModel) {
    var t = typeOf(ask);
    if (t < 0) return false;
    // 是/否 与多选项是单击即应答，不经过「确定」按钮
    if (isImmediate(t)) return true;
    if (!sel) sel = emptySelection();
    var p = panelFor(t);
    // ★第 13 章 EXP-05：下标语义类（含 0x40/0x41 与未登记类型的通用面板）此前落到
    //   「牌数」分支 → 恒 n=0 → 确定按钮永远禁用，选项点了也提交不出去。
    //   该维度只校验 sel.indices 数量（仍属 9.3 第 6 条的数量校验，不做规则判断）。
    if (p.kind === "indices") {
        var picked = (sel.indices && sel.indices.length) ? sel.indices.length : 0;
        var need0 = minChoose(ask), max0 = maxChoose(ask);
        if (need0 > 0 && picked < need0) return false;
        if (max0 > 0 && picked > max0) return false;
        return picked > 0 || need0 === 0;
    }
    var cards = effectiveCards(ask, sel, handSel, handModel);
    var n = usedCardCount(ask, cards);
    var targets = (sel.targets && sel.targets.length) ? sel.targets.length : 0;
    // 选目标类：牌数量与目标数量分开校验
    if (p.kind === "targets") {
        var tmin = minTarget(ask), tmax = maxTarget(ask);
        if (tmin > 0 && targets < tmin) return false;
        if (tmax > 0 && targets > tmax) return false;
        return targets > 0 || tmin === 0;
    }
    // 9.3 第 6 条：牌数量只按**牌**校验（min/max_choose 是牌数，不是牌+目标数）
    var need = minChoose(ask);
    var max = maxChoose(ask);
    if (need > 0 && n < need) return false;
    if (max > 0 && n > max) return false;
    // 牌+目标：目标数量同样受 target_min / target_max 约束
    if (p.kind === "both") {
        var tneed = minTarget(ask), tx = maxTarget(ask);
        if (tneed > 0 && targets < tneed) return false;
        if (tx > 0 && targets > tx) return false;
    }
    return n > 0;
}

// ---------------------------------------------------------------------------
// 选牌归一：手牌类走 HandArea 的选中下标 → cardAt 取牌；选项类直接用 option.card
//   ★cardAt 返回的 map 含 id/suit/rank/type/name，与 AnswerReq.chosen_cards 的
//     编解码键完全一致（put_card_info / decode_card_info 同源），可原样回传。
// ---------------------------------------------------------------------------
function effectiveCards(ask, sel, handSel, handModel) {
    var out = [];
    if (!sel) return out;
    if (isHandChoice(typeOf(ask))) {
        var idx = handSel ? handSel : [];
        if (handModel && handModel.cardAt) {
            for (var i = 0; i < idx.length; ++i) {
                var c = handModel.cardAt(Number(idx[i]));
                if (c && c.id !== undefined) out.push(c);
            }
        }
        // 手牌区还没选（或 Mock 无模型）时，回落到 options[].card（暗牌/明牌列表）
        if (out.length === 0 && sel.cards) return sel.cards.slice(0);
        return out;
    }
    return sel.cards ? sel.cards.slice(0) : out;
}

// 9.3 第 4 条：group_id ≥ 1 的选项必须整组一起提交（【丈八蛇矛】两张当杀）
function expandGroups(ask, indices) {
    var src = indices ? indices.slice(0) : [];
    var opts = (ask && ask.options) ? ask.options : [];
    var need = {};
    for (var i = 0; i < src.length; ++i) {
        var o = opts[Number(src[i])];
        if (!o || o.group_id === undefined) continue;
        var g = Number(o.group_id);
        if (g >= 1) need[g] = true;
    }
    var out = src.slice(0);
    for (var k = 0; k < opts.length; ++k) {
        var op = opts[k];
        if (!op || op.group_id === undefined) continue;
        var gid = Number(op.group_id);
        if (gid < 1 || !need[gid]) continue;
        if (out.indexOf(k) < 0) out.push(k);
    }
    out.sort(function (a, b) { return a - b; });
    return out;
}

// 9.3 第 3 条：转化技必须原样回传（【武圣】【龙胆】【倾国】/【丈八蛇矛】）
//   优先级：面板显式指定 > 选中选项自带的 viewas_skill > 选中手牌命中的转化选项
function chosenViewasSkill(ask, sel, handSel, handModel) {
    if (sel && sel.skill !== undefined && String(sel.skill).length > 0)
        return String(sel.skill);
    var opts = (ask && ask.options) ? ask.options : [];
    var idx = (sel && sel.indices) ? sel.indices : [];
    for (var i = 0; i < idx.length; ++i) {
        var o = opts[Number(idx[i])];
        if (o && o.viewas_skill !== undefined && String(o.viewas_skill).length > 0)
            return String(o.viewas_skill);
    }
    var raws = [];
    var cards = effectiveCards(ask, sel, handSel, handModel);
    for (var c = 0; c < cards.length; ++c) {
        if (cards[c] && cards[c].id !== undefined) raws.push(Number(cards[c].id));
    }
    for (var k = 0; k < opts.length; ++k) {
        var op = opts[k];
        if (!op || !op.card || op.card.id === undefined) continue;
        if (op.viewas_skill === undefined || String(op.viewas_skill).length === 0) continue;
        if (raws.indexOf(Number(op.card.id)) >= 0) return String(op.viewas_skill);
    }
    return "";
}

// ---------------------------------------------------------------------------
// 9.3 应答 payload 唯一构造入口（红线 1 / 2 / 3 / 4 全在这里）
//   不写 ask_seq：seq 由 C++ answerAsk() 从 currentAsk.seq 原样带上（红线 5）
// ---------------------------------------------------------------------------
function buildAnswer(ask, sel, handSel, handModel) {
    var t = typeOf(ask);
    var out = {};
    if (t < 0) return out;
    if (!sel) sel = emptySelection();
    if (isIndexSemantics(t)) {
        // 红线 2：只有这四处用下标；选将只取一个候选下标
        var idx = sel.indices ? sel.indices.slice(0) : [];
        if (t === T.HERO_PICK) idx = idx.slice(0, 1);
        else idx = expandGroups(ask, idx);
        out.indices = idx;
        return out;
    }
    // F-39 兜底：未登记类型（GenericAskPanel）没有可指名的业务语义——其 options 可能
    //   既没有 card 也没有 target_seat，只能把下标原样透传；这是「下标语义三处白名单」
    //   之外唯一的退化通道，且仅对 panelFor(t).id === "generic" 生效。
    if (panelFor(t).id === "generic") {
        out.indices = expandGroups(ask, sel.indices ? sel.indices.slice(0) : []);
        return out;
    }
    var cards = effectiveCards(ask, sel, handSel, handModel);
    if (cards.length > 0) out.cards = cards;       // 红线 1：chosen_cards（内含 CardId.raw）
    if (sel.targets && sel.targets.length > 0) out.targets = sel.targets.slice(0);
    // 红线 3：转化技原样回传
    var sk = chosenViewasSkill(ask, sel, handSel, handModel);
    if (sk.length > 0) out.skill = sk;
    return out;
}

// 是/否：YES_NO 的 [0]=是、[]=否（9.3 第 2 条），托管确认同口径
function yesNoAnswer(yes) {
    return { indices: yes ? [0] : [] };
}

// 多选项：回传 option_id（不是数组下标，服务端 option_id 可能不连续）
function optionAnswer(ask, index) {
    var opts = (ask && ask.options) ? ask.options : [];
    var o = opts[Number(index)];
    var id = (o && o.option_id !== undefined) ? Number(o.option_id) : Number(index);
    return { indices: [id] };
}

function heroAnswer(index) {
    return { indices: [Number(index)] };
}

// 面板摘要行文案的数据部分（纯数量，不含业务判断）
function progressText(ask, sel, handSel, handModel) {
    var cnt = countOf(ask, sel, handSel, handModel);
    var p = panelFor(typeOf(ask));
    // 选目标类：上限只认 target_max（max_choose 对它无意义）
    if (p.kind === "targets") {
        var tx = maxTarget(ask);
        return tx > 0 ? ("已选 " + cnt + " / " + tx) : ("已选 " + cnt);
    }
    // 牌+目标：两个维度都必须显示（只报牌数会让玩家以为目标没选上）
    if (p.kind === "both") {
        var tg = (sel && sel.targets) ? sel.targets.length : 0;
        return "已选 " + cnt + " 张 · " + tg + " 目标";
    }
    var need = minChoose(ask);
    var max = maxChoose(ask);
    if (max > 0) return "已选 " + cnt + " / " + max;
    if (need > 0) return "已选 " + cnt + " / " + need;
    return "已选 " + cnt;
}
