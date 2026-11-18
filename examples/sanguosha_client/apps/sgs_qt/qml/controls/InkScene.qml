// qml/controls/InkScene.qml —— 全屏水墨场景底（UI 方案书 3.8.8，零位图）
//
// ★官方用「手绘武将立绘 / 山水 / 动态壁纸」；本工程以程序自绘近似，
//   不引入第三类位图（位图白名单仍只有 heroes/** 与 cards/**）。
// ★全站背景一律**静态、不跑常驻动画**（3.7.4 性能红线）；
//   笔触与回纹密度属几何参数，取 SgsTheme.ink.*，不写死在页面里。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    // 3.8.8：不同页面"换笔触不换色系" —— 用 seed 改变山峦起伏
    property int seed: 0
    property bool showMountains: true
    property bool showCalligraphy: true
    property string calligraphyText: ""

    // 基础渐变底（3.8.1 全屏底 bg.base → bg.base2）
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: SgsTheme.color.bgBase }
            GradientStop { position: 1.0; color: SgsTheme.color.bgBase2 }
        }
    }

    // 山峦剪影：两层 Shape，远淡近浓
    Shape {
        anchors.fill: parent
        visible: root.showMountains
        opacity: SgsTheme.ink.mountainAlpha

        ShapePath {
            strokeWidth: 0
            fillColor: SgsTheme.color.inkMain
            startX: 0
            startY: root.height
            PathLine { x: 0; y: root.height * 0.62 }
            PathLine { x: root.width * 0.14; y: root.height * (0.48 + 0.03 * root.seed) }
            PathLine { x: root.width * 0.28; y: root.height * 0.60 }
            PathLine { x: root.width * 0.42; y: root.height * (0.40 - 0.02 * root.seed) }
            PathLine { x: root.width * 0.58; y: root.height * 0.58 }
            PathLine { x: root.width * 0.74; y: root.height * 0.46 }
            PathLine { x: root.width * 0.88; y: root.height * 0.60 }
            PathLine { x: root.width; y: root.height * 0.52 }
            PathLine { x: root.width; y: root.height }
        }
    }

    Shape {
        anchors.fill: parent
        visible: root.showMountains
        opacity: SgsTheme.ink.mountainAlpha * 1.6

        ShapePath {
            strokeWidth: 0
            fillColor: SgsTheme.color.inkMain
            startX: 0
            startY: root.height
            PathLine { x: 0; y: root.height * 0.78 }
            PathLine { x: root.width * 0.10; y: root.height * (0.70 + 0.02 * root.seed) }
            PathLine { x: root.width * 0.24; y: root.height * 0.80 }
            PathLine { x: root.width * 0.38; y: root.height * 0.68 }
            PathLine { x: root.width * 0.52; y: root.height * 0.82 }
            PathLine { x: root.width * 0.68; y: root.height * 0.72 }
            PathLine { x: root.width * 0.82; y: root.height * 0.84 }
            PathLine { x: root.width; y: root.height * 0.76 }
            PathLine { x: root.width; y: root.height }
        }
    }

    // 细回纹：静态 Repeater（不跑动画；数量受 ink.strokeCount 约束，≤6 不触红线）
    Column {
        anchors.fill: parent
        spacing: root.height / Math.max(2, SgsTheme.ink.strokeCount)
        visible: SgsTheme.ink.strokeCount > 0

        Repeater {
            model: SgsTheme.ink.strokeCount
            Rectangle {
                width: root.width
                height: 1
                color: SgsTheme.color.gold
                opacity: SgsTheme.ink.repeatAlpha * (index % 2 === 0 ? 1.0 : 0.5)
            }
        }
    }

    // 书法字装饰（静态，不跑动画）
    Text {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: SgsTheme.size("gapXl")
        visible: root.showCalligraphy && root.calligraphyText.length > 0
        text: root.calligraphyText
        color: SgsTheme.color.gold
        opacity: SgsTheme.ink.calligraphyAlpha
        font.pixelSize: SgsTheme.font.decor
        font.bold: true
        font.letterSpacing: 2
    }

    // 四周暗角（单个半透明矩形，不开 layer、不用 Glow）
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.width: Math.round(SgsTheme.size("gapXl"))
        border.color: SgsTheme.color.overlayDark
        opacity: SgsTheme.ink.vignetteAlpha
    }
}
