// qml/components/CardBack.qml —— 自绘牌背（UI 方案书 3.8.2 / 3.6，零位图）
//
// ★牌背**不具特征性**，采用自绘，不占位图配额（位图白名单因此只有 2 类）。
// Rectangle + LinearGradient（暗红→深棕）+ 金色回纹斜纹 + 居中金色徽记字。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string emblem: "杀"
    readonly property real cardRatio: SgsTheme.ratio.card

    implicitWidth: SgsTheme.size("cardW")
    implicitHeight: Math.round(implicitWidth / cardRatio)

    Rectangle {
        id: back
        anchors.fill: parent
        radius: Math.max(2, Math.round(width * 0.06))
        border.width: Math.max(1, Math.round(SgsTheme.size("borderGold")))
        border.color: SgsTheme.color.gold

        gradient: Gradient {
            GradientStop { position: 0.0; color: SgsTheme.color.cinnabar }
            GradientStop { position: 1.0; color: SgsTheme.color.bgBase }
        }

        // 金色回纹：静态斜纹阵列（数量固定 5，≤6 不触 Repeater 红线）
        Item {
            anchors.fill: parent
            anchors.margins: Math.round(parent.width * 0.12)
            clip: true
            Repeater {
                model: 5
                Rectangle {
                    width: parent.width * 1.6
                    height: 1
                    color: SgsTheme.color.gold
                    opacity: 0.22
                    rotation: -30
                    x: -parent.width * 0.3
                    y: (index + 1) * (parent.height / 6)
                }
            }
        }

        // 居中徽记
        Rectangle {
            anchors.centerIn: parent
            width: Math.round(parent.width * 0.46)
            height: width
            radius: SgsTheme.radius.pill
            color: "transparent"
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.gold
            opacity: 0.85
        }

        Text {
            anchors.centerIn: parent
            text: root.emblem
            color: SgsTheme.color.goldBright
            font.pixelSize: Math.round(parent.width * 0.26)
            font.bold: true
        }
    }
}
