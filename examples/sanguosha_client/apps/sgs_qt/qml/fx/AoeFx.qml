// qml/fx/AoeFx.qml —— AOE 群体结算进度队列条（UI 方案书 8.11.6 / 8.1.1）
//
// 【南蛮入侵】【万箭齐发】【桃园结义】【五谷丰登】由服务端按座位序逐个发响应 Ask，
// 若只显单次 Ask 面板，玩家看不出这是群体牌、也不知道还有几个人没轮到。
// ★数据零新增协议：目标全集来自 CardUseEvt.targets[]（em.targets，C-03 已透出），
//   状态推进来自连续 EVT_ASK_ANSWERED(19) / EVT_DAMAGE(5)；本组件只接属性入参，
//   不订阅信号、不调 Query、不算规则（10.3.3 ④⑤）。
// ★三态：等待中 / 已响应 / 未响应（受伤）；当前被询问者高亮脉冲。
// ★与 PlayTimerBar 同一行、互斥显示（8.1.1），高 32dp 由父级给定。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/format.js" as Fmt

Item {
    id: root
    objectName: "sgs.aoeFx"

    property string cardName: ""
    property var targets: []            // 目标座位号数组
    property var responded: []          // 已响应座位号数组
    property var hurt: []               // 未响应 / 受伤座位号数组
    property int currentSeat: -1
    property bool reduceMotion: false

    readonly property int pendingCount: {
        var n = 0;
        for (var i = 0; i < root.targets.length; ++i) {
            var s = Number(root.targets[i]);
            if (root.responded.indexOf(s) < 0 && root.hurt.indexOf(s) < 0) ++n;
        }
        return n;
    }

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim
        opacity: 0.94
    }

    Row {
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapXs")
        spacing: SgsTheme.size("gapSm")

        // 卡名横幅 + 「还有 N 人未响应」
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(SgsTheme.dp(96), cardNameText.implicitWidth + SgsTheme.size("gapMd"))
            height: parent.height
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.bgBase2
            border.width: 1
            border.color: SgsTheme.color.gold
            Text {
                id: cardNameText
                anchors.centerIn: parent
                text: "【" + root.cardName + "】　待响应 " + root.pendingCount + " 人"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // 逐个座位的结算队列（等待 / 已响应 / 受伤 / 当前被询问）
        Repeater {
            model: Math.min(root.targets.length, 8)

            Rectangle {
                readonly property int s: Number(root.targets[index])
                readonly property bool done: root.responded.indexOf(s) >= 0
                readonly property bool injured: root.hurt.indexOf(s) >= 0
                readonly property bool current: root.currentSeat === s
                readonly property string stateText: current ? "应答复中"
                                                    : (done ? "已响应"
                                                            : (injured ? "受伤" : "等待中"))
                anchors.verticalCenter: parent.verticalCenter
                width: SgsTheme.dp(62)
                height: parent.height
                radius: SgsTheme.radius.sm
                color: done ? SgsTheme.color.bgControl
                            : (injured ? SgsTheme.color.overlayDark : SgsTheme.color.bgBase2)
                border.width: current ? 2 : 1
                border.color: current ? SgsTheme.color.goldBright
                                      : (done ? SgsTheme.color.success
                                              : (injured ? SgsTheme.color.danger
                                                         : SgsTheme.color.goldDim))
                opacity: current && !SgsTheme.reduceMotion ? pulseA.currentOpacity : 1.0

                // 当前被询问者：2 层矩形呼吸（零 Glow / 零 FBO，3.7.4）
                Rectangle {
                    anchors.fill: parent
                    radius: parent.radius
                    color: SgsTheme.fx.gold
                    opacity: 0.12
                    visible: current
                }
                // ★脉冲挂在内部 Item 上而不是 Repeater delegate 属性，避免 8 个座位
                //   同时跑动画（8.2.4 C 表「≤3 组并发」）；只有 current 座位 running。
                Item {
                    id: pulseA
                    property real currentOpacity: 1.0
                    SequentialAnimation {
                        running: current && !SgsTheme.reduceMotion && !root.reduceMotion
                        loops: Animation.Infinite
                        NumberAnimation { target: pulseA; property: "currentOpacity"
                            from: 1.0; to: 0.72; duration: SgsTheme.anim.breath
                            easing.type: Easing.InOutQuad }
                        NumberAnimation { target: pulseA; property: "currentOpacity"
                            from: 0.72; to: 1.0; duration: SgsTheme.anim.breath
                            easing.type: Easing.InOutQuad }
                    }
                }

                Column {
                    anchors.centerIn: parent
                    spacing: 1
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: Fmt.cnSeat(s + 1)
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.micro
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: stateText
                        color: done ? SgsTheme.color.success
                                    : (injured ? SgsTheme.color.textDanger
                                               : SgsTheme.color.textDim)
                        font.pixelSize: SgsTheme.font.micro
                    }
                }
            }
        }

        // 超出 8 个目标的折叠角标（上限 8，协议 targets 上限也是 8）
        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: root.targets.length > 8
            text: "+" + (root.targets.length - 8)
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
    }
}
