// qml/ask/DiscardPanel.qml —— AskType 5 DISCARD（方案书 9.2 第 6 行 / 8.11.4）
//
// ★服务端产生点 1 处（engine.cpp:1416；query.cpp 的 case/比较不计）。
//   牌从**手牌区**选（不在 options 里），本面板不重复列一遍手牌
//   —— 列两遍会让玩家分不清点哪一处，且与 HandArea 的选中态不同源（8.5.1）。
// ★应答走 chosen_cards，牌 map 由宿主按 handModel.cardAt(i) 构造（9.3 第 1 条）。
// ★上限 N 只认 handLimitOf(mySeat)（G-17 权威值），需弃 M 只认 currentAsk.min_choose，
//   两者都在 8.11.4 的 PromptStrip 常驻行里，本面板只补充「还差几张」。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    readonly property int need: AskAnswer.minChoose(root.ask)
    readonly property int have: root.handSel ? root.handSel.length : 0
    // ★不能命名为 left：QQuickItem 已有 FINAL 属性 left，覆盖会让整个面板加载失败
    //   （qrc:/qml/ask/DiscardPanel.qml:18 Cannot override FINAL property）。
    readonly property int remain: Math.max(0, root.need - root.have)
    readonly property bool over: AskAnswer.maxChoose(root.ask) > 0
                                 && root.have > AskAnswer.maxChoose(root.ask)

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapSm")

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: root.need > 0
                  ? ("请在手牌区点选 " + root.need + " 张牌弃置")
                  : "请在手牌区点选要弃置的牌"
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.caption
        }

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: root.over
                  ? ("已选 " + root.have + " 张，超过上限 " + AskAnswer.maxChoose(root.ask) + " 张")
                  : (root.remain > 0 ? ("还差 " + root.remain + " 张") : "已选够数，可点「确定」")
            color: (root.over || root.remain > 0) ? SgsTheme.color.textDanger
                                                : SgsTheme.color.textGold
            font.pixelSize: SgsTheme.font.caption
        }
    }
}
