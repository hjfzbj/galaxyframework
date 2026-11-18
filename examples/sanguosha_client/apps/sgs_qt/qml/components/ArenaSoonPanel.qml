// qml/components/ArenaSoonPanel.qml —— 竞技场「敬请期待」占位主视觉（7.2）
//
// ★唯一实现：MatchPage 的 comingSoon 态与 ModeLobbyPage「竞技场」页签共用本组件，
//   视觉零漂移（同一处改、两处生效）。
// ★7.2 红线：绝不调用 startMatch()（0x1082）、不排队计时、零输入控件；
//   动画只动 opacity（2 层半透明金矩形呼吸），零 Glow / Blur / Shader（3.7.4）。
// ★showBackButton=false 用于大厅页签内嵌（页签本身就在大厅，无需「返回大厅」）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"

Item {
    id: root

    // true = MatchPage 独立画面（带「返回大厅」按钮）；false = 大厅页签内嵌
    property bool showBackButton: true
    signal backRequested()

    Column {
        anchors.centerIn: parent
        width: parent.width - SgsTheme.size("gapLg") * 2
        spacing: SgsTheme.size("gapMd")

        // 主视觉：书法大字「敬请期待」+ 双层金描边 + 2 层半透明金矩形 opacity 呼吸
        Item {
            anchors.horizontalCenter: parent.horizontalCenter
            width: soonText.implicitWidth + SgsTheme.size("gapLg") * 2
            height: soonText.implicitHeight + SgsTheme.size("gapMd") * 2

            // 2 层半透明金矩形 opacity 呼吸（外层更淡、内层稍浓，同相位）
            Rectangle {
                id: soonGlowOuter
                anchors.fill: parent
                anchors.margins: -SgsTheme.size("gapXs")
                color: SgsTheme.color.gold
                opacity: 0.05
                radius: SgsTheme.radius.md
                NumberAnimation on opacity {
                    running: !SgsTheme.reduceMotion
                    from: 0.05
                    to: 0.11
                    duration: Math.max(1, SgsTheme.anim.breath)
                    loops: Animation.Infinite
                    easing.type: Easing.InOutSine
                }
            }
            Rectangle {
                id: soonGlowInner
                anchors.fill: parent
                color: SgsTheme.color.gold
                opacity: 0.07
                radius: SgsTheme.radius.sm
                NumberAnimation on opacity {
                    running: !SgsTheme.reduceMotion
                    from: 0.07
                    to: 0.15
                    duration: Math.max(1, SgsTheme.anim.breath)
                    loops: Animation.Infinite
                    easing.type: Easing.InOutSine
                }
            }
            // 双层金描边：外框 gold + 内框 goldBright（相隔 gapXs）
            Rectangle {
                anchors.fill: parent
                color: "transparent"
                radius: SgsTheme.radius.sm
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.gold
            }
            Rectangle {
                anchors.fill: parent
                anchors.margins: SgsTheme.size("gapXs")
                color: "transparent"
                radius: SgsTheme.radius.sm
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.goldBright
            }
            Text {
                id: soonText
                anchors.centerIn: parent
                text: "敬请期待"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.huge
                // 呼吸动画只在背后 2 层金矩形上（7.2），大字本身常态可读
            }
        }

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: "待身份局普通场稳定后开放\n"
                  + "届时由系统自动匹配对手、按积分分场，无需建房\n"
                  + "当前版本不开放入队，欢迎先体验人机对战"
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.body
            lineHeight: 1.4
        }

        // 说明与按钮之间留一口气，否则按钮贴住最后一行说明
        Item { width: 1; height: SgsTheme.size("gapSm"); visible: root.showBackButton }

        GiltButton {
            visible: root.showBackButton
            anchors.horizontalCenter: parent.horizontalCenter
            text: "返回大厅"
            onClicked: root.backRequested()
        }
    }
}
