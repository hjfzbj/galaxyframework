// qml/pages/ModeLobbyPage.qml —— 模式大厅「三页签」（★2026-11-13 信息架构三次修订，用户定稿）
//
// ★本轮 7 项修订（用户实测反馈）：
//   ① 顶部不再与首页共用 TopBar，改**很窄的标题栏**：左侧滚动公告横幅，
//      右侧「设置」+「返回首页」（注意是回首页，不是退出登录）。→ panels/SgsTitleBar.qml
//   ② tab 控件**整体带边框**、水平占满屏幕宽度；tab 内容区**不再套外框**（行业标准）。
//   ③ 新增「无密码」筛选复选框（筛出未加密房间）；与「等待中」并列。
//   ④ 搜索框 + 搜索图标按钮 + 两个复选框 = **公共筛选区**，从 tab 内容里移出，
//      放在与 tab 标题**同一行**、相对 tab 右框线居右；人机 / 竞技场页签选中时整组隐藏。
//   ⑤ 「刷新 / 将池 / 快速加入 / 创建房间」统一放在 tab 控件**下方、控件之外**，整排居右。
//   ⑥ 世界聊天由右侧抽屉改为**聊天气泡图标**，放 tab 下方居左；点开**自下向上弹出**小聊天框，
//      右上角向下箭头收起 → 还原为图标。
//   ⑦ 页签选中仍写 AppUi.selectedModeId（唯一真源），房间/匹配页返回能停在当前页签。
//
// ★大厅页签由 AppUi.lobbyCategory 展开（SgsModeUiPolicy.modesOfCategory，按 order 排序），
//   每页签标题走 shortNameOf()。三页签：普通场（房间列表）/ 人机对战（设置+开战）/
//   竞技场（ArenaSoonPanel 占位，7.2 要求 GiltFrame 牌匾 + SealTag）。
// ★房间列表来自 roomList（框架 BlackBox 契约），**本地排序 / 筛选，不加协议、不改模型本身**。
// ★「旁观」服务端无席位链路（S-11）：做禁用态按钮 + 说明 Toast，不做点不动的假入口。
// ★返回只清 selectedModeId + lobbyCategory → 回首页，**不退出登录、不断开连接**。
// ★进页面只 refreshRoomList() 一次 + 手动刷新，无网络轮询 Timer。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../panels"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt
import "../js/i18n.js" as I18n
import "../js/route.js" as Route

Item {
    id: root

    property string keyword: ""
    property bool onlyWaiting: true
    property bool noPassword: false        // ★新增：筛出无密码房间
    property bool chatOpen: false
    // 本地排序用的原始行（由既有信号 roomListReceived(QVariantList) 取得，不改 gameClient.roomList）
    property var rawRows: []
    property int listRevision: 0
    // 精确查询结果（onRoomQueried 落地，供状态段显示）
    property var queryInfo: ({})
    property bool hasQuery: false

    // ★三页签状态：activeTabModeId 绑定 AppUi.selectedModeId（唯一真源）。
    property string activeTabModeId: AppUi.selectedModeId
    // 页签清单（由 lobbyCategory 展开；空 category 时退化为单模式）
    readonly property var tabModeIds: {
        var cat = AppUi.lobbyCategory;
        if (cat && cat.length > 0) {
            var ids = SgsModeUiPolicy.modesOfCategory(cat);
            if (ids.length > 0) return ids;
        }
        // 回落：单模式（独立大按钮进来的情况）
        return AppUi.selectedModeId.length > 0 ? [AppUi.selectedModeId] : [];
    }
    // 当前页签内容类型：room / pve / arena（由 policy 驱动，不写死 mode_id）
    readonly property string tabKind: {
        var mid = root.activeTabModeId;
        if (mid.length === 0) return "room";
        var pol = SgsModeUiPolicy.policy(mid) || ({});
        if (pol.placeholder) return "arena";
        if (SgsModeUiPolicy.exposes(mid, "roomName")) return "room";
        return "pve";
    }

    readonly property string modeName: {
        var cat = AppUi.lobbyCategory;
        if (cat && cat.length > 0) return cat;
        var p = SgsModeUiPolicy.policy(AppUi.selectedModeId);
        var t = p && p.title ? String(p.title) : "";
        return t.length > 0 ? t : "模式大厅";
    }

    Connections {
        target: gameClient
        // 6.1：原始行快照（真实客户端与本地桩在刷新时都会发出该信号）
        function onRoomListReceived(rooms) {
            root.rawRows = rooms || [];
            root.listRevision = root.listRevision + 1;
        }
        // 模型自身不变；仅推进本地修订号，触发排序结果重算
        function onRoomListUpdated() { root.listRevision = root.listRevision + 1; }

        // 6.1：精确查询回执 → 落到本地属性供状态段显示；失败给中文提示，不跳页
        function onRoomQueried(ok, code, info) {
            if (ok) {
                root.queryInfo = info || ({});
                root.hasQuery = true;
            } else {
                AppUi.toast("查询房间失败：" + I18n.errorText(Number(code), "", false));
            }
        }

        // ★2001 RoomNotFound：弹「是否创建房间？」并提供直达按钮（4.5.3 B / C-08 / V6-23）
        //   不静默、不轮询、不重试、不自动建房。
        // ★三类密码回执（WrongPassword / PasswordTooLong / RoomLocked）与其它入房失败：
        //   统一「加入房间失败：」中文前缀，码值不确定时 I18n.errorText 兜底，**不跳页**。
        function onErrorOccurred(code, msg) {
            var c = Number(code);
            if (c === 2001) {
                AppUi.openDialog("Confirm", {
                    title: "暂无可加入的房间",
                    text: "暂无可加入的房间，是否创建房间？",
                    okText: "建立房间",
                    cancelText: "取消",
                    onOk: function() {
                        if (!root.ensureNickname()) return;
                        // ★只传 modeId：人数 / 时长的初值一律由 CreateRoomDialog 走
                        //   `SgsModeUiPolicy.policy().defaults`（6.1.0 白名单）。
                        //   旧实现另传 seatCount 与 playTimeSec:600——对话框根本不读这两个
                        //   键（resetForm 只认 policy.defaults），属死参数；600 秒还超出
                        //   15–90 白名单区间，一旦将来真按 args 赋值就是越界配置。
                        AppUi.openDialog("CreateRoom", {
                            modeId: root.activeTabModeId
                        });
                    }
                });
                return;
            }
            var r = String(msg === undefined || msg === null ? "" : msg);
            var isRoomErr = (c >= 2001 && c <= 2016)
                            || r.indexOf("WrongPassword") >= 0
                            || r.indexOf("PasswordTooLong") >= 0
                            || r.indexOf("RoomLocked") >= 0;
            if (!isRoomErr) return;   // 非房间类错误交给 main.qml 全局提示，不误加前缀
            AppUi.toast("加入房间失败：" + root.joinFailDetail(c, msg));
        }
    }

    Component.onCompleted: gameClient.refreshRoomList()

    // ★4.5.2 门禁：未创建昵称前，建房 / 入房 / 匹配一律拦住
    function ensureNickname() {
        if (gameClient.myNickname.length > 0) return true;
        AppUi.toast(I18n.t("nickRequired", "请先创建昵称后再进行对局"));
        AppUi.openDialog("Nickname", { mode: "create", forced: true });
        return false;
    }

    // 三类密码回执：按框架码值 / 服务端 reason 名双路映射，其余用 I18n 兜底（不猜码值）
    function joinFailDetail(code, msg) {
        var c = Number(code);
        var r = String(msg === undefined || msg === null ? "" : msg);
        if (c === 2004 || r.indexOf("WrongPassword") >= 0) return "房间密码错误，请重新输入";
        if (c === 2014 || r.indexOf("PasswordTooLong") >= 0) return "房间密码过长（最多 32 字节）";
        if (c === 2003 || r.indexOf("RoomLocked") >= 0) return "房间已锁定，无法加入";
        return I18n.errorText(c, msg, false);
    }

    function flagText(v) { return (v === true || Number(v) === 1) ? "开" : "关"; }

    readonly property string queryStatusText: {
        var q = root.queryInfo;
        if (!root.hasQuery) return "精确查询：在右侧搜索框输入房间号后点搜索图标，结果在此显示";
        var playing = (Number(q.state) === 1 || q.in_game === true || Number(q.in_game) === 1);
        var seats = (q.seats && q.seats.length !== undefined)
                    ? q.seats.length : Number(q.seats ? q.seats : 0);
        return "查询结果 · " + (playing ? "游戏中" : "等待中")
             + " · 聊天" + root.flagText(q.allow_chat)
             + " · 旁观" + root.flagText(q.allow_spectate)
             + " · 座位 " + String(seats);
    }

    // ---- 本地排序（等待中优先，其次 room_id 升序；不新增协议、不改模型）----
    function waitingRank(r) {
        return (Number(r.state) === 1 || r.locked === true) ? 1 : 0;
    }
    function sortedRows() {
        var rev = root.listRevision;             // 显式依赖：模型刷新即重排
        var rows = root.rawRows.slice();
        rows.sort(function(a, b) {
            var d = root.waitingRank(a) - root.waitingRank(b);
            if (d !== 0) return d;
            return Number(a.room_id ? a.room_id : 0) - Number(b.room_id ? b.room_id : 0);
        });
        return rows;
    }

    function matchesKeyword(r) {
        var k = root.keyword;
        var l = String(r.label ? r.label : "");
        if (Fmt.roomTitle(l).indexOf(k) >= 0) return true;
        // ★2026-11-15：大类参与过滤时用 mode_ui.json 的**中文**名，
        //   不回退成框架 category 标识（`sanguosha_identity` 玩家不会输入，
        //   也不该出现在任何玩家可见位置）。
        var i = l.indexOf(";mode=");
        if (i < 0) return false;
        var cn = String(SgsModeUiPolicy.categoryOf(l.substring(i + 6)));
        return cn.length > 0 && cn !== "undefined" && cn.indexOf(k) >= 0;
    }

    // ★公共搜索：一个输入框 + 一枚搜索图标，按输入内容自动分流——
    //   纯数字 = 房间号精确查询（0x1064）；其它文本 = 房间名 / category 本地过滤。
    //   回车与点图标走同一函数，不会出现"两套行为"。
    function applySearch() {
        var s = String(search.text).replace(/^\s+|\s+$/g, "");
        if (s.length === 0) { root.keyword = ""; return; }
        if (/^[0-9]+$/.test(s)) {
            root.keyword = "";
            gameClient.queryRoom(parseInt(s, 10));
        } else {
            root.keyword = s;
        }
    }

    // ★筛选区宽度预算：1024×640 实测「等待中」被窗口右缘切掉半个字。
    //   根因是搜索框按比例取值、各段宽度叠加后超出 tab 右框线，而 tabShell 有 clip。
    //   现在按「tabHead 宽 − 页签占宽 − 固定段宽」反算搜索框宽度，整行恒在预算内。
    //   ★2026-11-13 第二轮：页签改为按文字取宽（不再等分拉伸），页签宽度成为常量，
    //     预算可以直接减掉它；间距也由 gapSm（4dp）放大到 gapLg（12dp），不再挤成一团。
    readonly property real filterGap: SgsTheme.size("gapLg")

    function filterSearchW() {
        var fixed = SgsTheme.size("badgeSize") * 1.5
                    + cbNoPwd.implicitWidth + cbWaiting.implicitWidth
                    + root.filterGap * 3;                 // 4 个控件 → 3 个间距
        var avail = tabHead.width - tabBar.width - root.filterGap * 2;
        return Math.max(SgsTheme.size("gapXl") * 4.5, Math.min(root.width * 0.22, avail - fixed));
    }

    InkScene {
        anchors.fill: parent
        seed: 9
        calligraphyText: root.modeName
    }

    // ======================= 顶部：窄标题栏（滚动横幅 + 设置 + 返回首页） =======================
    SgsTitleBar {
        id: bar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        viewportH: root.height
        marqueeText: gameClient.announcements && gameClient.announcements.length > 0
                     ? ("〈" + String(gameClient.announcements[0].title) + "〉｜"
                        + String(gameClient.announcements[0].content))
                     : "欢迎来到三国杀"
        onSettingsClicked: AppUi.openSubPage(Route.PAGES.settings)
        // ★返回首页 ≠ 退出登录：只清大厅两个 UI 本地态（4.5.3 B）
        onHomeClicked: {
            AppUi.lobbyCategory = "";
            AppUi.selectedModeId = "";
        }
        onMarqueeClicked: AppUi.openSubPage(Route.PAGES.announce)
    }

    // ======================= tab 控件：整体带边框、水平占满宽度 =======================
    Rectangle {
        id: tabShell
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: bar.bottom
        anchors.bottom: actionRow.top
        anchors.leftMargin: Layout.padX
        anchors.rightMargin: Layout.padX
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.bottomMargin: SgsTheme.size("gapSm")
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        opacity: 0.94
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim
        clip: true

        // ---- tab 标题行：左侧页签（等分铺满剩余宽度）+ 右侧公共筛选区 ----
        Item {
            id: tabHead
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Layout.tabHeadH(root.height)

            // 公共筛选区（搜索框 + 搜索图标 + 无密码 + 等待中）：
            // ★只在「普通场」页签出现；人机 / 竞技场隐藏（用户要求）。
            Row {
                id: filterRow
                visible: root.tabKind === "room"
                anchors.right: parent.right
                // ★2026-11-16 用户实测「搜索输入框边距完全不合理」：右内边距
                //   gapSm(4dp) 贴框线 → gapMd(12dp)，给控件呼吸空间（行业标准）。
                anchors.rightMargin: SgsTheme.size("gapMd")
                anchors.verticalCenter: parent.verticalCenter
                spacing: root.filterGap

                SgsTextField {
                    id: search
                    width: root.filterSearchW()
                    placeholder: "房间号 / 房间名"
                    onEdited: {
                        var s = String(text).replace(/^\s+|\s+$/g, "");
                        // 纯数字留给搜索图标的精确查询，不参与名称过滤
                        root.keyword = /^[0-9]+$/.test(s) ? "" : s;
                    }
                    onAccepted: root.applySearch()
                }
                GiltIconButton {
                    anchors.verticalCenter: parent.verticalCenter
                    size: SgsTheme.size("badgeSize") * 1.5
                    iconId: "search"
                    text: "搜索"
                    onClicked: root.applySearch()
                }
                SgsCheckBox {
                    id: cbNoPwd
                    anchors.verticalCenter: parent.verticalCenter
                    text: "无密码"
                    checked: root.noPassword
                    onToggled: root.noPassword = checked
                }
                SgsCheckBox {
                    id: cbWaiting
                    anchors.verticalCenter: parent.verticalCenter
                    text: "等待中"
                    checked: root.onlyWaiting
                    onToggled: root.onlyWaiting = checked
                }
            }

            // 页签：★2026-11-13 第二轮 —— **按文字取宽，不再等分拉伸**。
            //   旧版让页签等分 tabHead 剩余宽度，且宽度依赖 filterRow.x：
            //   切到人机 / 竞技场（筛选区隐藏）时页签宽度整排跳变，用户报「自动缩放标题宽度」。
            //   现在每个页签 = 文字宽 + 两侧内边距，宽度只与文案有关，切页签恒定。
            Row {
                id: tabBar
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                spacing: 0

                Repeater {
                    model: root.tabModeIds
                    delegate: Item {
                        id: tabBtn
                        readonly property string tabMid: String(modelData)
                        readonly property string tabLabel: SgsModeUiPolicy.shortNameOf(tabMid)
                        readonly property bool tabActive: root.activeTabModeId === tabMid
                        readonly property bool tabHovered: tabMouse.containsMouse
                        width: tabLabelText.implicitWidth + SgsTheme.size("gapXl") * 2
                        height: tabBar.height

                        // 底：选中 bgControl / hover 半透明（全站按钮都要有 hover 反馈）
                        Rectangle {
                            anchors.fill: parent
                            color: tabBtn.tabActive ? SgsTheme.color.bgControl
                                 : (tabBtn.tabHovered ? SgsTheme.color.goldDim : "transparent")
                            opacity: tabBtn.tabActive ? 1.0 : (tabBtn.tabHovered ? 0.22 : 0.0)
                            Behavior on opacity { NumberAnimation { duration: 120 } }
                        }
                        // 底部朱砂条：仅激活页签（行业标准：当前页签有明确下划线锚）
                        Rectangle {
                            visible: tabBtn.tabActive
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: Math.max(2, Math.round(SgsTheme.dp(3)))
                            color: SgsTheme.color.cinnabar
                        }
                        // 页签之间的细竖分隔
                        Rectangle {
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.margins: SgsTheme.size("gapSm")
                            visible: index < root.tabModeIds.length - 1
                            width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            color: SgsTheme.color.goldDim
                            opacity: 0.5
                        }
                        Text {
                            id: tabLabelText
                            anchors.centerIn: parent
                            text: tabBtn.tabLabel
                            color: (tabBtn.tabActive || tabBtn.tabHovered)
                                   ? SgsTheme.color.goldBright : SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.body
                            Behavior on color { ColorAnimation { duration: 120 } }
                        }
                        MouseArea {
                            id: tabMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            // ★切页签同步 AppUi.selectedModeId（唯一真源）：activeTabModeId 是对它的绑定。
                            //   旧版只改本地 activeTabModeId，AppUi.selectedModeId 恒停在首个场次
                            //   → ① 从人机对战匹配页「取消/返回」回大厅会跳回普通场页签；
                            //      ② CreateRoomDialog 的 modeId 回落、modeName 回落取到错误场次；
                            //      ③ 房间/建房白名单按错的场次判定。功能等价性回归锁（2026-11-12）。
                            onClicked: AppUi.selectedModeId = tabBtn.tabMid
                        }
                    }
                }
            }
        }

        // tab 标题与内容之间的分隔线
        Rectangle {
            id: tabDivider
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: tabHead.bottom
            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            color: SgsTheme.color.goldDim
        }

        // ================= 页签内容区（无外框，直接铺在 tab 控件里） =================

        // ---- 普通场：房间表 ----
        Item {
            id: roomPane
            visible: root.tabKind === "room"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: tabDivider.bottom
            anchors.bottom: parent.bottom

            // 表头：房号 / 房间名 / 模式 / 人数 / 状态 / 操作
            Rectangle {
                id: header
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: SgsTheme.font.caption * 2.4
                color: SgsTheme.color.bgControl
                opacity: 0.72

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    spacing: SgsTheme.size("gapSm")
                    Text { width: parent.width * 0.10; text: "房号"; color: SgsTheme.color.gold; font.pixelSize: SgsTheme.font.caption; anchors.verticalCenter: parent.verticalCenter }
                    Text { width: parent.width * 0.24; text: "房间名"; color: SgsTheme.color.gold; font.pixelSize: SgsTheme.font.caption; anchors.verticalCenter: parent.verticalCenter }
                    Text { width: parent.width * 0.12; text: "模式"; color: SgsTheme.color.gold; font.pixelSize: SgsTheme.font.caption; anchors.verticalCenter: parent.verticalCenter }
                    Text { width: parent.width * 0.10; text: "人数"; color: SgsTheme.color.gold; font.pixelSize: SgsTheme.font.caption; anchors.verticalCenter: parent.verticalCenter }
                    Text { width: parent.width * 0.14; text: "状态"; color: SgsTheme.color.gold; font.pixelSize: SgsTheme.font.caption; anchors.verticalCenter: parent.verticalCenter }
                    Text { width: parent.width * 0.20; text: "操作"; color: SgsTheme.color.gold; font.pixelSize: SgsTheme.font.caption; anchors.verticalCenter: parent.verticalCenter }
                }
            }

            ListView {
                id: rooms
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: header.bottom
                anchors.bottom: queryBand.top
                clip: true
                spacing: SgsTheme.size("gapXs")
                topMargin: SgsTheme.size("gapXs")
                bottomMargin: SgsTheme.size("gapXs")
                // ★本地排序后的 JS 数组模型（不改 gameClient.roomList 本身）
                model: root.sortedRows()

                delegate: Rectangle {
                    id: row
                    readonly property var r: modelData
                    // ★roomList 行键走 gcsdk 契约 snake_case（room_id / current_players / max_players）
                    readonly property bool full: Number(r.current_players) >= Number(r.max_players)
                    // ★6.1.2 #5 / V6-17：state=1 与 locked 是两种不同的不可加入原因，必须分列显示，
                    //   不能合并成「游戏中 / 已锁定」一句（否则用户无法判断能否等下一局）。
                    readonly property bool inGame: Number(r.state) === 1
                    readonly property bool lockedRow: r.locked === true
                    readonly property bool playing: inGame || lockedRow
                    readonly property bool joinable: !playing && !full
                    // ★新增「无密码」筛选：encrypted===true 的房间在勾选时隐藏
                    readonly property bool hidden: (root.onlyWaiting && playing)
                                                   || (root.noPassword && r.encrypted === true)
                                                   || (root.keyword.length > 0 && !root.matchesKeyword(r))
                    // 大类小字：只显中文，且与上面的模式名重复时不显。
                    //   `r.category` 是框架大类标识（如 `sanguosha_identity`），
                    //   直接贴出来会把内部标识泄漏给玩家；改由 mode_ui.json 的
                    //   category 反查中文，解不出就**不显**（不编造、不回退英文）。
                    readonly property string categoryText: {
                        var l = String(r.label ? r.label : "");
                        var k = l.indexOf(";mode=");
                        if (k < 0) return "";
                        var mid = l.substring(k + 6);
                        var cn = String(SgsModeUiPolicy.categoryOf(mid));
                        if (cn.length === 0 || cn === "undefined") return "";
                        return cn === String(SgsModeUiPolicy.displayName(mid)) ? "" : cn;
                    }
                    // 选中行 2dp gold.bright 金描边（4.5.3 B 房间列表浮层，单选）
                    readonly property bool selected: rooms.currentIndex === index
                    visible: !hidden
                    width: rooms.width
                    height: visible ? SgsTheme.font.body * 2.8 : 0
                    radius: SgsTheme.radius.sm
                    color: SgsTheme.color.bgControl
                    border.width: row.selected
                                  ? Math.max(2, Math.round(SgsTheme.size("borderThick")))
                                  : (rowMouse.containsMouse
                                     ? Math.max(1, Math.round(SgsTheme.size("borderThick")))
                                     : Math.max(1, Math.round(SgsTheme.size("borderThin"))))
                    border.color: (row.selected || rowMouse.containsMouse)
                                  ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                    // ★6.1.2 #5：单击房间行即「选中 + 加入」——加密房弹密码框，其余直接 joinRoom。
                    //   不可加入（游戏中 / 已锁定 / 满员）时只选中并给中文说明，不静默。
                    function activate() {
                        rooms.currentIndex = index;
                        if (row.playing) {
                            AppUi.toast(row.inGame ? "房间正在游戏中，无法加入"
                                                   : "房间已锁定，无法加入");
                            return;
                        }
                        if (row.full) { AppUi.toast("房间已满员，无法加入"); return; }
                        if (!root.ensureNickname()) return;
                        if (row.r.encrypted === true)
                            AppUi.openDialog("Password", { roomId: Number(row.r.room_id),
                                                           title: String(row.r.label) });
                        else gameClient.joinRoom(Number(row.r.room_id), "");
                    }

                    Row {
                        anchors.fill: parent
                        anchors.leftMargin: SgsTheme.size("gapSm")
                        spacing: SgsTheme.size("gapSm")

                        // 房号
                        Text {
                            width: parent.width * 0.10
                            anchors.verticalCenter: parent.verticalCenter
                            text: String(row.r.room_id ? row.r.room_id : "—")
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                            elide: Text.ElideRight
                        }

                        // 房间名 + 加密 / 锁定徽
                        Row {
                            width: parent.width * 0.24
                            spacing: SgsTheme.size("gapXs")
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width - lock.width
                                text: Fmt.roomTitle(String(row.r.label ? row.r.label : "房间"))
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                                elide: Text.ElideRight
                            }
                            // ★6.1.2 #5 / V6-17：加密房显**金锁徽**，锁定房显**朱砂锁徽**
                            //   （自绘圆徽 + 字形，零位图；不再用「密 / 锁」裸文字混排）
                            Rectangle {
                                id: lock
                                anchors.verticalCenter: parent.verticalCenter
                                visible: row.r.encrypted === true || row.lockedRow
                                width: Math.round(SgsTheme.font.caption * 1.5)
                                height: width
                                radius: width * 0.5
                                color: SgsTheme.color.bgPanel
                                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                                border.color: row.lockedRow ? SgsTheme.color.semanticDanger
                                                            : SgsTheme.color.gold
                                Text {
                                    anchors.centerIn: parent
                                    text: "锁"
                                    color: row.lockedRow ? SgsTheme.color.semanticDanger
                                                         : SgsTheme.color.gold
                                    // 3.8.1 字号红线：微型角标用「caption − 2 与几何取小」，
                                    // 不对令牌乘系数（旧写法 caption*0.85 = 11.9sp）
                                    font.pixelSize: Math.min(SgsTheme.font.caption - 2,
                                                             Math.round(lock.width * 0.7))
                                }
                            }
                        }

                        // 模式：继续解析 ";mode="；有 category 时附一行小字（无则不编造）
                        Column {
                            width: parent.width * 0.12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 0
                            Text {
                                width: parent.width
                                // ★6.1 / 6.3.1 同口径：`;mode=` 只作**内部契约子串**，
                                //   列表里必须显中文模式名（0x1040 display_name，
                                //   缺注入回落 mode_ui.json title）；解不出来才显「—」。
                                //   旧实现直接把 `identity_normal` 原文贴到「模式」列，
                                //   同一页的信息条与大页签却是中文，读起来像两套系统。
                                text: {
                                    var l = String(row.r.label ? row.r.label : "");
                                    var i = l.indexOf(";mode=");
                                    if (i < 0) return "—";
                                    var mid = l.substring(i + 6);
                                    var cn = String(SgsModeUiPolicy.displayName(mid));
                                    return cn.length > 0 ? cn : mid;
                                }
                                color: SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                visible: row.categoryText.length > 0
                                text: row.categoryText
                                color: SgsTheme.color.textGold
                                font.pixelSize: SgsTheme.font.caption
                                elide: Text.ElideRight
                            }
                        }

                        Text {
                            width: parent.width * 0.10
                            anchors.verticalCenter: parent.verticalCenter
                            text: String(row.r.current_players) + "/" + String(row.r.max_players)
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        // ★V6-17：三态分列——「等待中」朱砂 / 「游戏中」灰 / 「已锁定」灰
                        Text {
                            width: parent.width * 0.14
                            anchors.verticalCenter: parent.verticalCenter
                            text: row.inGame ? "游戏中" : (row.lockedRow ? "已锁定" : "等待中")
                            color: row.playing ? SgsTheme.color.semanticDisabled : SgsTheme.color.cinnabar
                            font.pixelSize: SgsTheme.font.caption
                        }

                        // 操作：加入 + 旁观（禁用态 + 说明 Toast）
                        //   ★第 13 章 EXP-07：旁观入口由**数据驱动**——仅当房间
                        //   allow_spectate=true 时显示；无该字段/为 false 时整枚隐藏
                        //   （真实服务端未下发 = 不显示，不编造入口）。
                        Row {
                            id: opRow
                            width: parent.width * 0.20
                            height: parent.height
                            spacing: SgsTheme.size("gapXs")
                            readonly property bool canSpectate: row.r.allow_spectate === true

                            GiltButton {
                                width: opRow.canSpectate
                                       ? (opRow.width - opRow.spacing) / 2 : opRow.width
                                height: Math.min(opRow.height, SgsTheme.font.body * 2)
                                anchors.verticalCenter: parent.verticalCenter
                                text: "加入"
                                pixelSize: SgsTheme.font.caption
                                enabled: row.joinable
                                onClicked: row.activate()
                            }

                            // S-11：旁观席位链路待服务端补齐 → 按钮显示时为禁用态，点击给中文说明
                            Item {
                                visible: opRow.canSpectate
                                width: visible ? (opRow.width - opRow.spacing) / 2 : 0
                                height: Math.min(opRow.height, SgsTheme.font.body * 2)
                                anchors.verticalCenter: parent.verticalCenter

                                GiltButton {
                                    anchors.fill: parent
                                    text: "旁观"
                                    primary: false
                                    pixelSize: SgsTheme.font.caption
                                    enabled: false
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.ArrowCursor
                                    onClicked: AppUi.toast("旁观入口待服务端补齐（S-11）")
                                }
                            }
                        }
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        // 留出右侧操作列（加入 / 旁观），避免整行点击抢走按钮命中区
                        anchors.rightMargin: opRow.width + SgsTheme.size("gapSm")
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        // ★6.1.2 #5 / 4.5.3 B：单击房间行 = 选中 + 加入（加密房弹密码框）
                        onClicked: row.activate()
                    }
                }
            }

            // 无房间时的引导（不编造房间）
            Text {
                visible: root.sortedRows().length === 0
                anchors.centerIn: parent
                text: "暂无房间，点下方「刷新」或「创建房间」"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.body
            }

            // 状态段：精确查询结果（state / in_game / allow_chat / allow_spectate / seats）
            Rectangle {
                id: queryBand
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: SgsTheme.font.caption * 2
                color: SgsTheme.color.bgControl
                opacity: 0.6

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.queryStatusText
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                    elide: Text.ElideRight
                }
            }
        }

        // ---- 人机对战：配置摘要 + 开始 + 设置（内容区无外框）----
        // ★7.1 一键路径收进页签：点「开始对战」才 createPveSessionWithConfig。
        Item {
            id: pvePanel
            visible: root.tabKind === "pve"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: tabDivider.bottom
            anchors.bottom: parent.bottom

            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width - SgsTheme.size("gapLg") * 2,
                                Layout.lobbyW(root.width) * 0.7)
                spacing: SgsTheme.size("gapMd")

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: "人机对战"
                    color: SgsTheme.color.goldBright
                    font.pixelSize: SgsTheme.font.title
                }

                // 当前配置摘要（保存后立即刷新）
                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: "当前配置：" + AppUi.pveConfigSummary()
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                    wrapMode: Text.WordWrap
                }

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: "与 AI 对战，单机会话、无需建房\n可在设置中调整人数 / 时长 / 卡牌包 / 禁将 / 点将"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                    wrapMode: Text.WordWrap
                    lineHeight: 1.4
                }

                Item { width: 1; height: SgsTheme.size("gapSm") }

                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: SgsTheme.size("gapMd")

                    GiltButton {
                        text: "开始对战"
                        onClicked: {
                            if (!root.ensureNickname()) return;
                            AppUi.matchKind = "pve";
                            gameClient.createPveSessionWithConfig(AppUi.pveConfig());
                            AppUi.matching = true;
                        }
                    }
                    GiltButton {
                        text: "对战设置"
                        primary: false
                        onClicked: AppUi.openDialog("PveSetup", ({}))
                    }
                }
            }
        }

        // ---- 竞技场：ArenaSoonPanel 占位（7.2 要求同一套 GiltFrame 牌匾 + SealTag）----
        // ★这张 GiltFrame 是**占位主视觉卡**（与 MatchPage comingSoon 同构图），
        //   不是 tab 内容区外框；tab 内容区本身仍然无外框。
        Item {
            id: arenaPanel
            visible: root.tabKind === "arena"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: tabDivider.bottom
            anchors.bottom: parent.bottom

            GiltFrame {
                anchors.centerIn: parent
                width: Layout.matchPanelW(root.width)
                height: Math.min(Layout.matchPanelH(root.height),
                                 parent.height - SgsTheme.size("gapLg") * 2)
                clipContent: true

                PlaqueTitle {
                    id: arenaTitle
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    text: "竞技场"
                }
                // 7.2：牌匾右下朱砂「筹备中」印章（与 MatchPage comingSoon 同一摆法）
                SealTag {
                    text: "筹备中"
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: SgsTheme.size("gapLg")
                }
                Item {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: arenaTitle.bottom
                    anchors.bottom: parent.bottom
                    ArenaSoonPanel {
                        anchors.fill: parent
                        showBackButton: false   // 页签内嵌，无需「返回大厅」
                    }
                }
            }
        }
    }

    // ======================= tab 下方操作行（控件之外） =======================
    // ★用户定稿：左侧聊天气泡图标；右侧「刷新 / 将池 / 快速加入 / 创建房间」按顺序居右。
    // ★外层必须是 Item 而不是 Row：Row 里的子项禁止用 anchors.right / horizontalCenter
    //   （Qt 会报「Cannot specify left, right, horizontalCenter... for items inside Row」
    //   并让整行不工作）。左右两组各用自己的锚。
    Item {
        id: actionRow
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: status.top
        anchors.leftMargin: Layout.padX
        anchors.rightMargin: Layout.padX
        anchors.bottomMargin: SgsTheme.size("gapSm")
        height: Layout.tabHeadH(root.height)

        // 左侧：世界聊天（行业标准气泡图标）→ 展开为自下向上弹出的小聊天框
        GiltIconButton {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            size: parent.height
            iconId: "chat"
            text: root.chatOpen ? "收起世界聊天" : "世界聊天"
            selected: root.chatOpen
            onClicked: root.chatOpen = !root.chatOpen
        }

        // 右侧：四个入口按用户指定顺序居右
        Row {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapSm")

            GiltButton {
                text: "刷新"
                primary: false
                pixelSize: SgsTheme.font.caption
                height: actionRow.height - SgsTheme.size("gapXs")
                // ★房间列表专属入口：人机 / 竞技场页签下没有可刷新的列表，不放假按钮
                visible: root.tabKind === "room"
                onClicked: gameClient.refreshRoomList()
            }
            // ★只读 PackPanel（4.5.3 B「将池」），数据源与降级口径见 6.3.1：
            //   0x1040 ModeInfo 尚未下发 hero_packs/card_packs（S-12 / C-10），
            //   故显式标注「本地规则基线」，不把本地镜像伪装成服务端下发值。
            GiltButton {
                text: "将池"
                primary: false
                pixelSize: SgsTheme.font.caption
                height: actionRow.height - SgsTheme.size("gapXs")
                onClicked: AppUi.openDialog("PackPanel", {
                    heroPacks: "标准武将",
                    cardPacks: "标准牌 + 标准EX",
                    sourceText: "本地规则基线，非服务端下发（S-12 前降级）"
                })
            }
            GiltButton {
                text: "快速加入"
                primary: false
                pixelSize: SgsTheme.font.caption
                height: actionRow.height - SgsTheme.size("gapXs")
                visible: root.tabKind === "room"
                sfxKind: "enterRoom"      // ★10.5 B5 快速加入
                onClicked: {
                    if (!root.ensureNickname()) return;
                    // C-08：框架 category 精确匹配，禁止传 label 或空串。
                    // ★第 13 章 EXP-08：category 由 mode_ui.json 声明（不写死字面量）；
                    //   未配置时禁用该入口并提示，不猜 tribe。
                    var cat = SgsModeUiPolicy.roomCategoryOf(root.activeTabModeId);
                    if (cat.length === 0) { AppUi.toast("当前模式暂不支持快速加入"); return; }
                    gameClient.quickJoin(cat)
                }
            }
            GiltButton {
                text: "创建房间"
                pixelSize: SgsTheme.font.caption
                height: actionRow.height - SgsTheme.size("gapXs")
                visible: root.tabKind === "room"
                sfxKind: "enterRoom"      // ★10.5 B5 建房（弹配置框即"要进房"的起点）
                onClicked: {
                    if (!root.ensureNickname()) return;
                    AppUi.openDialog("CreateRoom", {
                        modeId: root.activeTabModeId,
                        seatCount: Number(gameClient.roomInfo.seat_count ? gameClient.roomInfo.seat_count : 8),
                        playTimeSec: 600
                    })
                }
            }
        }
    }

    // ======================= 世界聊天：自下向上弹出的小面板 =======================
    // ★用户定稿：不做右侧大抽屉，改为 tab 下方图标 + 小弹窗，右上角向下箭头收起。
    //   几何走 Layout.chatPopupW/H（刻意不大，不压房间列表）。
    //   ★上滑只用 opacity + Translate 的**闭合态常量偏移**：展开态 translate 恒 0，
    //     窗口 resize 时不会把重绑定当动画播（吸取 SgsDrawer 的 Behavior-on-binding 教训）。
    Item {
        id: chatPopup
        z: 20
        visible: root.chatOpen
        x: Layout.padX
        anchors.bottom: actionRow.top
        anchors.bottomMargin: SgsTheme.size("gapSm")
        width: Layout.chatPopupW(root.width)
        height: Layout.chatPopupH(root.height)
        opacity: root.chatOpen ? 1.0 : 0.0

        transform: Translate {
            y: root.chatOpen ? 0 : chatPopup.height
            Behavior on y { NumberAnimation { duration: SgsTheme.anim.switchAnim } }
        }
        Behavior on opacity {
            NumberAnimation { duration: SgsTheme.anim.switchAnim }
        }

        Rectangle {
            anchors.fill: parent
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.bgPanel
            opacity: 0.98
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.gold

            // 标题 + 收起（向下箭头）
            Item {
                id: chatHead
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: SgsTheme.font.body * 2.2

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    text: "世界聊天"
                    color: SgsTheme.color.gold
                    font.pixelSize: SgsTheme.font.body
                }

                GiltIconButton {
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.size("gapXs")
                    anchors.verticalCenter: parent.verticalCenter
                    size: parent.height - SgsTheme.size("gapXs")
                    iconId: "collapse"
                    text: "收起聊天"
                    onClicked: root.chatOpen = false
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    color: SgsTheme.color.goldDim
                }
            }

            ListView {
                id: worldChatList
                anchors.top: chatHead.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: worldChatInput.top
                anchors.margins: SgsTheme.size("gapSm")
                clip: true
                spacing: 0
                // ★世界频道 __world__（5.5.3 权威频道串）；BattleLog 不进聊天框
                model: gameClient.chatMessages

                delegate: Item {
                    width: worldChatList.width
                    readonly property bool isBattle: Number(kind) === 2
                    readonly property bool isWorld: String(channel) === "__world__"
                    height: (!isBattle && isWorld) ? (worldChatRow.implicitHeight + 2) : 0
                    visible: height > 0

                    Row {
                        id: worldChatRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: SgsTheme.size("gapXs")

                        Text {
                            id: worldChatTime
                            text: String(timeText)
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: worldChatRow.width - worldChatTime.width - SgsTheme.size("gapXs")
                            text: system === true
                                  ? String(message)
                                  : ("[" + String(senderName) + "] " + String(message))
                            color: system === true ? SgsTheme.color.goldDim : SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.caption
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                onCountChanged: positionViewAtEnd()
                Component.onCompleted: positionViewAtEnd()
            }

            Row {
                id: worldChatInput
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: SgsTheme.size("gapSm")
                spacing: SgsTheme.size("gapXs")

                SgsTextField {
                    id: worldChatField
                    width: parent.width - worldChatSend.width - SgsTheme.size("gapXs")
                    placeholder: "说点什么…"
                    onAccepted: {
                        var t = String(text).replace(/^\s+|\s+$/g, "");
                        if (t.length === 0) return;
                        gameClient.sendChat("__world__", t);
                        text = "";
                    }
                }
                GiltButton {
                    id: worldChatSend
                    text: "发送"
                    pixelSize: SgsTheme.font.caption
                    height: worldChatField.height
                    enabled: worldChatField.text.replace(/^\s+|\s+$/g, "").length > 0
                    onClicked: {
                        var t = String(worldChatField.text).replace(/^\s+|\s+$/g, "");
                        if (t.length === 0) return;
                        gameClient.sendChat("__world__", t);
                        worldChatField.text = "";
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
}
