// qml/pages/ReplayPage.qml —— 回放页（UI 方案书 4.5.7 / 第 12 章 F-49）
//
// ★4.5.7：复用 GamePage 的**全部组件**（座位环 / 手牌区 / 中央表演区），
//   区别只在「数据源为录像帧」与「顶部替换为回放控制条」。
//   本页因此**不重画一套四区**：直接承载 GamePage 实例，再用一层控制条覆盖菜单栏。
// ★第 12 章：帧源由 GameClient 的回放 API 提供（openReplay/replayStep/replaySeekTurn…），
//   回放不联网、不重新结算；每帧 state_fp 由 C++ 侧对拍，失配即中止并在此显示错误条。
// ★回放**不显示 Ask 面板**：M8-20 要求 AppUi.replayMode 为 true；GamePage 据此
//   隐藏身份推测/操作入口。回放帧中也没有 AskPush，故 Ask 浮层天然不出现。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    readonly property bool replaySourceReady: gameClient.replayActive
    readonly property int frameIndex: gameClient.replayFrameIndex
    readonly property int frameCount: gameClient.replayFrameCount
    readonly property var turns: gameClient.replayTurns
    readonly property var speedSteps: [0.5, 1.0, 2.0, 4.0, 8.0]

    // ★11.2「回放中结束」：帧源播完后显示「回放结束」浮层。
    //   `--replay-ended` 是本章取证口（只改"先看哪一态"，不写业务状态）。
    property bool ended: false
    // ★第 10 章 M10-11 诊断：--replay-autoplay 时只自动播一次（2× 速度）
    property bool autoPlayed: false
    function maybeAutoPlay() {
        if (typeof startupReplayAutoplay !== "boolean" || !startupReplayAutoplay) return;
        if (root.autoPlayed || !gameClient.replayActive) return;
        if (gameClient.replayFinished) return;
        root.autoPlayed = true;
        gameClient.replaySetSpeed(2.0);
        gameClient.replayPlay();
    }
    function finishReplay() {
        root.ended = true;
    }
    function currentTurnIndex() {
        var t = root.turns;
        var idx = -1;
        for (var i = 0; i < t.length; ++i) {
            if (root.frameIndex >= Number(t[i].frame)) idx = i;
        }
        return idx;
    }
    function seekAdjacentTurn(delta) {
        var i = root.currentTurnIndex() + delta;
        if (i >= 0 && i < root.turns.length) gameClient.replaySeekTurn(i);
    }
    function baseName(p) {
        var s = String(p);
        var i = Math.max(s.lastIndexOf("/"), s.lastIndexOf("\\"));
        return i >= 0 ? s.substring(i + 1) : s;
    }
    function cycleSpeed() {
        var i = root.speedSteps.indexOf(Number(gameClient.replaySpeed));
        if (i < 0) i = 1;
        gameClient.replaySetSpeed(root.speedSteps[(i + 1) % root.speedSteps.length]);
    }
    function exportJson() {
        var p = gameClient.exportReplayJson("");
        if (p.length > 0) AppUi.toast("战报已导出：" + p);
        else AppUi.toast("导出失败：" + gameClient.replayError);
    }
    function leaveReplay() {
        gameClient.closeReplay();
        AppUi.replayMode = false;
        AppUi.selectedReplay = "";
        AppUi.closeSubPage();
    }

    Component.onCompleted: {
        // ★M8-20：回放模式必须置 true（不显示身份推测 / Ask 操作）
        AppUi.replayMode = true;
        if (typeof startupReplayEnded === "boolean") root.ended = startupReplayEnded;

        // 启动入口：--replay <file> 优先，其次录像列表选中的路径。
        var want = "";
        if (typeof startupReplayFile === "string" && startupReplayFile.length > 0)
            want = startupReplayFile;
        else if (AppUi.selectedReplay.length > 0)
            want = AppUi.selectedReplay;
        if (want.length > 0) {
            AppUi.selectedReplay = want;
            if (!gameClient.replayActive || gameClient.replayFile !== want)
                gameClient.openReplay(want);
        }
        Qt.callLater(root.maybeAutoPlay);
    }

    // 播完 → 结束浮层（帧源自然结束，或用户已在最后一帧）
    Connections {
        target: gameClient
        function onReplayFinishedChanged() {
            if (gameClient.replayFinished) root.finishReplay();
        }
        function onReplayActiveChanged() { root.maybeAutoPlay(); }
    }

    // ---- 底部承载：复用对局页四区（不复制几何）----
    Loader {
        id: gameHost
        anchors.fill: parent
        source: "GamePage.qml"
        // ★只有成功打开录像才显示对局四区：错误态（版本/CRC/空录像）不得展示
        //   GamePage 的演示座位，否则会被误读成"这局就是这样"。
        visible: root.replaySourceReady
    }

    // ---- 回放不显示 Ask：兜底遮挡（正常路径下 Ask 浮层本就无数据源）----
    Item {
        id: replayAskShield
        anchors.fill: parent
        z: 35
        enabled: false
        visible: false
    }

    // ---- 顶部：回放控制条（覆盖菜单栏位置，z=45）----
    Rectangle {
        id: controlBar
        objectName: "sgs.replayBar"
        z: 45
        x: 0
        y: 0
        width: root.width
        height: Math.round(Layout.menuH(root.height) * 1.72)
        color: SgsTheme.color.bgPanel
        opacity: 0.97

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            color: SgsTheme.color.gold
        }

        // 吃掉下层菜单栏的点击（4.5.7「顶部替换」而不是叠加）
        MouseArea { anchors.fill: parent }

        // ---- 第一行：文件 + 播放控制 ----
        Row {
            id: row1
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            anchors.topMargin: SgsTheme.size("gapXs")
            height: (controlBar.height - SgsTheme.size("gapSm")) * 0.48
            spacing: SgsTheme.size("gapSm")

            GiltIconButton {
                anchors.verticalCenter: parent.verticalCenter
                size: SgsTheme.size("iconBtn")
                iconId: "back"
                text: "返回"
                onClicked: root.leaveReplay()
            }
            GiltButton {
                objectName: "sgs.replay.open"
                anchors.verticalCenter: parent.verticalCenter
                text: "打开"
                primary: false
                pixelSize: SgsTheme.font.caption
                onClicked: AppUi.openDialog("ReplaySelect", {})
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(root.width * 0.20, SgsTheme.size("tooltipMaxWidth") * 1.2)
                elide: Text.ElideMiddle
                text: gameClient.replayFile.length > 0
                      ? root.baseName(gameClient.replayFile)
                      : "未选择录像"
                color: gameClient.replayFile.length > 0 ? SgsTheme.color.gold
                                                       : SgsTheme.color.semanticDanger
                font.pixelSize: SgsTheme.font.caption
            }
            GiltButton {
                objectName: "sgs.replay.playPause"
                anchors.verticalCenter: parent.verticalCenter
                text: gameClient.replayPlaying ? "暂停" : "播放"
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady
                onClicked: {
                    if (gameClient.replayPlaying) gameClient.replayPause();
                    else gameClient.replayPlay();
                }
            }
            GiltButton {
                objectName: "sgs.replay.step"
                anchors.verticalCenter: parent.verticalCenter
                text: "单步"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady && !gameClient.replayPlaying
                onClicked: gameClient.replayStep(1)
            }
            GiltButton {
                objectName: "sgs.replay.speed"
                anchors.verticalCenter: parent.verticalCenter
                text: Number(gameClient.replaySpeed).toFixed(1) + "×"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady
                onClicked: root.cycleSpeed()
            }

            Item { width: SgsTheme.size("gapMd"); height: 1 }

            GiltButton {
                objectName: "sgs.replay.export"
                anchors.verticalCenter: parent.verticalCenter
                text: "导出战报"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady
                onClicked: root.exportJson()
            }
        }

        // ---- 第二行：回合跳转 + 进度 + 帧号 ----
        Row {
            id: row2
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: row1.bottom
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            anchors.bottomMargin: SgsTheme.size("gapXs")
            height: controlBar.height - row1.height - SgsTheme.size("gapXs") * 2
            spacing: SgsTheme.size("gapSm")

            GiltButton {
                objectName: "sgs.replay.prevTurn"
                anchors.verticalCenter: parent.verticalCenter
                text: "上一回合"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady && root.currentTurnIndex() >= 0
                onClicked: root.seekAdjacentTurn(-1)
            }
            GiltButton {
                objectName: "sgs.replay.nextTurn"
                anchors.verticalCenter: parent.verticalCenter
                text: "下一回合"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady
                        && root.currentTurnIndex() + 1 < root.turns.length
                onClicked: root.seekAdjacentTurn(1)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: root.turns.length > 0
                      ? ("回合 " + (root.currentTurnIndex() + 1) + " / " + root.turns.length)
                      : "回合 —"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }

            Rectangle {
                id: progressBack
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(root.width * 0.30, SgsTheme.size("tooltipMaxWidth") * 1.6)
                height: Math.max(2, Math.round(SgsTheme.size("barHeight") * 0.5))
                radius: height * 0.5
                color: SgsTheme.color.bgControl

                Rectangle {
                    objectName: "sgs.replay.progressFill"
                    width: root.frameCount > 0
                           ? progressBack.width * Math.min(1.0, (root.frameIndex + 1) / root.frameCount)
                           : 0
                    height: parent.height
                    radius: parent.radius
                    color: SgsTheme.color.gold
                }

                // ★12.2 / 播放器行业标准：进度条可拖动定位（复用 replaySeekFrame，
                //   不新增 C++ API；拖动与回合跳转走同一条 seek 路径，状态必然一致）。
                MouseArea {
                    objectName: "sgs.replay.progressSeek"
                    anchors.fill: parent
                    anchors.topMargin: -SgsTheme.size("gapXs")
                    anchors.bottomMargin: -SgsTheme.size("gapXs")
                    enabled: root.replaySourceReady && root.frameCount > 0
                    cursorShape: Qt.PointingHandCursor
                    function seekAt(px) {
                        if (root.frameCount <= 0) return;
                        var ratio = Math.max(0, Math.min(1, px / width));
                        gameClient.replaySeekFrame(
                            Math.round(ratio * (root.frameCount - 1)));
                    }
                    onPressed: {
                        root.ended = false;
                        seekAt(mouseX);
                    }
                    // ★松手时以最终位置为准：seek 是同步重放，拖动过程中逐像素 seek
                    //   会造成多次全量重放；按下 + 松开各一次，交互与性能都符合播放器习惯。
                    onReleased: seekAt(mouseX)
                }
            }
            Text {
                objectName: "sgs.replay.frameLabel"
                anchors.verticalCenter: parent.verticalCenter
                text: "帧 " + (root.frameIndex + 1) + " / " + root.frameCount
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }

            Item { width: SgsTheme.size("gapMd"); height: 1 }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: gameClient.replaySpeed.toFixed(1) + "×　仅本人视角"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }
    }

    // ---- 错误条（版本门禁 / CRC / 帧失配 / 空录像）----
    Rectangle {
        id: errorBar
        objectName: "sgs.replay.error"
        z: 47
        visible: gameClient.replayError.length > 0
        anchors.top: controlBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: errText.implicitHeight + SgsTheme.size("gapSm") * 2
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
        border.color: SgsTheme.color.semanticDanger

        Text {
            id: errText
            anchors.fill: parent
            anchors.margins: SgsTheme.size("gapSm")
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.WordWrap
            text: gameClient.replayError
            color: SgsTheme.color.semanticDanger
            font.pixelSize: SgsTheme.font.caption
        }
    }

    // ---- 11.2 回放结束：标题「回放结束」+「查看战报」打开录像列表 ----
    Rectangle {
        id: endOverlay
        objectName: "sgs.replayEnded"
        anchors.fill: parent
        z: 46
        visible: root.ended && gameClient.replayError.length === 0
        color: SgsTheme.color.overlayMask
        MouseArea { anchors.fill: parent }

        GiltFrame {
            id: endFrame
            anchors.centerIn: parent
            width: Math.min(parent.width - SgsTheme.size("gapXl") * 4,
                            Math.max(SgsTheme.size("tooltipMaxWidth"),
                                     endCol.implicitWidth + SgsTheme.size("gapXl") * 2))
            height: endCol.implicitHeight + SgsTheme.size("gapXl") * 2

            Column {
                id: endCol
                anchors.centerIn: parent
                spacing: SgsTheme.size("gapLg")

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "回放结束"
                    color: SgsTheme.color.gold
                    font.pixelSize: SgsTheme.font.title
                }
                GiltButton {
                    objectName: "sgs.replayEnded.viewLog"
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "查看战报"
                    onClicked: {
                        root.ended = false;
                        AppUi.openDialog("ReplaySelect", {});
                    }
                }
                GiltButton {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "重看"
                    primary: false
                    onClicked: {
                        root.ended = false;
                        gameClient.replaySeekFrame(0);
                        gameClient.replayPlay();
                    }
                }
            }
        }
    }
}
