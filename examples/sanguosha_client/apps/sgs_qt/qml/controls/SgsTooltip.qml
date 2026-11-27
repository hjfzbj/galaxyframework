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

    // ★2026-11-23：改为命令式定位。声明式 x/y 依赖 mapToItem(parent)，
    //   在「运行期重挂 parent」时会拿到旧坐标系（实测提示框落到屏幕左侧）。
    //   reposition() 在每次显示 / 锚点变化 / 尺寸变化时，以**当前 parent** 重算，
    //   并用 margin 钳制在可视区内；下方空间不足则翻到锚点上方。
    function reposition() {
        if (!anchorItem || !parent) return;
        var gap = SgsTheme.size("gapSm");
        var p = anchorItem.mapToItem(parent, 0, 0);
        var px = p.x + anchorItem.width / 2 - width / 2;
        var py = p.y + anchorItem.height + gap;
        var maxX = Math.max(0, parent.width - width);
        var maxY = Math.max(0, parent.height - height);
        if (py > maxY) py = p.y - height - gap;   // 越界翻转：贴到锚点上方
        x = Math.max(0, Math.min(maxX, px));
        y = Math.max(0, Math.min(maxY, py));
    }

    onShownChanged: if (shown) Qt.callLater(reposition)
    onAnchorItemChanged: if (shown) Qt.callLater(reposition)
    onWidthChanged: if (shown) reposition()
    onHeightChanged: if (shown) reposition()
    Component.onCompleted: if (shown) Qt.callLater(reposition)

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
