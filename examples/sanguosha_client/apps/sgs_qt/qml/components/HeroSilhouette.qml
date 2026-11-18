// qml/components/HeroSilhouette.qml —— 武将缺图占位（UI 方案书 3.5，零位图）
//
// ★不得用位图占位：浅色（宣纸米白 color.card.paper）背景 + 正中暗黑人形剪影
//   （color.ink.silhouette，Shape 绘制头/肩/躯干/双臂的归一化路径）。
// ★尺寸与图框完全一致（ratio.hero），布局零跳动；底部叠加武将中文名与势力字，
//   保证"缺图也不丢信息"。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    property string heroName: ""
    property int kingdom: -1
    readonly property real heroRatio: SgsTheme.ratio.hero

    implicitWidth: SgsTheme.size("heroW")
    implicitHeight: Math.round(implicitWidth / heroRatio)

    Rectangle {
        anchors.fill: parent
        radius: Math.max(2, Math.round(width * 0.05))
        color: SgsTheme.color.cardPaper
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim
    }

    // 人形剪影：头 / 肩 / 躯干 / 双臂（归一化到控件尺寸，单一 ShapePath）
    Shape {
        anchors.fill: parent
        anchors.bottomMargin: Math.round(parent.height * 0.16)
        // ★opacity 属于 Item，只能写在 Shape 上；ShapePath 没有该属性
        opacity: 0.82

        ShapePath {
            strokeWidth: 0
            fillColor: SgsTheme.color.inkSilhouette

            // 头
            startX: root.width * 0.5
            startY: root.height * 0.10
            PathAngleArc {
                centerX: root.width * 0.5
                centerY: root.height * 0.185
                radiusX: root.width * 0.085
                radiusY: root.height * 0.058
                startAngle: -90
                sweepAngle: 360
            }
            // 躯干（含肩与双臂的粗轮廓）
            PathMove { x: root.width * 0.30; y: root.height * 0.72 }
            PathLine { x: root.width * 0.34; y: root.height * 0.34 }
            PathLine { x: root.width * 0.44; y: root.height * 0.27 }
            PathLine { x: root.width * 0.56; y: root.height * 0.27 }
            PathLine { x: root.width * 0.66; y: root.height * 0.34 }
            PathLine { x: root.width * 0.70; y: root.height * 0.72 }
            PathLine { x: root.width * 0.30; y: root.height * 0.72 }
        }
    }

    // 底部信息：武将名 + 势力字（信息不因缺图丢失）
    Row {
        anchors.bottom: parent.bottom
        anchors.bottomMargin: SgsTheme.size("gapXs")
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: SgsTheme.size("gapXs")

        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: root.kingdom >= 0
            text: SgsIcons.kingdomGlyph(root.kingdom)
            color: SgsTheme.color.inkMain
            font.pixelSize: Math.round(root.height * 0.075)
            font.bold: true
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: root.heroName
            color: SgsTheme.color.inkMain
            font.pixelSize: Math.round(root.height * 0.08)
            font.bold: true
            elide: Text.ElideRight
        }
    }
}
