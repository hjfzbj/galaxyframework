// qml/components/CountdownBar.qml —— Ask / 回合倒计时条（UI 方案书 3.2 F-31，零位图）
//
// ★矩形宽度按剩余 ms 比例 + 颜色分段（>50% 绿、>20% 黄、≤20% 红）。
// ★单调钟驱动：由外部按 timeout_ms 起点 + 本地单调时间推进 remainingMs；
//   本组件不自己读墙钟，避免系统时间跳变导致进度回跳。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property int totalMs: 0
    property int remainingMs: 0
    property real barHeight: SgsTheme.size("barHeight")

    readonly property real ratio: totalMs > 0 ? Math.max(0.0, Math.min(1.0, remainingMs / totalMs)) : 0.0
    readonly property color barColor: {
        if (ratio > 0.5) return SgsTheme.color.success;
        if (ratio > 0.2) return SgsTheme.color.warning;
        return SgsTheme.color.danger;
    }

    implicitWidth: SgsTheme.size("gapXl") * 6
    implicitHeight: barHeight

    Rectangle {
        id: track
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgControl
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim
    }

    Rectangle {
        anchors.left: track.left
        anchors.top: track.top
        anchors.bottom: track.bottom
        anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        width: Math.max(0, (track.width - anchors.margins * 2) * root.ratio)
        radius: SgsTheme.radius.sm
        color: root.barColor
    }

    // 线性（按 ms 比例），不加 Behavior —— 由外部 50ms 节拍推进即为线性
}
