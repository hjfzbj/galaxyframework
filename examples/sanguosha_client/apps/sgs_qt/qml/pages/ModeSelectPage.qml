// qml/pages/ModeSelectPage.qml —— 登录后首页（★信息架构二次修订 2026-11-13 用户定稿）
//
// ★本次布局：取消顶层 TopBar 横排标题栏；**大类大按钮移到画面中央**，
//   **所有功能按钮竖排贴右**（SgsSideAction 玉牌列），音量并入「设置 → 音频」。
//   公告滚动横幅由底部移到**顶部**，去掉红色背景印章，改小喇叭 + 金色「公告」+ 滚动正文。
//   左上玩家资料卡保留但重做（圆形头像徽 + 昵称 / 积分 + 朱砂竖签）。
// ★数据驱动不变：catList 由 0x1040 modes[] 按 category 归并，禁止硬编码模式。
// ★昵称门禁（4.5.2）：等 0x1002 本人资料回执后判定，无昵称强制弹创建框。
// ★进首页只拉一次 getModeInfo() + refreshAnnouncements()，无轮询 Timer。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../panels"
import "../js/layout.js" as Layout
import "../js/i18n.js" as I18n
import "../js/route.js" as Route

Item {
    id: root

    property var modes: []
    property var announcements: []
    property bool announceUnread: false

    // ★S10 昵称早判修复：等 0x1002 本人资料回执后再判定（不早判）
    property bool nickGateDone: false
    function nickGateCheck() {
        if (root.nickGateDone || !gameClient.selfProfileLoaded) return;
        root.nickGateDone = true;
        if (gameClient.myNickname.length === 0)
            AppUi.openDialog("Nickname", { mode: "create", forced: true });
    }

    Connections {
        target: gameClient
        function onSelfProfileLoadedChanged() { root.nickGateCheck(); }
        function onModeInfoReceived(ok, code, list) { if (ok) root.modes = list; }
        function onAnnouncementsUpdated() { root.announcements = gameClient.announcements; }
        function onAnnouncementChanged(revision, enabledCount) {
            root.announceUnread = true;
            AppUi.toast("公告已更新");
        }
    }

    Component.onCompleted: {
        gameClient.getModeInfo();
        gameClient.refreshAnnouncements();
        root.nickGateCheck();
    }

    // ★4.5.2 门禁：未创建昵称前，建房 / 入房 / 匹配一律拦住
    function ensureNickname() {
        if (gameClient.myNickname.length > 0) return true;
        AppUi.toast(I18n.t("nickRequired", "请先创建昵称后再进行对局"));
        AppUi.openDialog("Nickname", { mode: "create", forced: true });
        return false;
    }

    readonly property var catList: SgsModeUiPolicy.categories()

    function enterCategory(cat) {
        if (!cat) return;
        if (!root.ensureNickname()) return;
        var ids = cat.modeIds || [];
        if (ids.length === 0) return;
        AppUi.lobbyCategory = String(cat.name || "");
        AppUi.selectedModeId = String(ids[0]);
    }

    // ★右侧功能列：纯数据模型 + runAction(id) 显式分发（JS 数组作 Repeater 模型
    //   会丢函数成员，2026-11-12 实测「点了没反应」）。
    // ★2026-11-13 第二轮用户定稿：「退出登录」从首页移除，账号相关操作**只留设置页
    //   「账号安全」一处**（改密 / 切换服务器 / 退出登录同组），首页不再重复入口。
    readonly property var sideActions: [
        { id: "replay",   iconId: "replay",   label: "对局录像", hint: "回放已保存的对局" },
        { id: "announce", iconId: "announce", label: "公告",     hint: "最新活动与更新" },
        { id: "rank",     iconId: "rank",     label: "排行榜",   hint: "全服积分名次" },
        { id: "settings", iconId: "settings", label: "设置",     hint: "画面 / 音频 / 账号" }
    ]

    function runAction(id) {
        if (id === "replay") {
            // 4.5.7：先选录像文件，再进回放页
            AppUi.openDialog("ReplaySelect", {});
        } else if (id === "announce") {
            root.announceUnread = false;
            AppUi.openSubPage(Route.PAGES.announce);
        } else if (id === "rank") {
            AppUi.openSubPage(Route.PAGES.rank);
        } else if (id === "settings") {
            AppUi.openSubPage(Route.PAGES.settings);
        }
    }

    // ★横幅只来自服务端主动推送（0x1023）；公告页/公告按钮才是 0x1020 主动拉取
    readonly property string marqueeText: gameClient.bannerText

    InkScene {
        anchors.fill: parent
        seed: 5
        calligraphyText: "选择一个模式"
    }

    // ======================= 顶部一行：玩家资料卡（左）+ 滚动公告横幅（右） =======================
    // ★2026-11-13 第二轮用户定稿：横幅**不再独占一行**，改贴在玩家资料卡右侧、
    //   同一行、居顶排布；横幅无外边框（flat），右界吃满到页面安全边距。
    Item {
        id: topRow
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: Layout.padX
        anchors.rightMargin: Layout.padX
        anchors.topMargin: Layout.padY
        height: Layout.profileBadgeH(root.height)

    // ======================= 玩家资料卡（圆形头像徽 + 朱砂竖签） =======================
    Item {
        id: profileCard
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Layout.profileCardW(root.width)

        Rectangle {
            anchors.fill: parent
            radius: SgsTheme.radius.md
            color: SgsTheme.color.bgPanel
            opacity: 0.88
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim
        }
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            width: SgsTheme.size("gapXs")
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.cinnabar
        }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: SgsTheme.size("gapMd")
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapSm")
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapMd")

            // 圆形头像徽（零位图：金环 + 暗棕剪影）
            Item {
                width: profileCard.height * 0.70
                height: width
                Rectangle {
                    anchors.fill: parent
                    radius: width * 0.5
                    color: SgsTheme.color.bgControl
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
                    border.color: SgsTheme.color.gold
                }
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: parent.height * 0.20
                    width: parent.width * 0.28
                    height: width
                    radius: width * 0.5
                    color: SgsTheme.color.inkSilhouette
                }
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: parent.height * 0.18
                    width: parent.width * 0.54
                    height: parent.height * 0.28
                    radius: width * 0.5
                    color: SgsTheme.color.inkSilhouette
                }
                // 未设昵称红点
                Rectangle {
                    visible: gameClient.myNickname.length === 0
                    anchors.right: parent.right
                    anchors.top: parent.top
                    width: SgsTheme.size("gapSm") * 1.4
                    height: width
                    radius: width * 0.5
                    color: SgsTheme.color.semanticDanger
                }
            }

            Column {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 0
                Text {
                    text: gameClient.myNickname.length > 0 ? gameClient.myNickname : "未设置昵称"
                    color: gameClient.myNickname.length > 0 ? SgsTheme.color.goldBright
                                                            : SgsTheme.color.semanticDanger
                    font.pixelSize: SgsTheme.font.body
                    elide: Text.ElideRight
                }
                Text {
                    text: "积分 " + String(gameClient.myScore)
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                }
                Text {
                    text: "点击管理资料 ›"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
            }
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                if (gameClient.myNickname.length === 0)
                    AppUi.openDialog("Nickname", { mode: "create" });
                else
                    AppUi.openSubPage(Route.PAGES.profile);
            }
        }
    }

        // 右侧：滚动公告横幅（与资料卡同一行、居顶；无外边框）
        // ★「居顶」按字面落地：横幅顶边贴 topRow 顶边，而不是与资料卡垂直居中——
        //   资料卡是 72–100dp 的立体块，居中会让横幅看起来「挂在卡片腰上」。
        SgsMarqueeBar {
            id: marqueeBar
            anchors.left: profileCard.right
            anchors.leftMargin: SgsTheme.size("gapMd")
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapXs")
            height: Math.min(Layout.marqueeH, topRow.height)
            flat: true
            text: root.marqueeText
            seq: gameClient.bannerSeq
            repeatCount: gameClient.bannerRepeat > 0
                         ? gameClient.bannerRepeat : SgsTheme.announce.bannerRepeat
            speedPxS: gameClient.bannerSpeed > 0
                      ? gameClient.bannerSpeed : SgsTheme.anim.marqueeSpeed
            unread: root.announceUnread
            onClicked: {
                root.announceUnread = false;
                AppUi.openSubPage(Route.PAGES.announce);
            }
        }
    }

    // ======================= 画面中央：大类大按钮 =======================
    Column {
        id: catColumn
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        spacing: Layout.catBtnGap(root.height)

        Repeater {
            model: root.catList
            delegate: Item {
                id: btnRoot
                width: Layout.catBtnW(root.width)
                height: Layout.catBtnH(root.height)

                readonly property var cat: modelData
                readonly property string catName: String(cat.name || "")
                readonly property bool hovered: btnMouse.containsMouse

                Item {
                    anchors.fill: parent
                    transform: Translate {
                        y: (btnRoot.hovered && !btnMouse.pressed) ? -SgsTheme.dp(3) : 0
                        Behavior on y { NumberAnimation { duration: 120 } }
                    }

                    GiltFrame {
                        anchors.fill: parent
                        outerColor: btnRoot.hovered ? SgsTheme.color.goldBright : SgsTheme.color.gold

                        InkScene {
                            anchors.fill: parent
                            seed: index % 5
                            showMountains: true
                            showCalligraphy: false
                        }

                        Column {
                            anchors.centerIn: parent
                            spacing: SgsTheme.size("gapXs")
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: btnRoot.catName
                                color: SgsTheme.color.goldBright
                                font.pixelSize: SgsTheme.font.title
                            }
                            Text {
                                visible: (btnRoot.cat.modeIds || []).length > 1
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: {
                                    var n = (btnRoot.cat.modeIds || []).length;
                                    return n > 1 ? (n + " 个场次") : "";
                                }
                                color: SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
                            }
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        radius: SgsTheme.radius.sm
                        color: "transparent"
                        border.width: Math.max(1, Math.round(SgsTheme.dp(2)))
                        border.color: SgsTheme.color.goldBright
                        opacity: btnRoot.hovered ? 1.0 : 0.7
                        Behavior on opacity { NumberAnimation { duration: 120 } }
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: SgsTheme.radius.sm
                        color: SgsTheme.color.overlayDark
                        opacity: btnMouse.pressed ? 0.08 : 0.0
                    }
                }

                MouseArea {
                    id: btnMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.enterCategory(btnRoot.cat)
                }

                focus: index === 0
                Keys.onReturnPressed: root.enterCategory(btnRoot.cat)
                Keys.onSpacePressed: root.enterCategory(btnRoot.cat)
            }
        }
    }

    // 未收到模式列表：引导而不是空白
    GiltFrame {
        visible: root.catList.length === 0
        width: Layout.catBtnW(root.width) * 1.6
        height: Layout.catBtnH(root.height) * 2
        x: (root.width - width) / 2
        anchors.verticalCenter: parent.verticalCenter
        Text {
            anchors.centerIn: parent
            width: parent.width
            text: "正在获取模式列表…（0x1040）\n若长时间为空，请检查服务端是否可达"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.body
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }
    }

    // ======================= 右侧竖排功能列（贴右、垂直居中） =======================
    Column {
        id: sideColumn
        anchors.right: parent.right
        anchors.rightMargin: Layout.padX
        anchors.verticalCenter: parent.verticalCenter
        spacing: Layout.sideActionGap(root.height)

        Repeater {
            model: root.sideActions
            delegate: SgsSideAction {
                iconId: String(modelData.iconId)
                label: String(modelData.label)
                hint: String(modelData.hint)
                viewportW: root.width
                viewportH: root.height
                onClicked: root.runAction(String(modelData.id))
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
