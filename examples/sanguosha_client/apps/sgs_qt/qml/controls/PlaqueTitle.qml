// qml/controls/PlaqueTitle.qml —— 牌匾标题（UI 方案书 3.8.8，零位图）
//
// ★2026-11-13 用户实测修订：删掉旧版上下两片"小云纹/圆弧角"（Shape 三角），
//   改为**上下双细金线 + 左右回纹角花**：保留国风牌匾，但轮廓干净、不再有突兀尖角。
//   全站标题（登录 / 注册 / 公告 / 排行 / 建立房间 / 竞技场 / 匹配页）共用本组件，
//   因此一处修改即全站同步（V4-20 九构件仍全部自绘）。
// ★纪律：只用 Rectangle / Shape / Text；零位图、零硬编码色值与像素字号。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    property string text: ""
    property int titlePixelSize: SgsTheme.font.calligraphy
    property real plaquePadding: SgsTheme.size("gapLg")
    property color plaqueColor: SgsTheme.color.bgPanel
    property color borderColor: SgsTheme.color.gold
    property color textColor: SgsTheme.color.gold

    implicitWidth: label.implicitWidth + plaquePadding * 2
    implicitHeight: label.implicitHeight + plaquePadding * 1.4

    readonly property real lineW: Math.max(1, Math.round(SgsTheme.size("borderThin")))
    readonly property real motifW: SgsTheme.size("gapMd")
    readonly property real motifH: SgsTheme.size("gapMd")

    // 暗棕牌匾 + 金边（不再有越出边框的云纹）
    Rectangle {
        anchors.fill: parent
        color: root.plaqueColor
        radius: SgsTheme.radius.sm
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.borderColor
    }

    // 上下双细金线：内缩，端点收进牌匾内，不越框
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: SgsTheme.size("gapXs")
        width: parent.width * 0.72
        height: root.lineW
        color: SgsTheme.color.goldDim
    }
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: SgsTheme.size("gapXs")
        width: parent.width * 0.72
        height: root.lineW
        color: SgsTheme.color.goldDim
    }

    // 左回纹角花：贴左内缘竖直居中的方折线（自绘 Shape）
    Shape {
        anchors.left: parent.left
        anchors.leftMargin: SgsTheme.size("gapXs")
        anchors.verticalCenter: parent.verticalCenter
        width: root.motifW
        height: root.motifH
        ShapePath {
            strokeWidth: Math.max(1, SgsTheme.dp(1))
            strokeColor: root.borderColor
            fillColor: "transparent"
            capStyle: ShapePath.FlatCap
            joinStyle: ShapePath.MiterJoin
            startX: 0; startY: root.motifH
            PathLine { x: 0; y: 0 }
            PathLine { x: root.motifW; y: 0 }
            PathLine { x: root.motifW; y: root.motifH * 0.62 }
            PathLine { x: root.motifW * 0.40; y: root.motifH * 0.62 }
            PathLine { x: root.motifW * 0.40; y: root.motifH * 0.34 }
        }
    }
    // 右回纹角花（镜像）
    Shape {
        anchors.right: parent.right
        anchors.rightMargin: SgsTheme.size("gapXs")
        anchors.verticalCenter: parent.verticalCenter
        width: root.motifW
        height: root.motifH
        ShapePath {
            strokeWidth: Math.max(1, SgsTheme.dp(1))
            strokeColor: root.borderColor
            fillColor: "transparent"
            capStyle: ShapePath.FlatCap
            joinStyle: ShapePath.MiterJoin
            startX: root.motifW; startY: root.motifH
            PathLine { x: root.motifW; y: 0 }
            PathLine { x: 0; y: 0 }
            PathLine { x: 0; y: root.motifH * 0.62 }
            PathLine { x: root.motifW * 0.60; y: root.motifH * 0.62 }
            PathLine { x: root.motifW * 0.60; y: root.motifH * 0.34 }
        }
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: root.text
        color: root.textColor
        font.pixelSize: root.titlePixelSize
        font.bold: true
        font.letterSpacing: 2
    }
}
