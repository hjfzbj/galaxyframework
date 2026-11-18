// qml/controls/SgsSwitch.qml —— 自绘开关（UI 方案书 3.8.5，零位图）
// 轨 bg.control / 开 gold；滑动 120ms（时长取 SgsTheme.anim.switchAnim，reduceMotion 归零）。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property bool checked: false
    readonly property real trackW: SgsTheme.size("badgeSize") * 2
    readonly property real trackH: SgsTheme.size("badgeSize")

    signal toggled(bool checked)

    implicitWidth: trackW
    implicitHeight: trackH
    opacity: enabled ? 1.0 : SgsTheme.alpha.disabled

    Rectangle {
        id: track
        anchors.fill: parent
        radius: SgsTheme.radius.pill
        color: root.checked ? SgsTheme.color.gold : SgsTheme.color.bgControl
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim
    }

    Rectangle {
        id: knob
        width: root.trackH - SgsTheme.size("gapXs") * 2
        height: width
        radius: SgsTheme.radius.pill
        color: SgsTheme.color.textMain
        y: SgsTheme.size("gapXs")
        x: root.checked ? (root.width - width - SgsTheme.size("gapXs")) : SgsTheme.size("gapXs")

        Behavior on x {
            NumberAnimation { duration: SgsTheme.anim.switchAnim; easing.type: Easing.OutQuad }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            root.checked = !root.checked;
            root.toggled(root.checked);
        }
    }
}
