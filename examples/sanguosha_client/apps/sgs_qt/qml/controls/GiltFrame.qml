// qml/controls/GiltFrame.qml —— 回纹金框面板（UI 方案书 3.8.5 / 3.8.8，零位图）
//
// 外 2dp gold + 内 1dp gold.dim + 四角角花 + 细回纹；全站面板与模态的唯一外框。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    default property alias content: holder.data

    property real outerBorderWidth: Math.max(1, Math.round(SgsTheme.size("borderThick")))
    property real innerBorderWidth: Math.max(1, Math.round(SgsTheme.size("borderThin")))
    property real cornerRadius: SgsTheme.radius.sm
    property color fillColor: SgsTheme.color.bgPanel
    property color outerColor: SgsTheme.color.gold
    property color innerColor: SgsTheme.color.goldDim
    property bool showCorners: true
    property bool showRepeat: true
    property bool clipContent: false

    // ★内容区相对外框的内缩量（外 2dp 描边 + 内 1dp 描边 + gapMd）。
    //   使用方若用"内容 implicitHeight + 内边距"反推卡片高度，**必须**把这一项算进去，
    //   否则最后一行会压到金框外面（SettingsPage 五张分组卡实测各溢出一行）。
    readonly property real contentInset: outerBorderWidth + innerBorderWidth
                                         + SgsTheme.size("gapMd")

    Rectangle {
        id: back
        anchors.fill: parent
        color: root.fillColor
        radius: root.cornerRadius
        border.width: root.outerBorderWidth
        border.color: root.outerColor
    }

    // 内描边（1dp gold.dim）
    Rectangle {
        anchors.fill: parent
        anchors.margins: root.outerBorderWidth
        color: "transparent"
        radius: Math.max(0, root.cornerRadius - root.outerBorderWidth)
        border.width: root.innerBorderWidth
        border.color: root.innerColor
    }

    // 细回纹收边：第三条极淡内衬线（3.8.8「细回纹 Repeater」的等价静态实现，
    // 不开 Repeater 逐项建树、不跑动画，符合 3.7.4 性能红线）
    Rectangle {
        visible: root.showRepeat
        anchors.fill: parent
        anchors.margins: root.outerBorderWidth + root.innerBorderWidth
        color: "transparent"
        radius: Math.max(0, root.cornerRadius - root.outerBorderWidth)
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.innerColor
        opacity: SgsTheme.ink.repeatAlpha * 3.0
    }

    // 四角角花
    CornerFlourish {
        visible: root.showCorners
        corner: 0
        tint: root.outerColor
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: -root.outerBorderWidth
    }
    CornerFlourish {
        visible: root.showCorners
        corner: 1
        tint: root.outerColor
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: -root.outerBorderWidth
    }
    CornerFlourish {
        visible: root.showCorners
        corner: 2
        tint: root.outerColor
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: -root.outerBorderWidth
    }
    CornerFlourish {
        visible: root.showCorners
        corner: 3
        tint: root.outerColor
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: -root.outerBorderWidth
    }

    Item {
        id: holder
        anchors.fill: parent
        anchors.margins: root.contentInset
        clip: root.clipContent
    }
}
