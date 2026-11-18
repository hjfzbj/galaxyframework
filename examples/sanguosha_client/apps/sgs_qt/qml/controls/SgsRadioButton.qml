// qml/controls/SgsRadioButton.qml —— 自绘单选框（UI 方案书 3.8.5，零位图）
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string text: ""
    property bool checked: false
    property int pixelSize: SgsTheme.font.body

    signal toggled(bool checked)

    implicitWidth: dot.width + (text.length > 0 ? label.implicitWidth + SgsTheme.size("gapSm") : 0)
    implicitHeight: Math.max(dot.height, label.implicitHeight)
    opacity: enabled ? 1.0 : SgsTheme.alpha.disabled

    Rectangle {
        id: dot
        width: Math.round(SgsTheme.size("badgeSize"))
        height: width
        anchors.verticalCenter: parent.verticalCenter
        radius: SgsTheme.radius.pill
        color: SgsTheme.color.bgControl
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.checked ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

        Rectangle {
            anchors.centerIn: parent
            width: Math.round(parent.width * 0.5)
            height: width
            radius: SgsTheme.radius.pill
            color: SgsTheme.color.goldBright
            visible: root.checked
        }
    }

    Text {
        id: label
        anchors.left: dot.right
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
            root.checked = true;
            root.toggled(true);
        }
    }
}
