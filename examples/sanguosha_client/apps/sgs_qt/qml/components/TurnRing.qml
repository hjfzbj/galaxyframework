// qml/components/TurnRing.qml —— 当前回合指示（UI 方案书 3.2 F-24，零位图）
//
// 座位外发光边框 + 方向性脉冲。★零 Glow/DropShadow：用外圈 border +
// 一段旋转的短弧（Shape PathAngleArc）在渲染线程跑 rotation，无 FBO。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    property bool active: false
    property real ringInset: -SgsTheme.size("focusRing")

    anchors.fill: parent
    visible: active
    enabled: false            // ★特效层不吃鼠标事件（3.7.3 强制约束 ①）
    z: 5

    Rectangle {
        anchors.fill: parent
        anchors.margins: root.ringInset
        radius: SgsTheme.radius.md
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
        border.color: SgsTheme.color.goldBright
        opacity: 0.85
    }

    Shape {
        id: arc
        anchors.fill: parent
        anchors.margins: root.ringInset
        rotation: 0

        ShapePath {
            strokeWidth: Math.max(1, Math.round(SgsTheme.size("borderThick")))
            strokeColor: SgsTheme.color.goldBright
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            startX: root.width
            startY: root.height / 2
            PathAngleArc {
                centerX: root.width / 2
                centerY: root.height / 2
                radiusX: root.width / 2
                radiusY: root.height / 2
                startAngle: 0
                sweepAngle: 70
            }
        }

        NumberAnimation on rotation {
            running: root.active && !SgsTheme.reduceMotion
            loops: Animation.Infinite
            from: 0
            to: 360
            duration: 2400
        }
    }
}
