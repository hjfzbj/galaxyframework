// qml/ask/AskCardPanel.qml —— AskType 1 CHOOSE_CARD / 15 PLAY_CARD_PINDIAN / 16 JUDGE_REPLACE
//                              （方案书 9.2 第 2 / 15 / 16 行）
//
// ★三类共用本面板：都是「从服务端下发的牌列表里选 1..max 张」，
//   差别只在 prompt（过河拆桥 / 拼点 / 鬼才改判），由 i18n 的 prompt 映射区分。
// ★应答走 chosen_cards（9.3 第 1 条）：本面板只报告「第几个选项被点了」，
//   卡牌 map 由宿主从 options[i].card 取出后交给 buildAnswer()，面板不拼 payload。
// ★暗牌（他人手牌）不显牌名，显「第 N 张」——与服务端隐藏信息口径一致（10.3.6）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal toggleCard(int optionIndex)

    readonly property var opts: (root.ask && root.ask.options) ? root.ask.options : []
    readonly property var picked: (root.sel && root.sel.cards) ? root.sel.cards : []

    function isPicked(o) {
        if (!o || !o.card || o.card.id === undefined) return false;
        for (var i = 0; i < root.picked.length; ++i) {
            if (root.picked[i] && Number(root.picked[i].id) === Number(o.card.id)) return true;
        }
        return false;
    }

    function cardText(o, i) {
        if (!o || !o.card) return "第 " + (i + 1) + " 张";
        if (o.card.nameCn !== undefined && String(o.card.nameCn).length > 0) {
            var s = String(o.card.nameCn);
            if (o.card.suitName !== undefined && String(o.card.suitName).length > 0) {
                s += " · " + String(o.card.suitName);
                // 花色与点数之间必须有分隔：直接拼接会出现「HEART2」这种连写
                if (o.card.rankName !== undefined) s += " " + String(o.card.rankName);
            }
            return s;
        }
        // 暗牌（他人手牌）：不显示牌名，显序号
        return "第 " + (i + 1) + " 张";
    }

    ListView {
        anchors.fill: parent
        clip: true
        model: root.opts
        boundsBehavior: Flickable.StopAtBounds
        spacing: SgsTheme.size("gapXs")

        delegate: Rectangle {
            readonly property bool on: root.isPicked(modelData)
            width: ListView.view.width
            height: SgsTheme.font.body * 1.9
            radius: SgsTheme.radius.sm
            color: on ? SgsTheme.color.bgControl : "transparent"
            border.width: on ? Math.max(1, Math.round(SgsTheme.size("borderThin"))) : 0
            border.color: SgsTheme.color.goldBright

            Text {
                anchors.left: parent.left
                anchors.leftMargin: SgsTheme.size("gapSm")
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - SgsTheme.size("gapSm") * 2
                text: root.cardText(modelData, index)
                color: parent.on ? SgsTheme.color.textGold : SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.caption
                elide: Text.ElideRight
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                enabled: !root.timedOut
                onClicked: root.toggleCard(index)
            }
        }
    }

    // 空列表兜底：服务端暂未下发选项时给一句说明，不留纯空白（禁止假状态）
    Text {
        anchors.centerIn: parent
        visible: root.opts.length === 0
        text: "暂无可选项"
        color: SgsTheme.color.textDim
        font.pixelSize: SgsTheme.font.caption
    }
}
