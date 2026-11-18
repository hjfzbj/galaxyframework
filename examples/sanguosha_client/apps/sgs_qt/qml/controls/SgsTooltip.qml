// qml/controls/SgsTooltip.qml —— 自绘气泡提示（UI 方案书 3.8.5，零位图）
// 技能 / 卡牌描述 / 武将详情共用；最大宽取主题令牌，自动换行、越界翻转。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string title: ""
    property string body: ""
    property bool shown: false
    property Item anchorItem: null
    property real maxWidth: SgsTheme.size("tooltipMaxWidth")

    visible: shown && (title.length > 0 || body.length > 0)
    z: 60

    implicitWidth: Math.min(maxWidth, Math.max(
        titleText.implicitWidth, bodyText.implicitWidth) + SgsTheme.size("gapLg") * 2)
    implicitHeight: content.implicitHeight + SgsTheme.size("gapMd") * 2

    // 越界翻转：默认贴 anchor 下方居中；下方空间不足则翻到上方
    readonly property real _preferX: anchorItem ? anchorItem.mapToItem(parent, 0, 0).x
                                                + anchorItem.width / 2 - width / 2 : 0
    readonly property real _preferY: anchorItem ? anchorItem.mapToItem(parent, 0, 0).y
                                                + anchorItem.height + SgsTheme.size("gapSm") : 0
    readonly property real _flipY: anchorItem ? anchorItem.mapToItem(parent, 0, 0).y
                                                - height - SgsTheme.size("gapSm") : 0

    x: Math.max(0, Math.min((parent ? parent.width : 0) - width, _preferX))
    y: (parent && _preferY + height > parent.height) ? Math.max(0, _flipY) : _preferY

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.md
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.gold
        opacity: 0.97
    }

    Column {
        id: content
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapMd")
        spacing: SgsTheme.size("gapXs")

        Text {
            id: titleText
            width: parent.width
            visible: root.title.length > 0
            text: root.title
            color: SgsTheme.color.gold
            font.pixelSize: SgsTheme.font.title
            elide: Text.ElideRight
        }

        Text {
            id: bodyText
            width: parent.width
            visible: root.body.length > 0
            text: root.body
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.body
            wrapMode: Text.WordWrap
        }
    }
}
