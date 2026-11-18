// qml/ask/MainPlayPanel.qml —— AskType 13 USE_CARD（方案书 9.2 第 14 行）
//
// ★出牌阶段主面板：3 处产生点，prompt="play_phase"。
//   牌在手牌区选、目标在座位环选，本面板只做「当前草稿」的回显与下一步指引，
//   不重复列手牌（否则与 HandArea 的选中态不同源，8.5.1）。
// ★「结束出牌」按钮不在本面板 —— 只在 PromptStrip 按需创建（8.8.2 / 8.34）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    readonly property int cardCount: root.handSel ? root.handSel.length : 0
    readonly property int targetCount: (root.sel && root.sel.targets) ? root.sel.targets.length : 0

    function firstCardName() {
        if (root.cardCount === 0) return "";
        if (!root.handModel || !root.handModel.cardAt) return "";
        var c = root.handModel.cardAt(Number(root.handSel[0]));
        if (!c) return "";
        return String(c.nameCn !== undefined ? c.nameCn : "");
    }

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapXs")

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: root.cardCount === 0
                  ? "① 在手牌区点选一张牌"
                  : ("① 已选 " + root.cardCount + " 张"
                     + (root.firstCardName().length > 0 ? ("（" + root.firstCardName() + "）") : ""))
            color: root.cardCount > 0 ? SgsTheme.color.textGold : SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.caption
        }

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: root.targetCount === 0
                  ? "② 在座位环点选目标（无需目标可直接确认）"
                  : ("② 已选 " + root.targetCount + " 个目标")
            color: root.targetCount > 0 ? SgsTheme.color.textGold : SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }

        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: "③ 点「确定」提交；点「结束出牌」结束本回合出牌阶段"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
    }
}
