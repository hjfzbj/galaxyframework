// qml/ask/GenericAskPanel.qml —— F-39 兜底面板（9.2「未登记的类型一律落本面板」）
//
// ★用途：① 未知 AskType（type=99 之类，Mock 可构造）；② 0x40 MOUYI / 0x41 MISSION_CHOICE
//   等 S10 预留类型；③ 登记表里没有任何专属面板的将来类型。
// ★行为：把 options 原样列出来（牌 / 选项名 / 目标 / 技能 id 四类都能显示），
//   按 min/max_choose 做**数量**校验；点击选中，提交由上层的「确定」按钮触发。
// ★不猜业务语义：不解释 prompt key 之外的含义、不推断目标合法性、不推导牌效。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "../js/i18n.js" as I18n
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal toggleIndex(int index)

    readonly property var opts: (root.ask && root.ask.options) ? root.ask.options : []
    readonly property var picked: (root.sel && root.sel.indices) ? root.sel.indices : []

    function optionText(o, i) {
        if (!o) return "第 " + (i + 1) + " 项";
        if (o.card && o.card.nameCn !== undefined && String(o.card.nameCn).length > 0)
            return String(o.card.nameCn);
        if (o.option_label !== undefined && String(o.option_label).length > 0)
            return String(I18n.optionLabel(String(o.option_label)));
        if (o.skill_id !== undefined && String(o.skill_id).length > 0)
            return String(o.skill_id);
        if (o.target_seat !== undefined)
            return (Number(o.target_seat) + 1) + " 号位";
        return "第 " + (i + 1) + " 项";
    }

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapXs")

        // 未知类型只做展示：显式标注走了兜底面板，便于真机核对时一眼认出（V9-5）
        Text {
            width: parent.width
            text: "未登记类型 " + root.askType + "：通用面板（options × " + root.opts.length + "）"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
            elide: Text.ElideRight
        }

        ListView {
            id: list
            width: parent.width
            height: Math.max(0, parent.height - SgsTheme.font.caption * 1.8)
            clip: true
            model: root.opts
            boundsBehavior: Flickable.StopAtBounds
            spacing: SgsTheme.size("gapXs")

            delegate: Rectangle {
                readonly property bool on: root.picked.indexOf(index) >= 0
                width: list.width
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
                    text: root.optionText(modelData, index)
                    color: parent.on ? SgsTheme.color.textGold : SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                    elide: Text.ElideRight
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    enabled: !root.timedOut
                    onClicked: root.toggleIndex(index)
                }
            }
        }
    }
}
