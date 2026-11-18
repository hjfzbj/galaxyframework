// qml/pages/RoomPage.qml —— 房间等待页（UI 方案书 4.5.4 + 第 6 章 6.3 / 6.3.1 / 6.3.2）
//
// ★2026-11-16 用户定稿（第三轮形态，覆盖前两轮）：
//   ① 顶部 = 与身份局大厅**同构**的窄标题栏（`panels/RoomTitleBar.qml`）：
//      左侧公告滚动横幅 + 右侧「设置」图标（打开设置子页，与大厅同一落点）
//      +「返回」文字按钮（= 回前一页面 = 模式大厅，本页唯一离房入口）。
//      房间页不出现 home 图标（home 全客户端唯一语义 = 回首页，红线①）。
//   ② 房间信息**全部**落在右栏只读「房间信息」卡：房名（去 ;mode=）/ 房号
//      （点击复制）/ 模式·人数 / 房主金「主」徽 + 昵称 / 状态 / 座位数（锁定）/
//      出牌时长 / 允许聊天 / 允许旁观 / 用将 / 用牌 + 数据源标注（6.3.1 V6-19）。
//      ★创建完后房间参数不可再改：原 cbPlayTime/chkChat/chkSpec/「应用配置」
//        全部撤除（创建时参数经建房 metadata 一次生效）；用将用牌并入本卡，
//        独立 packCard/PackPanel 删除（"用将用牌不要单独显示一个框"）。
//   ③ 座位区与右栏间距 = gapXl（24dp，4.5.4 修订）。
//   ★只绑定 roomInfo 实际存在的键：绝不读 roomInfo.state / encrypted（6.1.2 #13）。
//   ★用将/用牌：S-12 到位后读服务端下发 field6/7；未下发时走本地规则镜像，
//     并明确标注「本地规则基线，非房间下发」，不把本地值伪装成房间级配置。
// ★6.3.2 达标态：PrepareDeadlineBar / PendingReadyBanner / GraceBar / 房主未开局 /
//   掉线宽限全部读同一份 gameClient.roomTimer 与 players[].remainingMs；
//   共享单调钟在 GameClient（C++）里，QML 侧零 Timer、不编造秒数。
// ★6.3 防占座三段式：AskLeave(auto) 自动离场、KickSuggest(auto) 房主自动踢、
//   RoomDismiss 回模式大厅并 Toast；不显「房间将解散」。
// ★几何全部走 Layout.*（4.5.4 公式），零写死 px。
// ★座位槽数按 roomInfo.seat_count / max_players 渲染**固定槽位**：人数变化只填槽或清槽，
//   已就座卡片位置不跳动（4.5.4 要点）。
// ★roomInfo 键走「最小集」snake_case（总体方案书 5682）：room_id / label / mode_id /
//   seat_count / max_players / play_time_sec / locked / owner_seat / is_same_ip /
//   allow_chat / allow_spectate。★不读 roomInfo.state / encrypted（6.1.2 #13）。
// ★「旁观 / 换座」不提供入口（S-11 / S-18 未实现，4.5.4 明确不做假入口）。
// ★离开：唯一入口 = 标题栏文字按钮 → requestLeave()；等待房直接 leaveRoom()，
//   对局中（inGame）二次确认并明确「离开将判逃跑」
//   （6.3 F-11 / V6-6；对局页 GamePage 8.10 另有同口径确认）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../panels"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt
import "../js/route.js" as Route

Item {
    id: root

    readonly property var info: gameClient.roomInfo
    readonly property int seatCount: {
        var n = Number(info.seat_count ? info.seat_count : (info.max_players ? info.max_players : 0));
        return n > 0 ? n : 8;          // 2.2 G-20 降级：缺值按 8 人占位，不白屏
    }
    readonly property string roomTitle: {
        var l = String(info.label ? info.label : "");
        var i = l.indexOf(";mode=");
        return i >= 0 ? l.substring(0, i) : (l.length > 0 ? l : "房间");
    }
    readonly property string modeId: String(info.mode_id ? info.mode_id : "")

    // ---- 6.3.1 RoomInfoBar 派生字段 ----
    // 服务端 0x1040 的 display_name 优先，缺注入时回落 mode_ui.json 的 title；
    // modeInfoChanged 时由下方 Connections 重刷（C++ 内部读的不是 Q_PROPERTY）。
    property string modeTitle: SgsModeUiPolicy.displayName(root.modeId)
    readonly property string ownerNickname: {
        var s = Number(info.owner_seat !== undefined ? info.owner_seat : -1);
        if (s < 0) return "—";
        var p = gameClient.players.playerAt(s);
        return (p && p.nickname) ? String(p.nickname) : ("第 " + (s + 1) + " 号位");
    }
    // ★状态只读 inGame / allReady / locked，不读 roomInfo.state / encrypted
    readonly property string roomStateText:
        info.locked === true ? "已锁定"
        : (gameClient.inGame ? "游戏中"
        : (gameClient.allReady ? "全员就绪" : "等待中"))
    readonly property bool packFromServer:
        info.hero_packs !== undefined && info.card_packs !== undefined
    // C-09 达标判据：任一已入座座位带 sameIpWith → 逐座位角标已生效，
    // 房间级降级提示条自动收起（V6-20「不得以降级态交付」）。
    readonly property bool sameIpSeatMarked: {
        for (var i = 0; i < root.seatCount; ++i) {
            var p = gameClient.players.playerAt(i);
            if (p && p.sameIpWith !== undefined && String(p.sameIpWith).length > 0) return true;
        }
        return false;
    }
    readonly property string packHeroText: root.packText(info.hero_packs, "标准武将", true)
    readonly property string packCardText: root.packText(info.card_packs, "标准牌 + 标准EX", false)
    function packText(v, fallback, isHero) {
        if (v === undefined || v === null || v === "") return fallback;
        var arr = Array.isArray(v) ? v : [v];
        if (arr.length === 0) return fallback;
        var out = "";
        for (var i = 0; i < arr.length; ++i) {
            var id = String(arr[i]);
            var cn = id === "standard" ? (isHero ? "标准武将" : "标准牌")
                   : (id === "standard_ex" ? "标准EX" : id);
            out += (i > 0 ? " + " : "") + cn;
        }
        return out;
    }

    // ---- 6.3 / 6.3.2 防占座三段式（C-14）与四类倒计时 ----
    property int  antiSquatSeat: -1
    property int  antiSquatMode: 0        // 0=无 1=AskLeave 2=KickSuggest
    property bool antiSquatAuto: false
    readonly property var timer: gameClient.roomTimer
    readonly property int graceSec: root.timer && root.timer.kind === "grace"
                                    ? Math.ceil(Number(root.timer.remainingMs) / 1000) : 0
    readonly property real graceRatio: root.timer && root.timer.kind === "grace"
                                       && Number(root.timer.totalMs) > 0
        ? Math.max(0, Math.min(1, Number(root.timer.remainingMs) / Number(root.timer.totalMs))) : 0
    readonly property int ownerHintSec: root.timer && root.timer.kind === "owner"
                                        ? Math.ceil(Number(root.timer.remainingMs) / 1000) : 0
    readonly property int offlineSeat: root.timer && root.timer.kind === "offline"
                                       ? Number(root.timer.seat) : -1
    readonly property int offlineSec: root.timer && root.timer.kind === "offline"
                                      ? Math.ceil(Number(root.timer.remainingMs) / 1000) : 0
    // 提示条只在「有目标且宽限未归零」时常驻；auto 处置已完成也收起，不残留。
    readonly property bool showAntiSquatBar:
        root.antiSquatMode > 0 && !root.antiSquatAuto

    // ---- 6.3.2「战报行」：座位清槽时的单行播报 ----
    // 方案书要求归零请离后显「XXX 已被请离，等待新玩家加入」，房主被请离时
    // 另推「XXX 已离场，N 号位接任房主」。昵称只能从**消失前**的座位快照取
    // （players 模型删除后已无该行），故在此维护一份轻量快照做 diff。
    property string roomLog: ""
    property int logSeq: 0
    property var seatCache: ({})
    property int lastEvtCode: 0

    function takeSeatSnapshot() {
        var m = ({});
        for (var i = 0; i < root.seatCount; ++i) {
            var p = gameClient.players.playerAt(i);
            if (!p || p.seat === undefined) continue;
            m[String(i)] = {
                name: String(p.nickname && p.nickname.length > 0
                             ? p.nickname : ("第 " + (i + 1) + " 号位")),
                counting: p.remainingMs !== undefined && Number(p.remainingMs) > 0
            };
        }
        return m;
    }
    function pushRoomLog(text) {
        root.roomLog = text;
        root.logSeq = root.logSeq + 1;
    }
    // 基线合并：只并入「新出现 / 改名」的座位，**保留已消失条目**——
    // 因为 GameClient 先发 playersUpdated（座位已删）再发 roomEvent(2/4)，
    // 若在这里就删，等 roomEvent 到达时已无从得知谁离开、昵称是什么。
    function mergeSeatCache() {
        var cur = root.takeSeatSnapshot();
        var m = ({});
        for (var k in root.seatCache) m[k] = root.seatCache[k];
        for (var k2 in cur) m[k2] = cur[k2];
        root.seatCache = m;
    }
    function refreshRoomLog() {
        var cur = root.takeSeatSnapshot();
        var prev = root.seatCache;
        var goneName = "";
        var goneCounting = false;
        for (var k in prev) {
            if (cur[k] === undefined) {
                goneName = String(prev[k].name);
                goneCounting = prev[k].counting === true;
            }
        }
        root.seatCache = cur;                 // 播报后收敛为真实座位表
        if (goneName.length === 0) return;
        // 被踢(4) 或「该座位此前正处倒计时」→ 请离口径；否则按主动离开
        root.pushRoomLog(root.lastEvtCode === 4 || goneCounting
                         ? (goneName + " 已被请离，等待新玩家加入")
                         : (goneName + " 已离开房间"));
    }

    // 自身准备态：走 players 模型（roomInfo 最小集不含 selfReady）
    readonly property bool selfReady: {
        var p = gameClient.players.playerAt(gameClient.mySeat);
        return p && p.ready === true;
    }
    // 未准备人数 / 最小剩余毫秒（4.5.4 PendingReadyBanner 的 N / M）
    readonly property int unreadyCount: {
        var n = 0;
        for (var i = 0; i < root.seatCount; ++i) {
            var p = gameClient.players.playerAt(i);
            if (p && p.seat !== undefined && p.ready !== true) ++n;
        }
        return n;
    }
    readonly property int seatedCount: {
        var n = 0;
        for (var i = 0; i < root.seatCount; ++i) {
            var p = gameClient.players.playerAt(i);
            if (p && p.seat !== undefined) ++n;
        }
        return n;
    }
    readonly property bool showPendingBanner: !gameClient.allReady && root.seatedCount >= 2
    readonly property bool showReadyBanner: gameClient.allReady
    // M：所有未准备座位 prepareRemainingMs 最小值 → 秒（字段缺席（S-14 未合流）则 0 不显）
    readonly property int pendingMinSec: {
        var minMs = -1;
        for (var i = 0; i < root.seatCount; ++i) {
            var p = gameClient.players.playerAt(i);
            if (p && p.seat !== undefined && p.ready !== true
                && p.remainingMs !== undefined && Number(p.remainingMs) >= 0) {
                var v = Number(p.remainingMs);
                if (minMs < 0 || v < minMs) minMs = v;
            }
        }
        return minMs > 0 ? Math.ceil(minMs / 1000) : 0;
    }

    InkScene {
        anchors.fill: parent
        seed: 13
        calligraphyText: root.roomTitle
    }

    // ---------------- 顶部：与大厅同构的窄标题栏（公告横幅 + 设置 + 返回）----------------
    // ★2026-11-16 用户定稿：房间信息全部落到右栏只读信息卡，标题栏只留
    //   公告横幅 + 设置 + 「返回」（返回 = 回前一页面 = 模式大厅，唯一离房入口）。
    RoomTitleBar {
        id: titleBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        viewportH: root.height
        marqueeText: gameClient.announcements && gameClient.announcements.length > 0
                     ? ("〈" + String(gameClient.announcements[0].title) + "〉｜"
                        + String(gameClient.announcements[0].content))
                     : "欢迎来到三国杀"
        onSettingsClicked: AppUi.openSubPage(Route.PAGES.settings)
        onMarqueeClicked: AppUi.openSubPage(Route.PAGES.announce)
        onBackRequested: root.requestLeave()
    }

    // ---------------- 底部条 ----------------
    Rectangle {
        id: actionBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: status.top
        anchors.margins: Layout.margin(root.width)
        anchors.bottomMargin: SgsTheme.size("gapSm")
        height: Layout.actionBarH(root.height)
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim

        // ★「返回」（= 离房回前一页面）唯一入口在顶部标题栏右侧（带文字，不用 home 图标），
        //   「设置」按钮打开设置子页（真实导航）；底部条不再放同义入口，
        //   左端保持空，主操作恒在右端（4.5.4 修订）。

        // 右端：准备 / 开始游戏（官方右下角主操作）
        Row {
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapMd")
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapSm")

            GiltButton {
                text: root.selfReady ? "取消准备" : "准备"
                primary: !root.selfReady
                pixelSize: SgsTheme.font.button
                sfxKind: "ready"      // ★10.5 B4 准备 / 取消准备
                onClicked: gameClient.setReady(!root.selfReady)
            }
            GiltButton {
                visible: gameClient.isOwner
                text: "开始游戏"
                // allReady 且满员才启用（4.5.4 开始按钮）
                enabled: gameClient.allReady
                         && gameClient.playerCount >= root.seatCount
                pixelSize: SgsTheme.font.button
                onClicked: gameClient.startGame()
            }
        }
    }

    // ---------------- 座位区 + 右栏 ----------------
    Item {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: titleBar.bottom
        anchors.bottom: actionBar.top
        anchors.margins: Layout.margin(root.width)
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.bottomMargin: SgsTheme.size("gapSm")

        // ★2026-11-16：座位区与右栏之间取 gapXl（24dp）——原 gapSm(4dp) 视觉上
        //   "没有间隙"（用户实测），行业标准双栏间距 16–24dp，取上限更透气。
        readonly property real colGap: SgsTheme.size("gapXl")

        // ---- 全员就绪 / 未准备警示横幅（互斥，4.5.4 + 6.3.2）----
        // 金：2 层半透明金矩形 opacity 呼吸；朱砂：N/M + 慢速呼吸。零 Glow/Blur。
        // ★高度走 6.3.2 公式 clamp(0.05·seatAreaH, 28, 40)；用 body.height 作
        //   seatAreaH 的**无环**近似（若反过来读 seatArea.height 会与
        //   seatArea.anchors.top=banner.bottom 构成绑定环，QML 会告警）。
        Item {
            id: banner
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Layout.pendingBannerH(body.height)

            // 金横幅（allReady）
            Rectangle {
                visible: root.showReadyBanner
                anchors.fill: parent
                radius: SgsTheme.radius.sm
                color: SgsTheme.color.bgControl
                opacity: 0.92
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.gold

                Text {
                    anchors.centerIn: parent
                    text: "全员就绪，房主可开始游戏"
                    color: SgsTheme.color.goldBright
                    // ★字号必须是 body：横幅高只有 clamp(0.05·H,28,40)，
                    //   原来用 font.title(26) 会被 28dp 的条直接切掉上下半边。
                    font.pixelSize: SgsTheme.font.body
                    font.bold: true
                }
                // 2 层半透明金矩形呼吸（3.7.4 白名单手段）
                Rectangle {
                    anchors.fill: parent
                    radius: parent.radius
                    color: SgsTheme.color.goldBright
                    SequentialAnimation on opacity {
                        running: root.showReadyBanner && !SgsTheme.reduceMotion
                        loops: Animation.Infinite
                        NumberAnimation { from: 0.05; to: 0.12; duration: 1100; easing.type: Easing.InOutSine }
                        NumberAnimation { from: 0.12; to: 0.05; duration: 1100; easing.type: Easing.InOutSine }
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: parent.radius
                    color: SgsTheme.color.goldBright
                    SequentialAnimation on opacity {
                        running: root.showReadyBanner && !SgsTheme.reduceMotion
                        loops: Animation.Infinite
                        NumberAnimation { from: 0.03; to: 0.08; duration: 1400; easing.type: Easing.InOutSine }
                        NumberAnimation { from: 0.08; to: 0.03; duration: 1400; easing.type: Easing.InOutSine }
                    }
                }
            }

            // 朱砂横幅（已入座 ≥2 且 !allReady）：「尚有 N 人未准备 · 剩余 M 秒…」
            Rectangle {
                visible: root.showPendingBanner
                anchors.fill: parent
                radius: SgsTheme.radius.sm
                color: SgsTheme.color.cinnabar
                opacity: 0.92
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.gold

                Text {
                    anchors.centerIn: parent
                    text: "尚有 " + root.unreadyCount + " 人未准备"
                          + (root.pendingMinSec > 0
                             ? " · 剩余 " + root.pendingMinSec + " 秒后将被请离房间" : "")
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                    font.bold: true
                    elide: Text.ElideRight
                    width: parent.width - SgsTheme.size("gapMd")
                    horizontalAlignment: Text.AlignHCenter
                }
                // 2 层半透明朱砂矩形慢速呼吸
                Rectangle {
                    anchors.fill: parent
                    radius: parent.radius
                    color: SgsTheme.color.cinnabar
                    SequentialAnimation on opacity {
                        running: root.showPendingBanner && !SgsTheme.reduceMotion
                        loops: Animation.Infinite
                        NumberAnimation { from: 0.04; to: 0.10; duration: 1600; easing.type: Easing.InOutSine }
                        NumberAnimation { from: 0.10; to: 0.04; duration: 1600; easing.type: Easing.InOutSine }
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: parent.radius
                    color: SgsTheme.color.cinnabar
                    SequentialAnimation on opacity {
                        running: root.showPendingBanner && !SgsTheme.reduceMotion
                        loops: Animation.Infinite
                        NumberAnimation { from: 0.02; to: 0.07; duration: 2000; easing.type: Easing.InOutSine }
                        NumberAnimation { from: 0.07; to: 0.02; duration: 2000; easing.type: Easing.InOutSine }
                    }
                }
            }
        }

        // ---- 6.3.2 房主未开局小字 / 防占座提示条 + GraceBar ----
        // ★整列挂在 banner.bottom 之下，与红色 PendingReadyBanner 不重叠。
        Column {
            id: noticeCol
            anchors.top: banner.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: SgsTheme.size("gapXs")
            spacing: SgsTheme.size("gapXs")

            // kind=owner：房主未开始，N 秒后自动处理（归零后服务端请离 + OwnerChanged）
            Text {
                visible: root.ownerHintSec > 0
                width: parent.width
                height: visible ? implicitHeight : 0
                text: "房主未开始，" + root.ownerHintSec + " 秒后自动处理"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
            }

            // AskLeave(8) / KickSuggest(9) 提示条；auto=true 由 GameClient 自动处置，
            // 不弹确认框、不显按钮（C-14），只给 Toast（见下方 Connections）。
            Rectangle {
                id: antiSquatBar
                visible: root.showAntiSquatBar
                width: parent.width
                height: visible ? Layout.pendingBannerH(body.height) : 0
                color: SgsTheme.color.cinnabar
                opacity: 0.92
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.gold

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.right: antiAction.left
                    anchors.rightMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    text: (root.antiSquatMode === 1
                           ? "请尽快离场，否则将被移出房间"
                           : "第 " + (root.antiSquatSeat + 1) + " 号位长时间未准备，可踢出")
                          + (root.graceSec > 0 ? " · 剩余 " + root.graceSec + " s" : "")
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                    elide: Text.ElideRight
                }

                GiltButton {
                    id: antiAction
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.antiSquatMode === 1 ? "立即离场" : "踢出"
                    pixelSize: SgsTheme.font.caption
                    danger: true
                    onClicked: {
                        var mode = root.antiSquatMode;
                        var seat = root.antiSquatSeat;
                        root.antiSquatMode = 0;
                        root.antiSquatSeat = -1;
                        if (mode === 1) gameClient.leaveRoom();
                        else if (seat >= 0) gameClient.kickPlayer(seat);
                    }
                }

                // GraceBar：与 PrepareDeadlineBar 读同一条 RoomTimerPush 的
                // kind=grace，按 remainingMs/totalMs 收缩；归零由服务端触发动作。
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: SgsTheme.dp(Layout.deadlineBarH(body.height))
                    color: SgsTheme.color.bgControl
                    Rectangle {
                        width: parent.width * root.graceRatio
                        height: parent.height
                        color: SgsTheme.color.goldBright
                        Behavior on width {
                            enabled: !SgsTheme.reduceMotion
                            NumberAnimation { duration: 200 }
                        }
                    }
                }
            }

            // 同 IP 提示（原在已删除的 RoomInfoBar 右段）：只在**座位级角标缺席**
            // （C-09 未达标）时出现，达标后逐座位渲染，本行自动收起（V6-20 不以降级态交付）。
            Text {
                visible: info.is_same_ip === true && !root.sameIpSeatMarked
                width: parent.width
                height: visible ? implicitHeight : 0
                text: "存在同 IP 玩家（仅提示，不作任何限制）"
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
            }

            // ---- 6.3.2 战报行（单行播报：XXX 已被请离 / 已离开 / 已接任房主）----
            Text {
                id: roomLogLine
                visible: root.roomLog.length > 0
                width: parent.width
                height: visible ? implicitHeight : 0
                text: root.roomLog
                color: SgsTheme.color.goldBright
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                // 文案变化给一次 200ms 淡入（reduceMotion 直接终态）
                opacity: visible ? 1.0 : 0.0
                Behavior on opacity {
                    enabled: !SgsTheme.reduceMotion
                    NumberAnimation { duration: 200 }
                }
            }
        }

        // 座位网格（cols/rows 按人数自适应，8 人正好 4×2）
        Item {
            id: seatArea
            anchors.top: noticeCol.bottom
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            width: parent.width - Layout.sideW(root.width) - body.colGap

            readonly property int cols: Layout.seatCols(root.seatCount)
            readonly property int rows: Layout.seatRows(root.seatCount)
            readonly property real gap: Layout.seatGap(root.width)
            readonly property real cellW: (width - (cols - 1) * gap) / cols
            readonly property real cellH: (height - (rows - 1) * gap) / rows

            Grid {
                anchors.centerIn: parent
                columns: seatArea.cols
                rowSpacing: seatArea.gap
                columnSpacing: seatArea.gap

                Repeater {
                    model: root.seatCount

                    delegate: SeatCard {
                        readonly property var p: gameClient.players.playerAt(index)
                        width: seatArea.cellW
                        height: seatArea.cellH
                        seatIndex: index
                        empty: !p || p.seat === undefined
                        player: p && p.seat !== undefined ? p : ({})
                        showKick: gameClient.isOwner && p && p.seat !== undefined && p.isSelf !== true
                        // ★6.3.2 kind=offline：掉线座位显「重连中 N s」+ 朱砂描边，
                        //   秒数来自同一条 RoomTimerPush，不在座位卡里另起 Timer。
                        offlineRemainingSec: (root.offlineSeat === index) ? root.offlineSec : 0
                        onKickRequested: gameClient.kickPlayer(index)
                        onProfileRequested: {
                            // ★非模态资料浮层（z=25 InfoCardLayer）：查询中加载态，
                            //   点卡外 / ESC 关闭；失败由 PlayerInfoCard 转 Toast
                            gameClient.queryProfile(Number(p.playerId));
                            AppUi.openInfoCard("PlayerInfoCard", {
                                nickname: String(p.nickname ? p.nickname : ""),
                                seat: index,
                                profile: ({}),
                                loading: true
                            });
                        }
                    }
                }
            }
        }

        // 右栏：房间配置 / 用将用牌 / 聊天（cfgH / packH / chatH 走 4.5.4 公式）
        Column {
            id: rightCol
            anchors.top: noticeCol.bottom
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: Layout.sideW(root.width)
            spacing: body.colGap

            readonly property var seg: Layout.rightColHeights(height, body.colGap)

            // 房间信息（**只读**）：房名/房号/模式·人数/房主/状态/座位/出牌/聊天/旁观/用将/用牌
            // ★2026-11-16 用户定稿：房主在**创建时**设房间参数，创建完后不可再改——
            //   原 cbPlayTime/chkChat/chkSpec/「应用配置」全部撤除，本卡纯只读；
            //   用将用牌不再单独成框（原 packCard/PackPanel 一并删除），并入本卡。
            //   ★高度按**内容**取（下限沿用 4.5.4 的 cfgH 公式），上限 0.62·右栏高。
            GiltFrame {
                id: infoCard
                width: parent.width
                height: Math.min(Math.max(rightCol.seg.cfg,
                                          infoCol.implicitHeight + infoCol.anchors.margins * 2
                                          + contentInset * 2),
                                 Math.max(rightCol.seg.cfg, rightCol.height * 0.62))
                clipContent: true

                Column {
                    id: infoCol
                    anchors.fill: parent
                    anchors.margins: SgsTheme.size("gapSm")
                    spacing: SgsTheme.size("gapXs")

                    // 房号复制：1×1 隐形输入框承载剪贴板写入（QtQuick 原生能力，零 C++）
                    TextInput {
                        id: clipHelper
                        width: 1; height: 1
                        opacity: 0
                    }

                    Item {
                        width: parent.width
                        height: infoTitle.implicitHeight
                        Text {
                            id: infoTitle
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: "房间信息"
                            color: SgsTheme.color.textGold
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: "只读"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }
                    Text {
                        width: parent.width
                        text: root.roomTitle
                        color: SgsTheme.color.gold
                        font.pixelSize: SgsTheme.font.body
                        font.bold: true
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                    Text {
                        width: parent.width
                        text: "房号　" + String(info.room_id ? info.room_id : "—") + "（点击复制）"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                var rid = String(info.room_id ? info.room_id : "");
                                if (rid.length === 0) return;
                                clipHelper.text = rid;
                                clipHelper.forceActiveFocus();
                                clipHelper.selectAll();
                                clipHelper.copy();
                                AppUi.toast("房号 " + rid + " 已复制");
                            }
                        }
                    }
                    Text {
                        width: parent.width
                        text: "模式　" + root.modeTitle + " · " + String(gameClient.playerCount)
                              + "/" + String(root.seatCount) + " 人"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                    }
                    Row {
                        width: parent.width
                        spacing: SgsTheme.size("gapXs")
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "房主"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: SgsTheme.font.caption * 1.6
                            height: width
                            radius: SgsTheme.radius.pill
                            color: SgsTheme.color.gold
                            Text {
                                anchors.centerIn: parent
                                text: "主"
                                color: SgsTheme.color.bgBase
                                // 3.8.1 字号红线：微型角标「caption − 2 与几何取小」，不乘系数
                                font.pixelSize: Math.min(SgsTheme.font.caption - 2,
                                                         Math.round(parent.width * 0.7))
                                font.bold: true
                            }
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth, infoCol.width * 0.55)
                            text: root.ownerNickname
                            color: SgsTheme.color.goldBright
                            font.pixelSize: SgsTheme.font.caption
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }
                    }
                    Text {
                        width: parent.width
                        text: "状态　" + root.roomStateText
                        color: root.roomStateText === "游戏中" ? SgsTheme.color.goldBright
                             : (root.roomStateText === "已锁定" ? SgsTheme.color.textDim
                                                                : SgsTheme.color.textGold)
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Text {
                        width: parent.width
                        text: "座位　" + String(root.seatCount) + "（锁定）　出牌时长 "
                              + String(info.play_time_sec ? info.play_time_sec : "—") + " 秒"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: "聊天　" + (info.allow_chat !== false ? "允许" : "禁止")
                              + "　旁观 " + (info.allow_spectate !== false ? "允许" : "禁止")
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Text {
                        width: parent.width
                        text: "用将　" + root.packHeroText
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: "用牌　" + root.packCardText
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                    }
                    // ★6.3.1 数据来源必须显式标注：本地镜像不得伪装成房间下发（V6-19）
                    Text {
                        width: parent.width
                        text: root.packFromServer
                              ? "数据源：服务端下发（S-12）"
                              : "本地规则基线，非房间下发"
                        color: SgsTheme.color.textGold
                        font.pixelSize: SgsTheme.font.caption
                        wrapMode: Text.WordWrap
                    }
                }
            }

            // ★2026-11-16：用将用牌已并入上方只读「房间信息」卡，独立的
            //   packCard 与点击展开的 PackPanel 一并删除（不再单独显示一个框）。

            // 聊天框（5.5 引言：复用 ChatListModel 与 5.5.3 频道口径，[房间|世界] 两 tab）
            GiltFrame {
                id: chatBox
                width: parent.width
                // 吃掉右栏剩余高度；下限 150 保证输入行不被压没（packCard 已并入信息卡）
                height: Math.max(150, rightCol.height - infoCard.height
                                      - rightCol.spacing)
                clipContent: true

                property int chanIndex: 0
                readonly property string roomChannel: "room:" + String(gameClient.roomId)
                readonly property bool hasRoomChannel: Number(gameClient.roomId) > 0
                // ★5.5.3：无框架房间时初始化即落世界 tab（与 GamePage 同口径），
                //   避免首帧停在空房间 tab、发送却回落 __world__ 的频道错位。
                onHasRoomChannelChanged: if (!hasRoomChannel) chanIndex = 1
                Component.onCompleted: if (!hasRoomChannel) chanIndex = 1
                // allow_chat=false → 输入行隐藏、列表只读可见（5.5.3 / F-16）；世界 tab 不受影响
                readonly property bool chatLocked: info.allow_chat === false
                readonly property bool inputVisible: !(chatLocked && chanIndex === 0)
                property var unread: [false, false]
                function markUnread(idx) {
                    if (idx === chanIndex) return;
                    var u = unread.slice(0);
                    u[idx] = true;
                    unread = u;
                }
                function channelNow() {
                    return (chanIndex === 0 && hasRoomChannel) ? roomChannel : "__world__";
                }

                Connections {
                    target: gameClient
                    function onChatReceived(m) {
                        if (!m || m.kind === undefined) return;
                        if (Number(m.kind) === 2) return;
                        var ch = String(m.channel);
                        var idx;
                        if (ch.indexOf("room:") === 0) idx = 0;
                        else if (ch === "__world__") idx = 1;
                        else idx = 1 - chatBox.chanIndex;
                        chatBox.markUnread(idx);
                    }
                }

                SgsTabBar {
                    id: chatTabs
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    tabs: ["房间", "世界"]
                    unread: chatBox.unread
                    currentIndex: chatBox.chanIndex
                    onActivated: {
                        if (index === 0 && !chatBox.hasRoomChannel) {
                            AppUi.toast("PVE 无房间频道，请用世界聊天");
                            chatBox.chanIndex = 1;
                            chatTabs.currentIndex = 1;
                            return;
                        }
                        chatBox.chanIndex = index;
                        var u = chatBox.unread.slice(0);
                        u[index] = false;
                        chatBox.unread = u;
                        roomChatList.positionViewAtEnd();
                    }
                }

                Text {
                    id: chatClosedHint
                    anchors.top: chatTabs.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: SgsTheme.size("gapXs")
                    anchors.rightMargin: SgsTheme.size("gapXs")
                    anchors.topMargin: SgsTheme.size("gapXs")
                    // ★5.5.3 只读提示独占一行（与 GamePage 同口径）：旧实现与消息列表
                    //   同锚 chatTabs.bottom，allow_chat=false 时提示压住列表首行。
                    height: visible ? implicitHeight + SgsTheme.size("gapXs") : 0
                    verticalAlignment: Text.AlignVCenter
                    visible: chatBox.chatLocked && chatBox.chanIndex === 0
                    text: "本房已关闭聊天"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                    horizontalAlignment: Text.AlignHCenter
                }

                ListView {
                    id: roomChatList
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: chatClosedHint.bottom
                    anchors.bottom: chatBox.inputVisible ? roomChatInput.top : parent.bottom
                    anchors.margins: SgsTheme.size("gapSm")
                    clip: true
                    spacing: 0
                    model: gameClient.chatMessages

                    delegate: Item {
                        width: roomChatList.width
                        readonly property bool isBattle: Number(kind) === 2
                        readonly property bool isRoom: String(channel).indexOf("room:") === 0
                        readonly property bool isWorld: String(channel) === "__world__"
                        readonly property bool passFilter: chatBox.chanIndex === 0
                                                           ? (isRoom || (!isRoom && !isWorld && !isBattle))
                                                           : (isWorld || (!isRoom && !isWorld && !isBattle))
                        height: (!isBattle && passFilter) ? (roomChatRow.implicitHeight + 2) : 0
                        visible: height > 0

                        Row {
                            id: roomChatRow
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: SgsTheme.size("gapXs")

                            Text {
                                id: roomChatTime
                                text: String(timeText)
                                color: SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
                            }
                            Text {
                                width: roomChatRow.width - roomChatTime.width - SgsTheme.size("gapXs")
                                text: system === true
                                      ? String(message)
                                      : ("[" + String(senderName) + "] " + String(message))
                                color: system === true ? SgsTheme.color.textGold : SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                                wrapMode: Text.WordWrap
                            }
                        }
                    }

                    onCountChanged: positionViewAtEnd()
                    Component.onCompleted: positionViewAtEnd()
                }

                Row {
                    id: roomChatInput
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: SgsTheme.size("gapSm")
                    spacing: SgsTheme.size("gapXs")
                    visible: chatBox.inputVisible

                    SgsTextField {
                        id: roomChatField
                        width: parent.width - roomChatSend.width - SgsTheme.size("gapXs")
                        placeholder: "说点什么…"
                        onAccepted: {
                            var t = String(text).replace(/^\s+|\s+$/g, "");
                            if (t.length === 0) return;
                            gameClient.sendChat(chatBox.channelNow(), t);
                            text = "";
                        }
                    }
                    GiltButton {
                        id: roomChatSend
                        text: "发送"
                        pixelSize: SgsTheme.font.caption
                        enabled: roomChatField.text.replace(/^\s+|\s+$/g, "").length > 0
                        onClicked: {
                            var t = String(roomChatField.text).replace(/^\s+|\s+$/g, "");
                            if (t.length === 0) return;
                            gameClient.sendChat(chatBox.channelNow(), t);
                            roomChatField.text = "";
                        }
                    }
                }
            }
        }
    }

    StatusBar {
        id: status
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }

    // ★2026-11-16：PackPanel（点击展开的只读用将用牌弹层）已随 packCard 删除——
    //   用将用牌只在右栏只读「房间信息」卡中显示，不再单独成框/成弹层。

    // ★2026-11-15 第三轮：删除「房间设置」齿轮及其 900ms 闪烁定位 Timer / Toast。
    //   ★2026-11-16：右栏改为只读信息卡后，房间配置的唯一来源就是建房参数；
    //   标题栏「设置」按钮打开的是 AppUi 设置子页（与大厅同一落点，真实导航）。
    //   删净后本页 **QML 侧零 Timer**：所有倒计时共享 GameClient（C++）唯一单调钟。
    // 离开房间（标题栏「返回」与防占座「立即离场」共用唯一实现）
    // ★6.3 F-11 / V6-6：等待房直接离开；对局中（inGame）会被判逃跑 → 必须二次确认。
    function requestLeave() {
        if (!gameClient.inGame) { gameClient.leaveRoom(); return; }
        AppUi.openDialog("Confirm", {
            title: "确认离开",
            text: "对局进行中，离开将判逃跑并影响战绩，确定要离开吗？",
            okText: "离开（判逃跑）",
            danger: true,
            onOk: function() { gameClient.leaveRoom(); }
        });
    }

    // ======================= 第 6 章 6.3 / 6.3.2 信号接线 =======================
    Connections {
        target: gameClient

        // AskLeave(8)：★2026-11-16 用户红线——防占位移出**恒自动离场**，
        // 绝不弹确认框、不显提示条（"倒计时满后踢出，直接踢出+给个提示就行"）。
        // GameClient 已无条件自动 leaveRoom()，这里只负责提示。
        function onAskLeaveReceived(seat, autoAction) {
            root.antiSquatSeat = seat;
            root.antiSquatMode = 1;
            root.antiSquatAuto = true;   // 恒自动：确认框/提示条一律不出现
            AppUi.toast("长时间未准备，已自动离开房间");
        }

        // KickSuggest(9)：auto=true 房主客户端已幂等回 0x104E（只踢一次）；
        // auto=false 给「踢出」快捷按钮，供房主手动处置。
        function onKickSuggestReceived(seat, autoAction) {
            root.antiSquatSeat = seat;
            root.antiSquatMode = 2;
            root.antiSquatAuto = autoAction;
            AppUi.toast(autoAction
                        ? "已自动请离第 " + (seat + 1) + " 号位"
                        : "第 " + (seat + 1) + " 号位长时间未准备，可踢出");
        }

        // roomEvent(int) 覆盖 0x1048 全集：此处只清三段式提示条，
        // ★不改 RoomInfoBar 任何字段（6.3.1 刷新纪律⑤）。
        // ConfigChanged(7) / PlayerReady(3) / SameIpMark(6) 的字段刷新由
        // roomInfoUpdated / playersUpdated 属性绑定自动完成，不重复处理。
        function onRoomEvent(evt) {
            root.lastEvtCode = Number(evt);
            if (evt === 10 || evt === 2 || evt === 4) {
                root.antiSquatMode = 0;
                root.antiSquatSeat = -1;
                root.antiSquatAuto = false;
            }
            // 2 / 4：座位已被 playersUpdated 删掉，此处做昵称 diff 并播战报行
            if (evt === 2 || evt === 4) root.refreshRoomLog();
            // OwnerChanged(5)：房主转移 → 战报行播报「谁接任房主」（6.3.2）。
            // 延到下一轮事件循环，保证 roomInfo.owner_seat 与 players 已更新完。
            if (evt === 5) {
                Qt.callLater(function() {
                    var s = Number(root.info.owner_seat !== undefined ? root.info.owner_seat : -1);
                    if (s < 0) return;
                    var p = gameClient.players.playerAt(s);
                    var nm = (p && p.nickname && p.nickname.length > 0)
                             ? String(p.nickname) : ("第 " + (s + 1) + " 号位");
                    root.pushRoomLog("第 " + (s + 1) + " 号位 " + nm + " 已接任房主");
                });
            }
        }

        // 6.3.2 战报行：座位表变化只维护基线，播报由 roomEvent(2/4) 触发
        function onPlayersUpdated() { root.mergeSeatCache(); }

        function onRoomDismissed() {
            root.antiSquatMode = 0;
            root.antiSquatSeat = -1;
            root.antiSquatAuto = false;
        }

        // V6-22：10002 越界必须显具体范围；其余码走 main.qml 的
        // onErrorOccurred → I18n 中文提示，不重复 Toast。
        function onRoomConfigUpdated(ok, code, reason) {
            if (ok || Number(code) !== 10002) return;
            var p = SgsModeUiPolicy.policy(root.modeId);
            var lo = Number(p.timeMin ? p.timeMin : 15);
            var hi = Number(p.timeMax ? p.timeMax : 90);
            AppUi.toast("出牌时长需在 " + lo + "–" + hi + " 秒内"
                        + (reason && String(reason).length > 0
                           ? "（" + String(reason) + "）" : ""));
        }
    }

    // 0x1040 注入后刷新模式中文名：C++ 内部读 modeInfo_ 不是 Q_PROPERTY，
    // 纯绑定不会自动重算，靠 modeInfoChanged 显式刷一次（V6-1）。
    Connections {
        target: SgsModeUiPolicy
        function onModeInfoChanged() {
            root.modeTitle = SgsModeUiPolicy.displayName(root.modeId);
        }
    }
}
