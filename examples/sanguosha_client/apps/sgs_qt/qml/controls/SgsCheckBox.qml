// qml/controls/SgsCheckBox.qml —— 自绘复选框（UI 方案书 3.8.5，零位图）
// 1dp gold.dim 边；选中 gold.bright 勾（✓ U+2713）；禁用降饱和。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string text: ""
    property bool checked: false
    property int pixelSize: SgsTheme.font.body

    signal toggled(bool checked)

    implicitWidth: box.width + (text.length > 0 ? label.implicitWidth + SgsTheme.size("gapSm") : 0)
    implicitHeight: Math.max(box.height, label.implicitHeight)
    opacity: enabled ? 1.0 : SgsTheme.alpha.disabled

    // ★2026-11-13：复选框进 Tab 焦点链（登录表单 / 大厅筛选行），空格切换。
    activeFocusOnTab: true
    Keys.onSpacePressed: { root.checked = !root.checked; root.toggled(root.checked); }

    Rectangle {
        visible: root.activeFocus
        anchors.fill: parent
        anchors.margins: -SgsTheme.dp(2)
        radius: SgsTheme.radius.sm
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
    }

    Rectangle {
        id: box
        width: Math.round(SgsTheme.size("badgeSize"))
        height: width
        anchors.verticalCenter: parent.verticalCenter
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgControl
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.checked ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

        Text {
            anchors.centerIn: parent
            text: "\u2713"
            visible: root.checked
            color: SgsTheme.color.goldBright
            font.pixelSize: Math.round(box.height * 0.78)
            font.bold: true
        }
    }

    Text {
        id: label
        anchors.left: box.right
        anchors.leftMargin: SgsTheme.size("gapSm")
        anchors.verticalCenter: parent.verticalCenter
        visible: root.text.length > 0
        text: root.text
        color: SgsTheme.color.textMain
        font.pixelSize: root.pixelSize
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
