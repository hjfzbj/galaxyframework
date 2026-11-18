// apps/sgs_qt/qml/js/i18n.js —— 文案映射表（方案书 2.5）
//
// ★为什么必须有：服务端下发的 prompt / option_label / reason **是英文内部 key**
//   （如出牌阶段的 `play_phase`）。若直接把 currentAsk.prompt 绑到 Text.text，
//   玩家会看到一串英文。
// ★本文件是**纯数据表**，不含任何规则判断（不违反"QML 内不写规则"红线）。
// ★同步纪律：服务端每新增一个 prompt / option_label / reason，本表必须同 PR
//   登记；第 14 章静态检查会枚举服务端源码字面量与本表键集合求差集，非空即 FAIL。
.pragma library

// ---- 表 1：AskPush.prompt（英文 key → 中文）----
// 取值枚举自服务端源码：engine.cpp 与 sgs_core/src/heroes/standard/*.cpp
// ★8.6.1：prompt 未登记时的中文兜底（禁止把英文裸 key 打到界面）
var FALLBACK_PROMPT = "请按操作提示";
var promptMap = {
    // 阶段/通用
    "play_phase": "出牌阶段：请选择要使用的牌（或点击跳过）",
    "discard_phase": "弃牌阶段：需弃置 {n} 张牌",
    "dying_peach": "濒死求桃：是否使用【桃】救回自己？",
    "pick_hero": "请选择你的武将",
    "respond": "是否响应？",
    "card_second": "请再选择一张牌",
    "duel": "【决斗】：是否打出一张【杀】？",
    "wuxie": "【无懈可击】：是否使用？",
    "wugu": "【五谷丰登】：请选择一张牌",
    // 锦囊
    "guohe": "【过河拆桥】：请选择要弃置的牌",
    "shunshou": "【顺手牵羊】：请选择要获得的牌",
    "jiedao": "【借刀杀人】：请选择要攻击的目标",
    // 武将技能
    "zhiheng": "【制衡】：请选择要弃置的牌",
    "rende": "【仁德】：请选择要交给其他角色的牌",
    "lijian": "【离间】：请选择一名男性角色",
    "guicai": "【鬼才】：请选择一张牌改判",
    "guanxing": "【观星】：请排列牌堆顶的牌",
    "ganglie": "【刚烈】：请选择一项",
    "yaowu": "【耀武】：请选择一项",
    "fankui": "【反馈】：请选择要获得的牌",
    "tuxi": "【突袭】：请选择要获得其牌的目标",
    "jieyin": "【结姻】：请选择要交给对方的牌",
    "qingnang": "【青囊】：请选择要治疗的目标",
    "liuli": "【流离】：请选择要弃置的牌与目标",
    "yiji": "【遗计】：请选择要获得的牌",
    "fanjian": "【反间】：请选择一名目标",
    "fanjian_target": "【反间】：请猜测一个花色",
    // 装备
    "cixiong": "【雌雄双股剑】：请选择",
    "qinglong": "【青龙偃月刀】：是否继续打出【杀】？",
    // 主公技（G-19：模板化文案，{actor} 由 currentAsk.actor 拼出主公座位号）
    // ★8.11.7 语序：官方是「X 号位（主公）」，不是「主公（X 号位）」
    "jijiang": "是否响应 {actor} 号位（主公）的【激将】，代为使用一张【杀】？",
    "hujia": "是否响应 {actor} 号位（主公）的【护驾】，代为使用一张【闪】？"
};

// ---- 表 2：AskOption.option_label（英文 key → 中文）----
// 取值枚举自服务端源码：huaxiong / xiahoudun / zhouyu / zhugeliang / weapon
var optionLabelMap = {
    "recover": "回复 1 点体力",
    "draw": "摸一张牌",
    "spade": "黑桃",
    "heart": "红桃",
    "club": "梅花",
    "diamond": "方片",
    "to_top": "放到牌堆顶",
    "to_bottom": "放到牌堆底",
    "discard_one": "弃置一张牌",
    "source_draw_one": "令来源摸一张牌",
    // 【刚烈】用局部变量 labels 组装 option_labels（xiahoudun.cpp），易被
    //   「初始化列表」型扫描漏掉，故在此显式登记，保证 V2-15 差集为空。
    "discard2": "弃置两张牌",
    "damage1": "受到 1 点伤害"
};

// ---- 表 3：事件 reason（英文 key → 中文）----
var reasonMap = {
    // 牌移动类
    "draw": "摸牌", "discard": "弃牌", "steal": "被获得", "gain": "获得",
    "give": "给出", "equip_replace": "替换装备", "reshuffle": "洗牌",
    "draw_empty": "牌堆已空", "judge_replace": "改判",
    "delayed_enter": "延时锦囊进入判定区", "delayed_flow": "延时锦囊传递",
    "delayed_resolved": "延时锦囊结算", "skip_phase": "跳过阶段",
    "reorder_top": "观星置顶", "reorder_bottom": "观星置底",
    // 流程类
    "turn_start": "回合开始", "turn_end": "回合结束", "round_start": "新一轮开始",
    "game_start": "游戏开始", "after_heroes": "选将完成", "before_deal": "发牌前",
    "extra_sha": "额外出【杀】", "biyue": "闭月",
    // 伤害/结算类
    "damage": "受到伤害", "punish": "弃置所有牌（惩罚）", "death": "阵亡",
    // 伤害来源
    "sha": "杀", "juedou": "决斗", "nanman": "南蛮入侵", "wanjian": "万箭齐发",
    "shandian": "闪电", "fanjian": "反间", "ganglie": "刚烈",
    // 技能/装备
    "bagua": "八卦阵", "cixiong": "雌雄双股剑", "guanshi": "贯石斧",
    "hanbing": "寒冰剑", "qinglong": "青龙偃月刀", "zhugelian": "诸葛连弩",
    "liuli": "流离", "rende": "仁德", "tuxi": "突袭", "wuxie": "无懈可击",
    "wugu": "五谷丰登", "taoyuan": "桃园结义"
};

// ---- 表 4：EVT_MESSAGE(20) 的 msg_id（英文 key → 中文）----
// ★方案书 2.5 第 5 条：msg_id 单独一张表，不与 reasonMap 混表
//   （同名 key 语义不同：round_start 是系统播报，reason 是牌移动原因）。
//   取值枚举自服务端源码实测全集 18 个（engine.cpp / session.cpp），
//   含 session.cpp::encode_event_payload 在 e.reason 为空时的兜底 msg_id=evt。
//   ★round_start 的轮次值走 evt.value，不取本表文案（V2-18）。
var msgIdMap = {
    "round_start": "新一轮开始",
    "turn_start": "回合开始",
    "turn_before": "回合即将开始",
    "turn_after": "回合结束后",
    "turn_end": "回合结束",
    "game_start": "对局开始",
    "skip_phase": "跳过阶段",
    "draw": "摸牌",
    "reshuffle": "牌堆洗牌",
    "judge_replace": "改判",
    "delayed_enter": "延时锦囊进入判定区",
    "delayed_flow": "延时锦囊传递",
    "equip_replace": "替换装备",
    "gain": "获得牌",
    "steal": "获得他人的牌",
    "wugu": "五谷丰登",
    "liuli": "流离",
    // session.cpp::encode_event_payload 在 e.reason 为空时下发的兜底 msg_id，
    //   会真实到达界面，必须登记，禁止显示 "evt" 英文裸串（V2-18）。
    "evt": "系统消息"
};

// ---- 统一入口（QML 任何位置禁止直接绑 currentAsk.prompt）----

// 变量替换：支持 {seat} / {card} / {actor} / {n} 等占位
function _fill(tpl, vars) {
    if (!vars) return tpl;
    for (var k in vars) {
        tpl = tpl.split("{" + k + "}").join(String(vars[k]));
    }
    return tpl;
}

// 查 prompt 表；未登记时**回显服务端原文**（便于排查），禁止返回空串
function text(key, vars) {
    if (!key) return "";
    var t = promptMap[key];
    if (t === undefined) t = reasonMap[key];
    if (t === undefined) return String(key);      // 降级：显示原文
    return _fill(t, vars);
}

// Ask 专用入口：自动补 {actor}（主公技代打提示需要主公座位号）与 {n}（弃牌张数）
// ★8.6.1：promptMap **未命中一律回落「请按操作提示」**，禁止把英文裸 key 打到界面
//   （服务端新增 prompt 而我们没登记时，界面上出现的是中文兜底而非 `xxx_prompt`）。
function askPrompt(ask, vars) {
    if (!ask || !ask.prompt) return "";
    var v = vars || {};
    if (v.actor === undefined && ask.actor !== undefined && ask.actor >= 0) {
        v.actor = ask.actor + 1;                  // 座位号从 0 起，界面展示从 1 起
    }
    // ★{n}：弃牌阶段的「需弃置 N 张」取服务端权威 min_choose。
    //   原实现只补 {actor}，模板里的 `{n}` 原样上屏 —— 实测显示
    //   「弃牌：弃牌阶段：需弃置 {n} 张牌」（8.11.4 / V8-34 零裸占位）。
    if (v.n === undefined && ask.min_choose !== undefined) {
        v.n = Number(ask.min_choose) || 0;
    }
    var key = String(ask.prompt);
    if (promptMap[key] === undefined) return FALLBACK_PROMPT;
    return _fill(promptMap[key], v);
}

function optionLabel(key) {
    if (!key) return "";
    var t = optionLabelMap[key];
    return (t === undefined) ? String(key) : t;   // 降级：显示原文
}

function reason(key) {
    if (!key) return "";
    var t = reasonMap[key];
    return (t === undefined) ? String(key) : t;
}

// EVT_MESSAGE(20) 专用入口：只查 msgIdMap，绝不回退到 reasonMap（分表纪律）。
// 未登记 key 按降级规则显示服务端原文 + 调试角标，禁止空串 / 崩溃。
function msgText(key) {
    if (!key) return "";
    var t = msgIdMap[key];
    if (t === undefined) return String(key) + " [未登记文案]";
    return t;
}

// ---- 昵称失败码（4.5.2 流程 2：五类逐条中文，10003 不回显原词）----
// ★业务层两个实现的失败回执已保证 msg 不含被拒昵称原文；
//   只有 10005 会带剩余秒数（其余码 msg 为空）。
var nickErrorMap = {
    10003: "昵称不合规：须为 2–4 个纯中文字（含过滤词/非法字符一律拒绝）",
    10004: "该昵称已被占用，请换一个",
    10005: "改昵称冷却中，剩余 {n} 秒",      // msg = 剩余秒数
    10006: "您已有昵称，请使用「修改昵称」",
    10007: "您还没有昵称，请先创建"
};

function nickErrorText(code, msg) {
    var c = Number(code);
    var t = nickErrorMap[c];
    if (t === undefined) return (msg && String(msg).length > 0)
        ? String(msg) : ("昵称操作失败（" + c + "）");
    return _fill(t, { n: (msg && String(msg).length > 0) ? String(msg) : "?" });
}

// ---- 房间系统错误码（4.5.3 B / 框架 err_code 2000-2016）----
var roomErrorMap = {
    2001: "暂无可加入的房间",                 // RoomNotFound → 大厅页转「是否创建房间」
    2002: "房间已满",
    2003: "房间已锁定",
    2004: "房间密码错误",
    2005: "您已在房间中",
    2006: "您不在房间中",
    2007: "只有房主可以操作",
    2008: "当前不在准备阶段",
    2009: "对局进行中",
    2010: "房间已解散",
    2011: "您已被请离房间",
    2012: "房间配置过大",
    2013: "房间名过长",
    2014: "房间密码过长（最多 32 字节）",
    2015: "尚未满足开始条件（人数不足或有人未准备）",
    2016: "不能请离自己"
};

function roomErrorText(code, msg) {
    var c = Number(code);
    var t = roomErrorMap[c];
    if (t === undefined) return (msg && String(msg).length > 0)
        ? String(msg) : ("房间操作失败（" + c + "）");
    return t;
}

// ---- 框架通用错误码（总体方案书 2.4.2 前置分区：0/3/4）----
var commonErrorMap = {
    3: "消息被拦截（空消息或非法请求）",
    4: "客户端版本过低，已被服务器拒绝"
};

// ---- 框架账号系统错误码（err_code 1001-1012 / 5.2 错误提示）----
var acctErrorMap = {
    1001: "邮箱格式不正确",
    1002: "密码强度不足",
    1003: "该邮箱已注册",
    1004: "账号或密码错误",
    1005: "账号已锁定",
    1006: "账号已被封禁",
    1007: "登录凭证无效，请重新登录",
    1008: "登录凭证已过期，请重新登录",
    1009: "设备标识无效",
    1010: "服务器繁忙，请稍后再试",
    1011: "旧密码不正确",
    1012: "重连失败（房间已解散或状态已变更）"
};

// ---- 框架聊天系统错误码（err_code 6001-6004 / 5.5 world 冷却等）----
var chatErrorMap = {
    6001: "消息过长",
    6002: "发言冷却中，请稍后再试",
    6003: "频道不存在",
    6004: "私聊频道数量已达上限"
};

// ---- 游戏业务错误码（总体方案书 2.4.2：10001-10030，★5.2「不显示裸码」）----
var bizErrorMap = {
    10001: "房间配置项系统锁定，禁止修改",
    10002: "房间配置值越界",
    // 10003-10007 走 nickErrorMap（含 rule/cooldown 细节）
    10008: "存储异常，请稍后再试",
    10009: "查询目标不存在或请求非法",
    10010: "竞技场未开放",
    10011: "竞技场积分门槛不足",
    10012: "未在匹配队列中或重复入队",
    10020: "开局校验失败（身份配比缺失或卡包武将包无效）",
    10021: "对局操作非法（非当前回合或选择不合法）",
    10022: "对局中不允许该操作",
    10023: "未在对局中或对局已结束",
    10024: "非本人座位",
    10025: "当前不在准备阶段",
    10026: "请求参数非法",
    10030: "公告请求非法"
};

// ★统一错误文案入口（5.2）：任何业务/框架错误码都给中文可读文案，
//   不显示裸码；debug=true 时可附加码值（「调试模式可附加码值」）。
//   分发表优先级：昵称码（细节最全）→ 房间码 → 账号码 → 聊天码 → 业务码 → 通用码；
//   全部未命中时回落服务端 msg（非裸码）或「操作失败」。
function errorText(code, msg, debug) {
    var c = Number(code);
    var t = "";
    if (c >= 10003 && c <= 10007) return _withCode(nickErrorText(c, msg), c, debug);
    if (c >= 2001 && c <= 2016)   return _withCode(roomErrorText(c, msg), c, debug);
    t = acctErrorMap[c] || chatErrorMap[c] || bizErrorMap[c] || commonErrorMap[c];
    if (t === undefined || t === "") {
        // 未登记码：显示服务端原文（便于排查，非裸码）+ 调试角标（2.5 第 3 条降级）
        var s = (msg && String(msg).length > 0)
                ? String(msg) : "操作失败";
        if (debug === true && s.indexOf("[未登记文案]") < 0) s += " [未登记文案]";
        return _withCode(s, c, debug);
    }
    return _withCode(t, c, debug);
}

function _withCode(text, code, debug) {
    return (debug === true) ? (String(text) + "（" + Number(code) + "）") : String(text);
}

// 调试用：返回未登记键（供静态检查/开发期自检）。
// ★四张表全纳入（含新增 msgIdMap），空值键即视为未登记。
function unregisteredKeys() {
    var out = [];
    var tables = [promptMap, optionLabelMap, reasonMap, msgIdMap];
    for (var i = 0; i < tables.length; ++i) {
        for (var k in tables[i]) {
            if (tables[i][k] === undefined || tables[i][k] === "") out.push(k);
        }
    }
    return out;
}

// ---- 表 5：界面通用文案（key → 中文），t(key, fallback) 取词 ----
var uiTextMap = {
    "nickRequired": "请先创建昵称后再进行对局"
};

function t(key, fallback) {
    var v = uiTextMap[key];
    return (v === undefined) ? String(fallback ? fallback : key) : v;
}

// ---- 表 6：模式卡「一句说明」（mode_id → 中文，4.5.3 模式卡）----
// ★纯展示文案：wire ModeInfo 只有 display_name，没有说明字段；
//   未登记 mode_id 降级为空说明，不编造。
var modeDescMap = {
    "identity_normal": "经典身份对局，与真人玩家同场",
    "identity_pve": "人机对战，随时开局练手",
    "identity_arena": "竞技匹配，敬请期待"
};

function modeDesc(modeId) {
    var d = modeDescMap[String(modeId ? modeId : "")];
    return (d === undefined) ? "" : d;
}

// ---- 表 7：客户端本地推导的战报行（reason key → 中文）----
// ★为什么需要：服务端 0x1112 GameLogPush 的发送点 GameSession::send_game_log_push
//   至今零调用（只有编码器），出牌记录框在真机上恒为「暂无战报」。10.2 方案 B
//   允许客户端本地生成战报行，本表就是那批文案的唯一出处（不接受在 QML/C++ 里
//   内联中文字符串）。
// ★纪律：只对**事件里确实存在的权威字段**做映射，一行只讲一件事；
//   查不到 key 返回空串，调用方**不得**把空串写成战报（宁缺不编，8.11.9）。
var battleMap = {
    // engine.cpp:1047-1048 —— 主公误杀忠臣，主公把手牌与装备以 reason="punish" 全弃
    "punish": "主公误杀忠臣，弃置其所有手牌与装备"
};

function battleText(key) {
    if (!key) return "";
    var t = battleMap[key];
    return (t === undefined) ? "" : t;
}

// ---- 表 8：第 10 章战报行（10.2 方案 B 的**唯一文案出处**）----
// ★为什么放在本文件：10.2 原文要求"复用 2.5 的 i18n.js + 座位/牌名拼接"；
//   战报是展示层文案，规则判断一律不做。EventFxLayer 只负责"什么时候写"，
//   "写成什么"全部在这里。
// ★纪律（与 battleText 同口径）：
//   ① 一行只讲一件事；查不到牌名/技能名时**不编造**，改用不含牌的句式；
//   ② 拿不到权威字段（如 CARD_MOVE 的 count=0）时不写这一行，返回空串；
//   ③ 服务端补发 0x1112 GameLogPush 后（S-5），本表保留作文案源，
//      入口换成 ChatListModel::appendBattleLog，UI 零改动。
var battleLineMap = {
    turn:        "轮到 {seat}",
    phase:       "{seat} 进入{phase}阶段",
    phaseSkip:   "{seat} 的{phase}阶段被【{skill}】跳过",
    draw:        "{seat} 摸 {n} 张牌",
    discard:     "{seat} 弃置 {n} 张牌",
    gain:        "{to} 获得 {from} 的一张牌",
    useCard:     "{seat} 使用【{card}】{targets}",
    useCardNoName: "{seat} 使用了一张牌{targets}",
    damage:      "{seat} 受到 {n} 点伤害",
    damageFrom:  "{seat} 受到来自 {src} 的 {n} 点伤害",
    recover:     "{seat} 回复 {n} 点体力",
    dying:       "{seat} 濒死",
    death:       "{seat} 阵亡",
    deathRole:   "{seat} 阵亡，身份为{role}",
    judge:       "{seat} 判定【{reason}】{ok}",
    judgePlain:  "{seat} 进行判定{ok}",
    pindian:     "{a} 与 {b} 拼点，{w} 获胜",
    skill:       "{seat} 发动【{skill}】",
    chainsOn:    "{seat} 进入横置状态",
    chainsOff:   "{seat} 解除横置",
    flipOn:      "{seat} 翻面",
    flipOff:     "{seat} 翻回正面",
    mark:        "{seat} 的{mark}变为 {n}",
    equip:       "{seat} 装备【{card}】",
    equipNoName: "{seat} 更换了装备",
    kingdom:     "{seat} 势力变更",
    shown:       "{seat} 展示了 {n} 张牌",
    round:       "第 {n} 轮开始",
    gameStart:   "对局开始"
};

// 六阶段中文名（phaseId → 文案；10.1 第 2 行 / 10.3.1 阶段推进）
var phaseNameMap = { 0: "准备", 1: "判定", 2: "摸牌", 3: "出牌", 4: "弃牌", 5: "结束" };
function phaseName(id) {
    var v = phaseNameMap[Number(id)];
    return (v === undefined) ? "" : v;
}

// 身份名（sgs::RoleId：LORD=0 LOYAL=1 REBEL=2 SPY=3，与 identity_table.js 同口径）
var roleNameMap = { 0: "主公", 1: "忠臣", 2: "反贼", 3: "内奸" };
function roleName(id) {
    var v = roleNameMap[Number(id)];
    return (v === undefined) ? "" : v;
}

// ---- 表 9：各身份的胜利条件（4.5.8 第 6 条 / 10.1 第 21 行「主公金徽 + 胜利条件」）----
// ★纯展示文案：胜负**判定**在服务端（gameOver.result），这里只回答"我的胜利条件是什么"，
//   不参与任何结算；未登记身份返回空串（不编造）。
var winConditionMap = {
    0: "消灭所有反贼与内奸",
    1: "保护主公，消灭所有反贼与内奸",
    2: "推翻主公",
    3: "成为最后的生还者"
};
function winCondition(roleId) {
    var v = winConditionMap[Number(roleId)];
    return (v === undefined) ? "" : v;
}

// 座位标签：「X 号位」（内部 0 起、界面 1 起）；-1 = 系统
var _seatCn = ["一", "二", "三", "四", "五", "六", "七", "八"];
function seatLabel(seat) {
    var n = Number(seat);
    if (isNaN(n) || n < 0) return "系统";
    return ((_seatCn[n] !== undefined) ? _seatCn[n] : String(n + 1)) + " 号位";
}

// 牌名：事件自带的 cardNameCn（C++ 展示层补键）优先，其次交给调用方注入的查表函数；
// 都拿不到返回空串 —— 调用方必须走「不带牌名」的句式，不得编造（8.11.9）。
function _battleCard(em, ctx) {
    var cn = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
    if (cn.length > 0) return cn;
    if (ctx && typeof ctx.cardName === "function") {
        var v = ctx.cardName(Number(em.card));
        if (v !== undefined && v !== null && String(v).length > 0) return String(v);
    }
    return "";
}

// 技能名：技能 id 是英文 key，查不到中文名时**整段不写技能名**
// （宁可用"发动了技能"的泛化句式，也不把 `wusheng` 打到战报里）。
function _battleSkill(em, ctx) {
    var id = String(em.skill === undefined || em.skill === null ? "" : em.skill);
    if (id.length === 0) return "";
    if (ctx && typeof ctx.skillName === "function") {
        var v = ctx.skillName(id);
        if (v !== undefined && v !== null && String(v).length > 0 && String(v) !== id) return String(v);
    }
    return "";
}

// 目标串：「→ 二 号位、三 号位」；无目标返回空串
function _battleTargets(em) {
    var list = [];
    if (em.targets && em.targets.length !== undefined) {
        for (var i = 0; i < em.targets.length; ++i) {
            var s = Number(em.targets[i]);
            if (s >= 0) list.push(_seatCn[s] !== undefined ? ("→ " + _seatCn[s] + " 号位")
                                                          : ("→ " + String(s + 1) + " 号位"));
        }
    }
    if (list.length === 0) {
        var t = Number(em.target);
        if (!isNaN(t) && t >= 0) list.push(_seatCn[t] !== undefined ? ("→ " + _seatCn[t] + " 号位")
                                                                  : ("→ " + String(t + 1) + " 号位"));
    }
    return list.length > 0 ? (" " + list.join("、")) : "";
}

// em → 一行中文战报（空串 = 这次事件不写战报）
// ctx（全部是展示层查表，不含规则）：ctx.cardName(rawId) / ctx.skillName(skillId)
function battleLine(em, ctx) {
    if (!em) return "";
    var c = Number(em.evt);
    var s = seatLabel(em.seat);
    var t = seatLabel(em.target);
    var n = Number(em.value);
    if (isNaN(n)) n = 0;

    switch (c) {
    case 1:   // TURN_CHANGE
        return _fill(battleLineMap.turn, { seat: s });

    case 2: { // PHASE_CHANGE
        var ph = phaseName(n);
        if (ph.length === 0) return "";
        var sk2 = _battleSkill(em, ctx);
        return (sk2.length > 0)
            ? _fill(battleLineMap.phaseSkip, { seat: s, phase: ph, skill: sk2 })
            : _fill(battleLineMap.phase, { seat: s, phase: ph });
    }

    case 3: { // CARD_MOVE
        var from = Number(em.fromArea);
        var to   = Number(em.toArea);
        var rsn = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        var cnt = Number(em.count);
        if (isNaN(cnt) || cnt <= 0) cnt = 1;
        if (rsn === "punish") return battleText("punish");      // 既有唯一行，不重复
        // ★真机「使用牌」= CARD_MOVE(HAND→PROCESSING, reason=use_card)（engine.cpp:2301）；
        //   EVT_CARD_USE(4) 只在【流离】改指时产生。不在这里写，真机战报就永远没有
        //   「X 使用【杀】」这一行（只有 Mock 有）。
        if (rsn === "use_card") {
            var c3 = _battleCard(em, ctx);
            return (c3.length > 0)
                ? _fill(battleLineMap.useCard, { seat: s, card: c3, targets: "" })
                : _fill(battleLineMap.useCardNoName, { seat: s, targets: "" });
        }
        if (rsn === "steal" || rsn === "gain")
            return _fill(battleLineMap.gain, { to: t, from: s });
        if (from === 0 && to === 3) return _fill(battleLineMap.draw, { seat: t, n: cnt });
        if (to === 1) return _fill(battleLineMap.discard, { seat: s, n: cnt });
        if (rsn === "reshuffle") return "";                     // 洗牌不进战报（刷屏且无信息量）
        return "";                                                 // 其余移动不写
    }

    case 4: { // CARD_USE
        var card4 = _battleCard(em, ctx);
        var tg4 = _battleTargets(em);
        return (card4.length > 0)
            ? _fill(battleLineMap.useCard, { seat: s, card: card4, targets: tg4 })
            : _fill(battleLineMap.useCardNoName, { seat: s, targets: tg4 });
    }

    case 5: { // DAMAGE（em.seat = 来源，em.target = 受伤者）
        if (n <= 0) return "";                 // 0 点伤害（被减免到 0）不写，属噪声
        var victim = (Number(em.target) >= 0) ? seatLabel(em.target) : s;
        var src = (Number(em.seat) >= 0 && Number(em.target) >= 0) ? seatLabel(em.seat) : "";
        return (src.length > 0)
            ? _fill(battleLineMap.damageFrom, { seat: victim, src: src, n: n })
            : _fill(battleLineMap.damage, { seat: victim, n: n });
    }

    case 6: { // HP_CHANGE：数值变化（体力上限/减上限），有量才写
        if (n === 0) return "";
        return _fill(battleLineMap.mark, { seat: s, mark: "体力", n: n });
    }

    case 7:   // RECOVER：点数 0 的回血不写（等于什么都没回，写出来是噪声）
        if (n === 0) return "";
        return _fill(battleLineMap.recover, { seat: s, n: n });

    case 8:   // DYING
        return _fill(battleLineMap.dying, { seat: s });

    case 9: { // DEATH（em.role = 阵亡亮身份）
        var rn = roleName(Number(em.role));
        return (rn.length > 0)
            ? _fill(battleLineMap.deathRole, { seat: s, role: rn })
            : _fill(battleLineMap.death, { seat: s });
    }

    case 10: { // JUDGE（em.value = 1/0 成败，em.reason = 判定原因 key）
        var ok = (n !== 0) ? "成功" : "失败";
        var rk = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        var rcn = reason(rk);
        if (rcn.length > 0 && rcn !== rk)
            return _fill(battleLineMap.judge, { seat: s, reason: rcn, ok: ok });
        return _fill(battleLineMap.judgePlain, { seat: s, ok: ok });
    }

    case 11: { // PINDIAN（em.seat = A，em.target = B，em.value = 胜者座位）
        var w = (n >= 0) ? seatLabel(n) : "";
        if (w.length === 0) return "";
        return _fill(battleLineMap.pindian, { a: s, b: t, w: w });
    }

    case 12: { // SKILL_FIRE
        var sk = _battleSkill(em, ctx);
        return (sk.length > 0) ? _fill(battleLineMap.skill, { seat: s, skill: sk }) : "";
    }

    case 13:  // CHAINS（em.value = 1 横置 / 0 解除）
        return (n !== 0) ? _fill(battleLineMap.chainsOn, { seat: s })
                         : _fill(battleLineMap.chainsOff, { seat: s });

    case 14:  // FLIP
        return (n !== 0) ? _fill(battleLineMap.flipOn, { seat: s })
                         : _fill(battleLineMap.flipOff, { seat: s });

    case 15: { // MARK_CHANGE（em.reason = mark_id，em.value = delta，em.target = new_value）
        var mid = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        if (mid.length === 0 || n === 0) return "";
        return _fill(battleLineMap.mark, { seat: s, mark: mid, n: Number(em.target) });
    }

    case 16: { // EQUIP_CHANGE（em.card = 新装备，em.value = 槽位）
        var card16 = _battleCard(em, ctx);
        return (card16.length > 0) ? _fill(battleLineMap.equip, { seat: s, card: card16 })
                                   : _fill(battleLineMap.equipNoName, { seat: s });
    }

    case 17:  // KINGDOM_CHANGE（无中文势力名表 → 只写"势力变更"，不编造）
        return _fill(battleLineMap.kingdom, { seat: s });

    case 18: { // CARD_SHOWN
        var n18 = (em.cards && em.cards.length !== undefined) ? Number(em.cards.length) : 0;
        if (n18 <= 0) return "";
        return _fill(battleLineMap.shown, { seat: s, n: n18 });
    }

    case 19:  // ASK_ANSWERED：应答本身不进战报（一次出牌会产生多条，必刷屏）
        return "";

    case 20: { // MESSAGE：round_start 用权威轮次，其余走 msgIdMap
        var mid20 = String(em.msgId === undefined || em.msgId === null ? "" : em.msgId);
        if (mid20 === "round_start") {
            if (n <= 0) return "";
            return _fill(battleLineMap.round, { n: n });
        }
        var mt = msgText(mid20);
        return (mt.length > 0 && mt !== mid20) ? mt : "";
    }

    case 21:  // GAME_START
        return battleLineMap.gameStart;
    }
    return "";   // 未登记码：不写战报、不报错
}
