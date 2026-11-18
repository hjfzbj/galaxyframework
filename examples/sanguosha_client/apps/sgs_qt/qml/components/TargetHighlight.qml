// qml/components/TargetHighlight.qml —— 合法目标高亮（UI 方案书 3.2 F-34，零位图）
//
// ★高亮集合**只能**来自 queryLegalTargets()（业务侧传 highlight 属性）；
//   本组件只负责"外圈描边 + 呼吸"的视觉，不做任何规则判断。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property bool highlight: false
    property real ringInset: -SgsTheme.size("focusRing")

    anchors.fill: parent
    visible: highlight
    enabled: false            // 特效层不吃鼠标事件
    z: 4

    Rectangle {
        id: ring
        anchors.fill: parent
        anchors.margins: root.ringInset
        radius: SgsTheme.radius.md
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
        border.color: SgsTheme.color.highlight
        opacity: 0.40

        NumberAnimation on opacity {
            running: root.highlight && !SgsTheme.reduceMotion
            loops: Animation.Infinite
            from: 0.40
            to: 0.95
            duration: SgsTheme.anim.breath
            easing.type: Easing.InOutQuad
        }
    }
}
