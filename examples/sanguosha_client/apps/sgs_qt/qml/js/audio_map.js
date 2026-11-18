// qml/js/audio_map.js —— 音频 id 的唯一映射表（UI 方案书 10.5 A/B/C/D 四张表）
//
// ★10.5「插入纪律」第 1 条：音频只由 10.5 表登记的触发点产生，且与 EventFxLayer
//   **共用同一条按 seq 串行的事件队列**，同一次事件不播两遍 —— 所以映射表放在
//   fx 层调用，其它任何地方不得自行给事件配音。
// ★第 4 条：未知 code / skill_id / heroId 一律回落 `*_generic`，不报错、
//   **不静默吞掉整个事件**（返回 null 只是"这次没有对应音频"，事件本身照播）。
// ★纯函数、零规则：只读 em 的展示字段（evt/card/reason/fromArea/toArea/value/skill），
//   不读 state_、不调 Query、不改 currentAsk（10.5 纪律第 2 条）。
//
// 表分工（本节与方案书 10.5 一一对应）：
//   A 表 `bgmForRoute()`   场景 BGM（A1–A9，单路循环，路由驱动）
//   B 表 `uiSfx()`          UI 操作音效（B1–B10）
//   C 表 `forEvent()`       对局流程与事件（C1–C20；C21–C26 属页面状态，走 uiSfx）
//   D 表 `voiceForEvent()`  武将台词（D1–D4）
.pragma library

// ---- 牌 code → 出牌/响应音效（C7 / C8）----
// code 来自 card_spec（大写，如 "SHA"/"SHAN"/"TAO"/"WUXIE"/"GUOHE"）；统一小写查表。
var cardSfx = {
    "sha": "sfx_card_sha",
    "shan": "sfx_card_shan",
    "tao": "sfx_card_tao",
    "jiu": "sfx_card_jiu",
    "wuxie": "sfx_card_wuxie",
    // 锦囊：落在同一族（C7 允许按牌名细分，未单列的一律 trick 族）
    "guohe": "sfx_card_trick",
    "shunshou": "sfx_card_trick",
    "juedou": "sfx_card_trick",
    "wuzhong": "sfx_card_trick",
    "nanman": "sfx_card_trick",
    "wanjian": "sfx_card_trick",
    "taoyuan": "sfx_card_trick",
    "wugu": "sfx_card_trick",
    "lebu": "sfx_card_trick",
    "shandian": "sfx_card_trick",
    // 装备：C10 走 sfx_flow_equip，但出牌瞬间按牌类给装备音更贴官方
    "qinggang": "sfx_card_equip",
    "cixiong": "sfx_card_equip",
    "qinglong": "sfx_card_equip",
    "zhangba": "sfx_card_equip",
    "guanshi": "sfx_card_equip",
    "fangtian": "sfx_card_equip",
    "qilin": "sfx_card_equip",
    "bagua": "sfx_card_equip",
    "renwang": "sfx_card_equip",
    "tengjia": "sfx_card_equip",
    "baiyin": "sfx_card_equip",
    "jueying": "sfx_card_equip",
    "dilu": "sfx_card_equip",
    "zhuahuangfeidian": "sfx_card_equip",
    "chitu": "sfx_card_equip",
    "dawan": "sfx_card_equip",
    "zixing": "sfx_card_equip"
};

function cardAudio(code) {
    var k = String(code === undefined || code === null ? "" : code).toLowerCase();
    if (k.length === 0) return "";
    var id = cardSfx[k];
    return id === undefined ? "sfx_card_generic" : id;   // C7：未知 code → generic
}

function _ev(id) {
    return (id && id.length > 0) ? { id: String(id), group: "SFX" } : null;
}

function _num(v, dflt) {
    var n = Number(v);
    return isNaN(n) ? dflt : n;
}

function _str(v) {
    return String(v === undefined || v === null ? "" : v);
}

// ctx（由 EventFxLayer 注入，全部是展示层查表，不含规则）：
//   ctx.cardCode(em) -> String    事件里的牌 code（em.cardCode 优先，其次查手牌模型）
//   返回 { id, group } 或 null（null = 这次事件不配音，不是错误）
function forEvent(em, ctx) {
    if (!em) return null;
    var c = _num(em.evt, -1);
    switch (c) {
    case 1:  return _ev("sfx_flow_turn");        // C3 回合开始
    case 2:  return _ev("sfx_flow_phase");       // C4 六阶段推进（每阶段一次，不重复）
    case 3: {                                    // C5/C6/C7/C9 摸牌 / 弃牌 / 出牌 / 拿牌
        var from = _num(em.fromArea, -1);
        var to   = _num(em.toArea, -1);
        var reason = _str(em.reason);
        if (reason === "steal" || reason === "gain") return _ev("sfx_flow_steal");
        // ★真机「出牌」= CARD_MOVE(HAND→PROCESSING, reason=use_card)（engine.cpp:2301），
        //   EVT_CARD_USE(4) 只在【流离】改指时产生。C7 是**高优先级不可打断**的出牌音，
        //   不在这里接，真机整局都听不到【杀】/【闪】/【桃】的专属音效。
        if (reason === "use_card") {
            var uc = (ctx && typeof ctx.cardCode === "function")
                     ? _str(ctx.cardCode(em)) : _str(em.cardCode);
            return _ev(cardAudio(uc));
        }
        if (to === 1) return _ev("sfx_flow_discard");
        if (from === 0 && to === 3) return _ev("sfx_flow_draw");
        return null;                             // 其余移动（装备替换等）走 C10 自己的事件
    }
    case 4: {                                    // C7 出牌（按牌名）
        var code = (ctx && typeof ctx.cardCode === "function")
                   ? _str(ctx.cardCode(em)) : _str(em.cardCode);
        return _ev(cardAudio(code));
    }
    case 5:  return _ev("sfx_flow_damage");      // C13
    case 6:  return null;                        // 体力数值变化无独立音（避免与 5/7 重复）
    case 7:  return _ev("sfx_flow_recover");     // C14
    case 8:  return _ev("sfx_flow_dying");       // C15
    case 9:  return _ev("sfx_flow_death");       // C16（D2 台词由 voiceId 另算）
    case 10: return _ev(_num(em.value, 0) !== 0 ? "sfx_flow_judge_hit"   // C11
                                                : "sfx_flow_judge_miss");
    case 11: return _ev("sfx_flow_pindian");     // C12（预留，服务端无产生点）
    case 12: return _ev("sfx_flow_skill");       // C17（D1 台词由 voiceId 另算）
    case 13: return _ev("sfx_flow_chain");       // C19
    case 14: return _ev("sfx_flow_flip");        // C19
    case 15: return null;                        // 标记增减无独立音
    case 16: return _ev("sfx_flow_equip");       // C10
    case 17: return null;                        // 势力变化无独立音
    case 18: return _ev("sfx_flow_shown");       // C18
    case 19: return null;    // C8：响应牌的声音已由 3/4 号事件带出，不重复播（纪律第 1 条）
    case 20: return null;                        // 系统播报走字幕/战报，不配音
    case 21: return _ev("sfx_flow_start");       // C1 开局身份揭示
    }
    return null;                                 // 未登记码：不配音、不报错
}

// ---- D 表：武将台词 id 模板（D1 技能 / D2 阵亡 / D3 胜利 / D4 登场）----
// ★多条随机（_<nn>）由 SgsAudio 侧按已存在的编号兜底；这里只给**模板 id**，
//   并把 heroId/skillId 归一成小写（音频文件名统一小写，与环境无关）。
function voiceId(kind, heroId, skillId) {
    var h = _str(heroId).toLowerCase();
    if (h.length === 0) return "";
    var k = _str(kind).toLowerCase();
    if (k === "death") return "voice_" + h + "__death";
    if (k === "win")   return "voice_" + h + "__win";
    if (k === "enter") return "voice_" + h + "__enter";
    if (k === "skill") {
        var s = _str(skillId).toLowerCase();
        if (s.length === 0) return "";
        return "skill_" + h + "__" + s;
    }
    return "";
}

// 事件 → 台词请求（10.5 D 表）。返回 { id, group:"VOICE" } 或 null。
// ctx 需提供 ctx.heroOf(seat)（展示层查座位武将 id）。
function voiceForEvent(em, ctx) {
    if (!em || !ctx || typeof ctx.heroOf !== "function") return null;
    var c = _num(em.evt, -1);
    if (c === 9) {                                        // D2 阵亡
        var id9 = voiceId("death", ctx.heroOf(_num(em.seat, -1)));
        return id9.length > 0 ? { id: id9, group: "VOICE" } : null;
    }
    if (c === 12) {                                       // D1 技能
        var id12 = voiceId("skill", ctx.heroOf(_num(em.seat, -1)), em.skill);
        return id12.length > 0 ? { id: id12, group: "VOICE" } : null;
    }
    if (c === 21) {                                       // D4 登场
        var id21 = voiceId("enter", ctx.heroOf(_num(em.seat, -1)));
        return id21.length > 0 ? { id: id21, group: "VOICE" } : null;
    }
    return null;
}

// ======================= B 表：UI 操作音效（B1–B10）=======================
// ★插入点纪律（10.5 第 1 条）：这些 id 只允许由**页面/控件的真实交互**触发，
//   fx 层不得代劳；`EventFxLayer` 只负责 C 表（事件类）。
// ★kind 是"语义键"，不是文件名：以后换音频只改本表，不碰调用点。
var uiSfxMap = {
    click:     "sfx_ui_click",        // B1 任意按钮点击 / B9 设置变更
    tab:       "sfx_ui_tab",          // B2 Tab 切换（房间/世界、设置分组、回放控制）
    send:      "sfx_ui_send",         // B3 聊天发送
    ready:     "sfx_ui_ready",        // B4 准备 / 取消准备
    confirm:   "sfx_ui_confirm",      // B4 房主改配置 / B6 确定 / 结束出牌
    cancel:    "sfx_ui_cancel",       // B6 取消
    end:       "sfx_ui_end",          // B6 结束出牌
    enterRoom: "sfx_ui_enter_room",   // B5 建房 / 加入 / 快速加入成功
    warning:   "sfx_ui_warning",      // B7 逃跑二次确认 / B10 Toast 告警 / C25 软告警
    trustee:   "sfx_flow_trustee",    // B8 托管开关 / C26 托管态变化
    // ---- C 表里由页面状态（而非事件）触发的四条 ----
    aoe:       "sfx_flow_aoe",        // C20 AOE 逐目标推进
    warning5:  "sfx_flow_warning",    // C21 Ask 剩余 5 秒
    timeout:   "sfx_flow_timeout",    // C22 Ask 超时
    flee:      "sfx_flow_flee",       // C24 逃跑 / 阵亡离场
    start:     "sfx_flow_start"       // C1 开局身份揭示（事件缺失时的兜底触发点）
};

function uiSfx(kind) {
    var k = _str(kind);
    var id = uiSfxMap[k];
    return (id === undefined) ? null : { id: String(id), group: "SFX" };
}

// ======================= A 表：场景 BGM（A1–A9）=======================
// 页面 → 音频 id。`@game` / `@result` 是**需要上下文**的两项，由 _resolve() 展开。
// ★A9：回放页默认静音（空串 = 停 BGM，不是"没配"）；风格画廊是诊断页，同样静音。
var bgmByPage = {
    "ServerSelectPage.qml": "bgm_connect",       // A1
    "LoginPage.qml":        "bgm_connect",       // A1（同场景不重启）
    "RegisterPage.qml":     "bgm_connect",       // A1（同场景不重启）
    "ModeSelectPage.qml":   "bgm_hall",          // A2
    "ModeLobbyPage.qml":    "bgm_hall",          // A2（不重启、不交叉淡入）
    "HeroPickPage.qml":     "bgm_hall",
    "MatchPage.qml":        "bgm_hall",
    "RankPage.qml":         "bgm_hall",
    "AnnouncePage.qml":     "bgm_hall",
    "SettingsPage.qml":     "bgm_hall",
    "ProfilePage.qml":      "bgm_hall",
    "RoomPage.qml":         "bgm_room",          // A3
    "GamePage.qml":         "@game",             // A4 / A5 / A6
    "ResultPage.qml":       "@result",           // A7 / A8
    "ReplayPage.qml":       "",                  // A9 默认静音
    "StyleGallery.qml":     ""
};

function _pageKey(page) {
    var p = _str(page).replace("\\", "/");
    var i = p.lastIndexOf("/");
    return (i >= 0) ? p.substring(i + 1) : p;
}

// 身份阵营：0/1 = 主忠，2 = 反贼，3 = 内奸（11.1 与 8.11 同口径）
function _sideOfRole(role) {
    var r = _num(role, -1);
    if (r === 0 || r === 1) return 0;
    if (r === 2) return 1;
    if (r === 3) return 2;
    return -1;
}

// 己方是否获胜：只读 gameOver 的 result（winner_side + results[] 里本人那一行），
// 不推断、不猜平局归属。平局（3）→ 返回 -1（A7/A8 都不播，兜底静音）。
function selfWon(result, mySeat) {
    if (!result) return -1;
    var ws = _num(result.winner_side, -1);
    if (ws === 3) return -1;
    var rows = result.results;
    var seat = _num(mySeat, -1);
    if (rows && rows.length !== undefined && seat >= 0) {
        for (var i = 0; i < rows.length; ++i) {
            var row = rows[i] || {};
            if (_num(row.seat, -2) !== seat) continue;
            var side = _sideOfRole(row.role);
            return (side < 0) ? -1 : (side === ws ? 1 : 0);
        }
    }
    return -1;
}

// ctx：{ pve:bool, heroBgm:String（A6 预留）, result:Object, mySeat:int }
// 返回 { id, group:"BGM" } 或 null（null = 本页静音/无 BGM）。
function bgmForRoute(page, ctx) {
    var key = _pageKey(page);
    var want = bgmByPage[key];
    if (want === undefined || want === null || want.length === 0) return null;
    var c = ctx || {};
    if (want === "@game") {
        // A4 身份局 / A5 PVE；A6 武将专属（预留：只有真的提供了音频文件才替换，
        //   否则回落 A4/A5 —— 不允许用不存在的 id 造成"看起来接了实际没声"）
        var base = (c.pve === true) ? "bgm_game_pve" : "bgm_game_identity";
        var hero = _str(c.heroBgm);
        return { id: (hero.length > 0 ? hero : base), group: "BGM" };
    }
    if (want === "@result") {
        var won = selfWon(c.result, c.mySeat);
        if (won === 1) return { id: "bgm_victory", group: "BGM" };     // A7
        if (won === 0) return { id: "bgm_defeat", group: "BGM" };      // A8
        return null;                                                   // 平局/未知：静音
    }
    return { id: String(want), group: "BGM" };
}
