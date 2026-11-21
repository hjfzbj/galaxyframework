// qml/pages/ResultPage.qml —— 结算页（UI 方案书 4.5.6）
//
// ★底部按钮**按模式二分支且不可复用**（4.5.6）：
//   普通场 / 竞技场 → 「返回房间并准备」；PVE → 「再来一局」+「返回大厅」（无"返回房间"）。
//   分支依据是 gameClient.sessionId（PVE 有会话、无框架房间）。
// ★积分一律从 results[] 里**自己那一行**取，不用任何 score_delta_myself 兼容字段（4.5.6）。
// ★身份此时全部亮明，按 role 显示中文名（0 主公 / 1 忠臣 / 2 反贼 / 3 内奸）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt

Item {
    id: root

    readonly property var result: AppUi.lastResult ? AppUi.lastResult : ({})
    readonly property var rows: result.results ? result.results : []
    readonly property int winnerSide: AppUi.resultWinnerSide >= 0
                                      ? AppUi.resultWinnerSide
                                      : (result.winner_side !== undefined ? Number(result.winner_side) : -1)
    // ★#191（2026-11-16）：pve 为**进页快照**（非实时绑定）——离会响应会清
    //   gameClient.sessionId，实时绑定会让「返回大厅」等待期按钮从 PVE 分支
    //   翻成普通场「返回房间并准备」。
    property bool pve: false
    Component.onCompleted: root.pve =
        (typeof startupResultDemo !== "undefined" && String(startupResultDemo) === "pve")
        || (gameClient.sessionId > 0)
    // ★11.1 取证：`--result-demo` 注入假数据时本人座位钉到 0，用于核对“自己那一行高亮”。
    readonly property int mySeat: (typeof startupResultDemo !== "undefined"
                                   && String(startupResultDemo).length > 0)
                                  ? 0 : gameClient.mySeat

    // ★#191 pending 链：先离会（服务端清 inRoom_ 等房间残留态），收到
    //   pveSessionEnded 后再做本地路由清理。立即清 resultVisible 会与
    //   inRoom_ 残留形成竞态窗口，闪现 PVE 不存在的房间等待页。
    property bool pendingLobby: false
    property bool pendingReplay: false
    // ★11.1「明细入口可展开逐座位明细」：默认展开，允许收起只看胜负与阵营。
    property bool detailOpen: true

    // 回大厅「人机对战」页签（7.1.3 / V7-4b 同口径：保留 selectedModeId，不回首页）
    function goLobby() {
        AppUi.resetPveExitState();
    }

    // 「再来一局」：复用同配置重建会话。旧会话未回收时必须先离会——
    // 直接 create 会被服务端 10022「already in a pve session」拒绝。
    function replayAgain() {
        AppUi.matchKind = "pve";
        if (gameClient.sessionId > 0) {
            root.pendingReplay = true;
            gameClient.leavePveSession();
            return;
        }
        AppUi.resultVisible = false;
        // F-45 PVE 分支：复用同一份配置再次建会话，同样经 MatchPage、无房间步骤
        // ★7.1.2：必须带上包类/禁将/点将——否则「再来一局」会悄悄丢掉用户设置
        gameClient.createPveSessionWithConfig(AppUi.pveConfig());
        AppUi.matching = true;
    }

    Connections {
        target: gameClient
        function onPveSessionEnded() {
            if (root.pendingReplay) {
                root.pendingReplay = false;
                root.replayAgain();      // 此刻 sessionId 已清，走直接重建分支
            } else if (root.pendingLobby) {
                root.pendingLobby = false;
                root.goLobby();
            }
        }
    }

    // winner_side：0 主忠 / 1 反贼 / 2 内奸 / 3 平局 / 255 未结束（sgs_game.proto 权威注释）
    // ★13.1「新增结算维度」：只加一行表项，不写死四种胜负。
    readonly property var _winnerTable: ({
        0: { title: "主公 · 忠臣 胜", color: SgsTheme.color.roleLord },
        1: { title: "反贼 胜", color: SgsTheme.color.roleRebel },
        2: { title: "内奸 胜", color: SgsTheme.color.roleRenegade },
        3: { title: "平局", color: SgsTheme.color.textDim }
    })
    readonly property var _winnerUnknown: ({ title: "对局结束", color: SgsTheme.color.textDim })
    function winnerEntry() {
        return _winnerTable[root.winnerSide] !== undefined
               ? _winnerTable[root.winnerSide] : _winnerUnknown;
    }
    function winnerTitle() {
        return winnerEntry().title;
    }
    function winnerColor() {
        return winnerEntry().color;
    }

    // ★13.1「新增身份」：只加一行表项，不写死主/忠/反/内四色。
    readonly property var _roleTable: ({
        0: { name: "主公", color: SgsTheme.color.roleLord },
        1: { name: "忠臣", color: SgsTheme.color.roleLoyal },
        2: { name: "反贼", color: SgsTheme.color.roleRebel },
        3: { name: "内奸", color: SgsTheme.color.roleRenegade }
    })
    readonly property var _roleUnknown: ({ name: "未知", color: SgsTheme.color.roleUnknown })
    function roleEntry(role) {
        return _roleTable[Number(role)] !== undefined
               ? _roleTable[Number(role)] : _roleUnknown;
    }
    function roleCn(role) {
        return roleEntry(role).name;
    }
    function roleColor(role) {
        return roleEntry(role).color;
    }

    function rowNickname(row) {
        var p = gameClient.players.playerAt(Number(row.seat));
        if (p && p.nickname) return String(p.nickname);
        return (Number(row.seat) + 1) + " 号位";
    }

    function deltaText(d) {
        var v = Number(d);
        if (v > 0) return "+" + v;
        return String(v);
    }

    InkScene {
        anchors.fill: parent
        seed: 41
        calligraphyText: root.winnerTitle()
    }

    // ---------------- 中部：胜利阵营标题 + 逐座位卡片 ----------------
    GiltFrame {
        id: panel
        anchors.centerIn: parent
        width: Layout.lobbyW(root.width) * 0.86
        // ★11.1：面板高度按「标题 + 胜方 + 明细行 + 按钮」的实际内容反推，
        //   至少不低于大厅面板基线，最高不越出视口。原实现用固定 lobbyH，
        //   5 人局时第 5 行会被底部按钮压掉（2026-11-18 截图复核发现）。
        readonly property real contentH:
            title.height + winnerLabel.height + detailToggle.height + bottomRow.height
            + SgsTheme.size("gapXl") * 2
            + (root.detailOpen
               ? root.rows.length * (SgsTheme.font.title * 2.2 + SgsTheme.size("gapSm"))
               : 0)
        height: Math.min(root.height - SgsTheme.size("gapLg") * 2,
                         Math.max(Layout.lobbyH(root.height), contentH))
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            text: "结算"
        }

        Text {
            id: winnerLabel
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: title.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            text: root.winnerTitle()
            color: root.winnerColor()
            font.pixelSize: SgsTheme.font.huge
        }

        // ★11.1 明细入口：可展开 / 收起逐座位明细
        GiltButton {
            id: detailToggle
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: winnerLabel.bottom
            anchors.topMargin: SgsTheme.size("gapXs")
            text: root.detailOpen ? "收起明细" : "查看明细"
            primary: false
            pixelSize: SgsTheme.font.caption
            onClicked: root.detailOpen = !root.detailOpen
        }

        ListView {
            id: seatList
            visible: root.detailOpen
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: detailToggle.bottom
            anchors.bottom: bottomRow.top
            anchors.margins: SgsTheme.size("gapLg")
            clip: true
            spacing: SgsTheme.size("gapSm")
            model: root.rows

            delegate: Rectangle {
                readonly property bool isSelf: Number(modelData.seat) === root.mySeat
                // ★11.1 取证锚点：L2 用 --dump-geometry 量"逐座位行数 / 积分列数"
                objectName: "sgs.result.row"
                width: ListView.view.width
                // ★11.1：行高随可用高度收缩，保证 5 人局一屏显示全部座位；
                //   超过可用高度（如 8 人局 + 1024×640）保底 34px 并允许滚动 + 提示。
                readonly property real fitRowH:
                    (ListView.view.height
                     - ListView.view.spacing * Math.max(0, ListView.view.count - 1))
                    / Math.max(1, ListView.view.count)
                height: Math.max(34, Math.min(SgsTheme.font.title * 2.2, fitRowH))
                radius: SgsTheme.radius.sm
                color: isSelf ? SgsTheme.color.bgControl : SgsTheme.color.bgPanel
                border.width: Math.max(1, Math.round(
                    isSelf ? SgsTheme.size("borderThick") : SgsTheme.size("borderThin")))
                border.color: isSelf ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: SgsTheme.size("gapMd")
                    anchors.rightMargin: SgsTheme.size("gapMd")
                    spacing: SgsTheme.size("gapMd")

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.10
                        text: (Number(modelData.seat) + 1) + " 号位"
                        color: SgsTheme.color.gold
                        font.pixelSize: SgsTheme.font.body
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.28
                        elide: Text.ElideRight
                        text: root.rowNickname(modelData)
                        color: isSelf ? SgsTheme.color.goldBright : SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.body
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.14
                        text: root.roleCn(modelData.role)
                        color: root.roleColor(modelData.role)
                        font.pixelSize: SgsTheme.font.body
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.14
                        text: modelData.fled === true ? "逃跑" : "存活"
                        color: modelData.fled === true ? SgsTheme.color.semanticDanger
                                                       : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                    // ★11.1：积分仅普通场 / 竞技场显示，PVE 不显示积分
                    Text {
                        objectName: "sgs.result.score"
                        anchors.verticalCenter: parent.verticalCenter
                        visible: !root.pve
                        text: "积分 " + root.deltaText(modelData.score_delta)
                        color: Number(modelData.score_delta) > 0 ? SgsTheme.color.semanticSuccess
                              : (Number(modelData.score_delta) < 0 ? SgsTheme.color.semanticDanger
                                                                   : SgsTheme.color.textDim)
                        font.pixelSize: SgsTheme.font.numeric
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: seatList.count === 0
                text: "未收到座位结算数据（results 为空）"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.body
            }
        }

        // ★11.1：8 人局在 1024×640 下无法一屏放下时，明确提示可滚动，
        //   避免用户误以为"少显示了座位"（行业标准做法，不引入 Controls 滚动条）。
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: seatList.bottom
            anchors.topMargin: SgsTheme.size("gapXs")
            visible: root.detailOpen && seatList.contentHeight > seatList.height
            text: "滚动查看全部座位"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }

        // ---------------- 底部按钮：两分支不可复用 ----------------
        Row {
            id: bottomRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.size("gapLg")
            spacing: SgsTheme.size("gapLg")

            // PVE 分支：「再来一局」+「返回大厅」，**无"返回房间"**
            GiltButton {
                visible: root.pve
                text: "再来一局"
                onClicked: root.replayAgain()
            }
            GiltButton {
                visible: root.pve
                text: "返回大厅"
                primary: false
                onClicked: {
                    if (gameClient.sessionId > 0) {
                        // ★#191：等服务端离会完成（inRoom_ 等残留态已清）再路由，
                        //   避免竞态窗口落 PVE 不存在的房间等待页
                        root.pendingLobby = true;
                        gameClient.leavePveSession();
                    } else {
                        root.goLobby();
                    }
                }
            }

            // 普通场 / 竞技场分支：「返回房间并准备」
            GiltButton {
                visible: !root.pve
                text: "返回房间并准备"
                onClicked: {
                    AppUi.resultVisible = false;
                    // ★11.2 / F-45：框架 endGame 已重置就绪态，这里直接回 PREPARING 并准备，
                    //   等房主 startGame()；给一条 Toast 让用户知道"已准备、在等房主"。
                    gameClient.setReady(true);
                    AppUi.toast("已准备，等待房主开局");
                }
            }
        }
    }
}
