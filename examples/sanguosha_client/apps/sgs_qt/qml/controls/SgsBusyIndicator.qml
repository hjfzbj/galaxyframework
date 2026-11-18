// qml/controls/SgsBusyIndicator.qml —— 自绘旋转金环（UI 方案书 3.8.5，零位图）
// ★非位图 spinner：单弧 Shape + rotation 属性动画（走渲染线程，无 FBO、无 Canvas）。
// reduceMotion 时停转并显示静止满环（只保留"正在进行"的语义）。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    property bool running: true
    property real diameter: SgsTheme.size("badgeSize") * 1.6
    property int lineWidth: Math.max(2, Math.round(SgsTheme.size("borderThick")))

    implicitWidth: diameter
    implicitHeight: diameter

    Shape {
        id: ring
        anchors.fill: parent
        rotation: 0

        ShapePath {
            strokeWidth: root.lineWidth
            strokeColor: SgsTheme.color.gold
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            startX: root.width / 2
            startY: 0
            PathAngleArc {
                centerX: root.width / 2
                centerY: root.height / 2
                radiusX: root.width / 2 - root.lineWidth / 2
                radiusY: root.height / 2 - root.lineWidth / 2
                startAngle: -90
                sweepAngle: 270
            }
        }

        NumberAnimation on rotation {
            running: root.running && !SgsTheme.reduceMotion
            loops: Animation.Infinite
            from: 0
            to: 360
            duration: 900
        }
    }
}
