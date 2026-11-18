// qml/controls/SgsScrollBar.qml —— 自绘滚动条（UI 方案书 3.8.5，零位图）
// 轨道 bg.control；滑块 gold.dim；宽 6dp；hover 加亮；不显示原生箭头。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property Flickable flickable: null
    property bool vertical: true
    property int trackWidth: Math.round(SgsTheme.size("scrollBarW"))

    implicitWidth: vertical ? trackWidth : SgsTheme.size("gapLg")
    implicitHeight: vertical ? SgsTheme.size("gapLg") : trackWidth
    // ★只在「真的溢出」时显示：用像素差判，不用比例（比例在取整后会 0.999 而误显）
    visible: flickable !== null
             && (vertical ? (flickable.contentHeight - flickable.height) > 1
                          : (flickable.contentWidth - flickable.width) > 1)

    readonly property real _content: {
        if (!flickable) return 1;
        if (vertical) return Math.max(1, flickable.contentHeight);
        return Math.max(1, flickable.contentWidth);
    }
    readonly property real _view: {
        if (!flickable) return 1;
        return vertical ? flickable.height : flickable.width;
    }
    readonly property real _sizeRatio: Math.min(1.0, _view / _content)
    readonly property real _posRatio: {
        if (!flickable) return 0;
        const max = Math.max(1, _content - _view);
        const p = vertical ? flickable.contentY : flickable.contentX;
        return Math.max(0, Math.min(1, p / max));
    }

    Rectangle {
        id: track
        anchors.fill: parent
        radius: SgsTheme.radius.pill
        color: SgsTheme.color.bgControl
        opacity: 0.5
    }

    Rectangle {
        id: handle
        radius: SgsTheme.radius.pill
        color: SgsTheme.color.goldDim
        opacity: drag.containsMouse || drag.pressed ? 1.0 : 0.75

        width: root.vertical ? parent.width : Math.max(root.trackWidth, root.width * root._sizeRatio)
        height: root.vertical ? Math.max(root.trackWidth, root.height * root._sizeRatio) : parent.height
        x: root.vertical ? 0 : root._posRatio * (root.width - width)
        y: root.vertical ? root._posRatio * (root.height - height) : 0
    }

    MouseArea {
        id: drag
        anchors.fill: parent
        hoverEnabled: true
        property real _startPos: 0
        onPressed: {
            _startPos = (root.vertical ? handle.y : handle.x);
        }
        onPositionChanged: {
            if (!pressed || !root.flickable) return;
            const delta = root.vertical ? (mouse.y - handle.height / 2 - _startPos) : (mouse.x - handle.width / 2 - _startPos);
            const max = Math.max(1, root._content - root._view);
            const span = Math.max(1, (root.vertical ? root.height : root.width) - (root.vertical ? handle.height : handle.width));
            const ratio = delta / span;
            if (root.vertical) root.flickable.contentY = Math.max(0, Math.min(max, ratio * max));
            else root.flickable.contentX = Math.max(0, Math.min(max, ratio * max));
        }
    }
}
