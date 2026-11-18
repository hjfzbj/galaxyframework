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
    Component.onCompleted: root.pve = (gameClient.sessionId > 0)
    readonly property int mySeat: gameClient.mySeat

    // ★#191 pending 链：先离会（服务端清 inRoom_ 等房间残留态），收到
    //   pveSessionEnded 后再做本地路由清理。立即清 resultVisible 会与
    //   inRoom_ 残留形成竞态窗口，闪现 PVE 不存在的房间等待页。
    property bool pendingLobby: false
    property bool pendingReplay: false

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
    function winnerTitle() {
        switch (root.winnerSide) {
        case 0: return "主公 · 忠臣 胜";
        case 1: return "反贼 胜";
        case 2: return "内奸 胜";
        case 3: return "平局";
        default: return "对局结束";
        }
    }

    function winnerColor() {
        switch (root.winnerSide) {
        case 0: return SgsTheme.color.roleLord;
        case 1: return SgsTheme.color.roleRebel;
        case 2: return SgsTheme.color.roleRenegade;
        default: return SgsTheme.color.textDim;
        }
    }

    function roleCn(role) {
        switch (Number(role)) {
        case 0: return "主公";
        case 1: return "忠臣";
        case 2: return "反贼";
        case 3: return "内奸";
        default: return "未知";
        }
    }

    function roleColor(role) {
        switch (Number(role)) {
        case 0: return SgsTheme.color.roleLord;
        case 1: return SgsTheme.color.roleLoyal;
        case 2: return SgsTheme.color.roleRebel;
        case 3: return SgsTheme.color.roleRenegade;
        default: return SgsTheme.color.roleUnknown;
        }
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
        height: Layout.lobbyH(root.height)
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

        ListView {
            id: seatList
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: winnerLabel.bottom
            anchors.bottom: bottomRow.top
            anchors.margins: SgsTheme.size("gapLg")
            clip: true
            spacing: SgsTheme.size("gapSm")
            model: root.rows

            delegate: Rectangle {
                readonly property bool isSelf: Number(modelData.seat) === root.mySeat
                width: ListView.view.width
                height: SgsTheme.font.title * 2.2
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
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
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
                    gameClient.setReady(true);
                }
            }
        }
    }
}
