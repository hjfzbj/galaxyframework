// qml/components/PlayTimerBar.qml —— 中央区全局出牌计时概览条（8.1.1 / 8.6.1）
//
// ★与 Ask 浮层 CountdownBar、座位 SeatTimerBar **同源不重复计时**：时间源只有
//   currentAsk.timeout_ms（本人）/ askState.timeoutMs（他人）/ askTimeMsDefault（兜底）。
//   本组件只读注入的 totalMs / remainingMs，自己不起 Timer（8.2.4 E 表）。
// ★非本人回合隐藏并改显「等待 X 号位操作」；<25% 转 danger（朱砂）。
// ★条高恒 6dp（8.1.1 定值）；宿主需给容器留出文字位（GamePage 给 18dp），
//   故 track 只贴容器顶边、不 anchors.fill，否则条会跟着容器一起被拉高。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property int totalMs: 0
    property int remainingMs: 0
    property bool active: false
    property string waitingText: ""
    property bool reduceMotion: false

    readonly property real ratio: root.totalMs > 0
                                  ? Math.max(0.0, Math.min(1.0, root.remainingMs / root.totalMs))
                                  : 1.0
    readonly property bool urgent: root.active && root.ratio < 0.25
    readonly property bool showBar: root.active && root.totalMs > 0

    implicitHeight: SgsTheme.dp(6)

    Rectangle {
        id: track
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: SgsTheme.dp(6)
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgControl
        visible: root.showBar
    }
    Rectangle {
        anchors.left: track.left
        anchors.top: track.top
        anchors.bottom: track.bottom
        width: Math.max(0, track.width * root.ratio)
        radius: track.radius
        visible: root.showBar && width > 0
        color: root.urgent ? SgsTheme.color.danger : SgsTheme.color.actionPrimaryTo
        Behavior on width {
            enabled: !root.reduceMotion
            NumberAnimation { duration: SgsTheme.anim.turn; easing.type: Easing.Linear }
        }
    }
    Text {
        anchors.centerIn: parent
        visible: !root.showBar && root.waitingText.length > 0
        text: root.waitingText
        color: SgsTheme.color.textDim
        font.pixelSize: SgsTheme.font.caption
    }
}
