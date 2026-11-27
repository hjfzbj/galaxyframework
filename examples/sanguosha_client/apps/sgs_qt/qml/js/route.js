// qml/js/route.js —— 页面路由判据唯一实现（UI 方案书 4.3 状态表）
//
// ★为什么必须是纯函数：4.3 的路由表有 11 个状态、且有三处**优先级**（选将在房间/对局之前、
//   匹配在首页/大厅/房间/对局之前、结算在房间之前）。写成纯函数才能被脚本逐条验证，
//   而不是只能在人肉点界面时"看起来对"。
// ★本文件不含任何状态：输入是一个状态快照对象，输出是页面 qrc 相对路径。
//   UI 本地态（registering / selectedMode / heroPicking / matching / resultVisible / replay）
//   由 state/AppUi.qml 持有，**不进协议、不写 GameClient**（4.3 注）。
.pragma library

// 页面清单（1.4 目录规范：15 个页面，全部在 qml/pages/ 下）
var PAGES = {
    serverSelect: "pages/ServerSelectPage.qml",
    login:        "pages/LoginPage.qml",
    register:     "pages/RegisterPage.qml",
    modeSelect:   "pages/ModeSelectPage.qml",
    modeLobby:    "pages/ModeLobbyPage.qml",
    heroPick:     "pages/HeroPickPage.qml",
    match:        "pages/MatchPage.qml",
    room:         "pages/RoomPage.qml",
    game:         "pages/GamePage.qml",
    result:       "pages/ResultPage.qml",
    replay:       "pages/ReplayPage.qml",
    rank:         "pages/RankPage.qml",
    announce:     "pages/AnnouncePage.qml",
    settings:     "pages/SettingsPage.qml",
    profile:      "pages/ProfilePage.qml"
};

// 4.3 判据 → 页面。★顺序即优先级，不可随意调换：
//   ① 回放是工具模式，压过一切；
//   ② 未建连一律回选择服务器（切换服务器 = 断开，4.3 末段）；
//   ③ 已连接未登录：注册页与登录页互斥；
//   ④ matching 优先于首页 / 大厅 / 房间 / 对局（4.3 加粗）；
//   ⑤ inGame 优先于 heroPicking（2026-11-24 官方流程）：匹配完成即进入对局页面，
//      选将改为对局页内的浮层；heroPick 页面仅作 inGame=false 时的兜底宿主；
//   ⑥ 结算（gameOver）发生在 inGame 刚置 false 之后，必须压过 inRoom；
//   ⑦ 最后才是大厅 / 首页。
function resolve(s) {
    if (!s) return PAGES.serverSelect;
    // 辅助页（排行 / 公告 / 设置 / 资料 / 录像）优先：它们是 UI 本地态压栈，不改会话状态
    if (s.subPage) return s.subPage;
    if (s.replay) return PAGES.replay;
    if (!s.connected) return PAGES.serverSelect;
    if (!s.loggedIn) return s.registering ? PAGES.register : PAGES.login;
    if (s.matching || s.inMatch) return PAGES.match;
    // ★2026-11-24：已进入对局时，选将只作为对局页内的浮层，不再切走页面。
    if (s.inGame) return PAGES.game;
    if (s.heroPicking) return PAGES.heroPick;
    if (s.resultVisible) return PAGES.result;
    if (s.inRoom) return PAGES.room;
    if (s.selectedMode) return PAGES.modeLobby;
    return PAGES.modeSelect;
}

// 页面短名（诊断输出用：route.page=GamePage）
function name(file) {
    var base = String(file || "");
    var i = base.lastIndexOf("/");
    if (i >= 0) base = base.substring(i + 1);
    return base.replace(/\.qml$/, "");
}

// 诊断用：4.3 状态表的 13 个判据组合（--dump-route 逐条打印）
function table() {
    return [
        { case: "subPage",       state: { subPage: PAGES.announce, connected: true, loggedIn: true, inGame: true } },
        { case: "replay",        state: { replay: true,  connected: true,  loggedIn: true } },
        { case: "noConnect",     state: { connected: false } },
        { case: "connected",     state: { connected: true,  loggedIn: false } },
        { case: "registering",   state: { connected: true,  loggedIn: false, registering: true } },
        { case: "modeSelect",    state: { connected: true,  loggedIn: true } },
        { case: "modeLobby",     state: { connected: true,  loggedIn: true, selectedMode: true } },
        { case: "matching",      state: { connected: true,  loggedIn: true, selectedMode: true, matching: true } },
        { case: "inMatch",       state: { connected: true,  loggedIn: true, inMatch: true } },
        { case: "heroPick",      state: { connected: true,  loggedIn: true, inRoom: true, heroPicking: true } },
        { case: "gameHeroPick",  state: { connected: true,  loggedIn: true, inRoom: true, inGame: true, heroPicking: true } },
        { case: "room",          state: { connected: true,  loggedIn: true, inRoom: true } },
        { case: "game",          state: { connected: true,  loggedIn: true, inRoom: true, inGame: true } },
        { case: "result",        state: { connected: true,  loggedIn: true, inRoom: true, resultVisible: true } }
    ];
}
