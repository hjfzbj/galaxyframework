// qml/pages/ReplayPage.qml —— 回放页（UI 方案书 4.5.7）
//
// ★4.5.7 要求：复用 GamePage 的**全部组件**（座位环 / 手牌区 / 中央表演区），
//   区别只在「数据源为录像帧」与「顶部替换为回放控制条」。
//   本页因此**不重画一套四区**：直接承载 GamePage 实例，再用一层控制条覆盖菜单栏，
//   四区几何与层级完全不复制（避免第二套几何公式分叉）。
// ★回放**不显示 Ask 面板**（无应答方）：GamePage 的 Ask 浮层仅在 currentAsk 非空时出现，
//   回放态没有任何 AskPush，因此天然不显；此处额外用 replayAskShield 兜住误显。
// ★录像帧的解码 / 逐帧推进 / 倍速属第 12 章 12.1；本章只落「控制条 + 复用四区」骨架，
//   控制条按钮在数据源就绪前统一禁用（不给"点了没反应"的假入口）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    // 第 12 章接入录像帧后置 true；本期恒 false（只做骨架与视觉）
    readonly property bool replaySourceReady: false
    property bool playing: false
    property real speed: 1.0
    property int frameIndex: 0

    // ---- 底部承载：复用对局页四区（不复制几何）----
    Loader {
        id: gameHost
        anchors.fill: parent
        source: "GamePage.qml"
    }

    // ---- 回放不显示 Ask 面板：兜底遮挡（Ask 浮层 z=30，本层 z=35 但要透明不吃截图）----
    Item {
        id: replayAskShield
        anchors.fill: parent
        z: 35
        enabled: false          // 不吃鼠标：回放期间仍允许点座位查资料
        visible: false          // 本期无 Ask；第 12 章若出现误显则由上层功能补开关
    }

    // ---- 顶部：回放控制条（覆盖菜单栏位置，z=45）----
    Rectangle {
        id: controlBar
        z: 45
        x: 0
        y: 0
        width: root.width
        height: Layout.menuH(root.height)
        color: SgsTheme.color.bgBase2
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

        Row {
            anchors.left: parent.left
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapSm")

            GiltIconButton {
                size: Math.max(20, controlBar.height - SgsTheme.size("gapXs") * 2)
                iconId: "back"
                text: "返回"
                onClicked: {
                    AppUi.replayMode = false;
                    AppUi.selectedReplay = "";
                    AppUi.closeSubPage();
                }
            }
            // ★4.5.7：回放页只显示「选中的录像」，不自己扫目录（列表在 ReplaySelectDialog）
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(root.width * 0.22, SgsTheme.size("tooltipMaxWidth") * 1.3)
                elide: Text.ElideMiddle
                text: AppUi.selectedReplay.length > 0
                      ? String(AppUi.selectedReplay).substring(
                            String(AppUi.selectedReplay).lastIndexOf("/") + 1)
                      : "未选择录像"
                color: AppUi.selectedReplay.length > 0 ? SgsTheme.color.gold
                                                       : SgsTheme.color.semanticDanger
                font.pixelSize: SgsTheme.font.caption
            }
            GiltButton {
                text: root.playing ? "暂停" : "播放"
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady
                onClicked: root.playing = !root.playing
            }
            GiltButton {
                text: "单步"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady && !root.playing
                onClicked: root.frameIndex += 1
            }
            GiltButton {
                text: root.speed.toFixed(1) + "×"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: root.replaySourceReady
                onClicked: root.speed = (root.speed >= 4.0) ? 0.5 : root.speed * 2.0
            }
        }

        // 进度条 + 事件序号（12.1：按录像帧推进）
        Row {
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapLg")
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapSm")

            Rectangle {
                width: Math.min(root.width * 0.28, SgsTheme.size("tooltipMaxWidth") * 1.6)
                height: Math.max(2, Math.round(SgsTheme.size("barHeight") * 0.5))
                radius: height * 0.5
                color: SgsTheme.color.bgControl

                Rectangle {
                    // 进度填充：第 12 章按"当前帧 / 总帧数"计算宽度，本期恒 0（无数据源）
                    width: 0
                    height: parent.height
                    radius: parent.radius
                    color: SgsTheme.color.gold
                }
            }
            Text {
                text: "事件序号 " + String(root.frameIndex)
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
            Text {
                text: "第 12 章接入录像帧"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }
    }
}
