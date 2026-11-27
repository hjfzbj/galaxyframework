// qml/fx/StageScene.qml —— 中央表演区 stage 三段内容（UI 方案书 8.1.5 / 10.3.5）
//
// ★内部三段横排：出牌者位 0.22 / 牌面展示位 0.56 / 目标位 0.22；
//   顶部叠 AOE 队列条由 GamePage 挂（8.1.1），底部叠文字特效（FontFx 同源，零位图）。
// ★牌堆位 / 弃牌位 48×64 自绘 CardBack +「?」角标：
//   ★协议不下发牌堆剩余张数（8.11.9 / V8-21），界面绝不显示总数、绝不本地累加。
// ★五态全部是属性动画（x/y/scale/opacity/color），零 Glow/Blur/ShaderEffect；
//   reduceMotion 直接跳终态（10.3.5）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../components"
import "../js/format.js" as Fmt

Item {
    id: root
    objectName: "sgs.stageScene"

    // ★不叫 `model`：QML 里 model 是 Repeater delegate 的上下文属性名，
    //   作自定义属性名易与 delegate 作用域冲突（V8-39 审查项）。
    property alias sceneModel: stageModel
    property int sourceSeat: -1
    property int targetSeat: -1
    property string cardName: ""
    property bool reduceMotion: false
    // ★10.3.5 ENTER「牌位从来源座位 / 手牌区平移飞入 stage」：由页面按座位几何
    //   换算到本组件坐标后传入（来源未知时 (-1,-1) = 只淡入不飞行）。
    property point sourcePoint: Qt.point(-1, -1)

    StageModel {
        id: stageModel
        reduceMotion: root.reduceMotion
    }

    // ---- 8.1.5 三段横排 + 8.11.9 两侧牌堆/弃牌位 ----
    // ★实测修正：原先「三段满高暗框 + 牌堆位叠在框上」会让「牌堆 —」标签压在牌面上，
    //   牌堆/弃牌位也与出牌者位/目标位互相遮挡。改为左右两段**上牌堆下座位名**的纵向排布：
    //   牌堆位(上) → 标签(下) → 出牌者名(段底)，三段仍按 0.22 / 0.56 / 0.22 横向分区。
    Item {
        id: three
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapSm")

        // 左段：牌堆位（上）+ 出牌者（段底）
        Item {
            x: 0; y: 0
            width: parent.width * 0.22; height: parent.height

            CardBack {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 0
                width: Math.max(SgsTheme.dp(28), Math.min(SgsTheme.dp(40),
                                                          parent.width * 0.62))
                height: Math.min(parent.height * 0.56, width / SgsTheme.ratio.card)
                emblem: "?"
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: Math.min(parent.height * 0.58, parent.height - SgsTheme.dp(26))
                text: "牌堆 —"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.micro
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                width: parent.width - SgsTheme.dp(4)
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: root.sourceSeat >= 0 ? Fmt.cnSeat(root.sourceSeat + 1) : "出牌者"
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // 中：牌面展示位（处理区牌位，五态）
        Item {
            id: cardSlot
            objectName: "sgs.stageCardSlot"
            x: parent.width * 0.22
            y: 0
            width: parent.width * 0.56
            height: parent.height

            // ★牌宽同时受处理区**可用高度**约束：AOE 队列条出现时 StageScene 被压矮，
            //   若只按宽度算，CardFrame 会溢出 stage（V8-39 五态量测实测踩到）。
            readonly property real cw: Math.max(SgsTheme.dp(40),
                Math.min(SgsTheme.dp(92), Math.round(root.width * 0.22),
                         Math.round(three.height * SgsTheme.ratio.card)))
            readonly property real ch: cardSlot.cw / SgsTheme.ratio.card
            readonly property bool resolved: stageModel.phase === "RESOLVED"
                                             || stageModel.phase === "DISCARD"

            Row {
                anchors.centerIn: parent
                spacing: SgsTheme.dp(8)

                Repeater {
                    model: Math.min(stageModel.cards.length, 4)

                    // ★10.3.5 ENTER「同批多张按序错位 60ms」：外层 Item 只负责**入场**，
                    //   内层 ProcessingCard 继续管四态（RESOLVED 变暗 / DISCARD 淡出）——
                    //   两者都写 opacity 会互相打架，故入场放在包装层。
                    Item {
                        id: cardWrap
                        width: cardSlot.cw
                        height: cardSlot.ch
                        // 只有本批新增的牌位才播入场（RESPONSE 时老牌不重播）
                        property bool isNew: index >= stageModel.pushBase
                        property bool entered: false
                        opacity: cardWrap.entered ? 1.0 : 0.0
                        Behavior on opacity {
                            enabled: !root.reduceMotion
                            NumberAnimation { duration: Math.max(1, SgsTheme.anim.turn) }
                        }
                        // 入场飞行：用 Translate 偏移（Row 接管 x/y，直接改会被布局覆盖），
                        // 从来源座位中心折返到 0；reduceMotion / 来源未知 → 直接落位。
                        transform: Translate {
                            id: flight
                            x: 0
                            y: 0
                        }
                        ParallelAnimation {
                            id: flyIn
                            NumberAnimation {
                                target: flight
                                property: "x"
                                to: 0
                                duration: Math.max(1, SgsTheme.anim.playFly > 0
                                                   ? SgsTheme.anim.playFly : 280)
                            }
                            NumberAnimation {
                                target: flight
                                property: "y"
                                to: 0
                                duration: Math.max(1, SgsTheme.anim.playFly > 0
                                                   ? SgsTheme.anim.playFly : 280)
                            }
                        }
                        function startEnter() {
                            cardWrap.entered = true;
                            if (root.reduceMotion || root.sourcePoint.x < 0
                                    || root.sourcePoint.y < 0) {
                                return;
                            }
                            var c = cardWrap.mapToItem(root, cardWrap.width / 2,
                                                       cardWrap.height / 2);
                            flight.x = root.sourcePoint.x - c.x;
                            flight.y = root.sourcePoint.y - c.y;
                            flyIn.restart();
                        }
                        Component.onCompleted: {
                            if (root.reduceMotion || !cardWrap.isNew) {
                                cardWrap.startEnter();
                            } else {
                                enterDelay.interval = 60 * Math.max(0, index - stageModel.pushBase);
                                enterDelay.restart();
                            }
                        }
                        Timer {
                            id: enterDelay
                            interval: 60
                            repeat: false
                            onTriggered: cardWrap.startEnter()
                        }

                        // ★10.3.3 文件落位：牌位四态抽到 fx/ProcessingCard.qml
                        //   （ENTER 金边 / ACTIVE 呼吸 / RESOLVED 变暗下沉 / DISCARD 淡出），
                        //   本文件只负责"摆几个、多大"。
                        ProcessingCard {
                            anchors.fill: parent
                            cw: cardSlot.cw
                            ch: cardSlot.ch
                            phase: stageModel.phase
                            desc: stageModel.cards[index] || null
                            reduceMotion: root.reduceMotion
                        }
                    }
                }

                // 超出 4 张折叠为「+N」角标（全量仍可从战报查）
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: stageModel.cards.length > 4
                    text: "+" + (stageModel.cards.length - 4)
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            // 空态（IDLE）：只显牌背位，不弹空白框
            Text {
                anchors.centerIn: parent
                visible: stageModel.cards.length === 0
                text: root.cardName.length > 0 ? ("【" + root.cardName + "】") : "中央处理区"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // 右段：弃牌位（上）+ 目标（段底）
        Item {
            x: parent.width * 0.78
            y: 0
            width: parent.width * 0.22; height: parent.height

            CardBack {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 0
                width: Math.max(SgsTheme.dp(28), Math.min(SgsTheme.dp(40),
                                                          parent.width * 0.62))
                height: Math.min(parent.height * 0.56, width / SgsTheme.ratio.card)
                emblem: "?"
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: Math.min(parent.height * 0.58, parent.height - SgsTheme.dp(26))
                text: "弃牌 —"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.micro
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                width: parent.width - SgsTheme.dp(4)
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: root.targetSeat >= 0 ? Fmt.cnSeat(root.targetSeat + 1) : "目标"
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
            }
        }
    }

    // ---- 底部文字特效（FontFx 同源：书法字 + 金描边，零位图）----
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: SgsTheme.size("gapXs")
        visible: stageModel.caption.length > 0
        text: stageModel.caption
        color: SgsTheme.fx.gold
        font.pixelSize: SgsTheme.font.title
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
    }

    function onEvent(em, resolveFn, skillNameFn) {
        stageModel.onEvent(em, resolveFn, skillNameFn);
    }
    function phaseInfo() {
        return { phase: stageModel.phase, count: stageModel.cards.length,
                 caption: stageModel.caption };
    }
}
