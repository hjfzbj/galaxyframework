// qml/ask/SkillPanel.qml —— AskType 14 USE_SKILL（方案书 9.2 第 15 行）
//
// ★服务端当前**零产生点**（主动技仍走 YES_NO「是否发动【仁德】」载体），
//   但 G-10 的 option_skill_ids 下发通道已具备，本面板按 9.2 预留：
//   列出可用主动技 id，选中后可能进入二次询问（depth+1）。
// ★本面板**不判断**技能能否发动、不查 cd / 距离 / 手牌——只渲染服务端给的列表。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal toggleIndex(int index)

    readonly property var opts: (root.ask && root.ask.options) ? root.ask.options : []
    readonly property var picked: (root.sel && root.sel.indices) ? root.sel.indices : []

    function skillText(o, i) {
        if (o && o.skill_id !== undefined && String(o.skill_id).length > 0) {
            var nm = String(o.skill_id);
            if (o.option_label !== undefined && String(o.option_label).length > 0)
                nm += " · " + String(o.option_label);
            return nm;
        }
        return "技能 " + (i + 1);
    }

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapXs")

        Repeater {
            model: root.opts

            delegate: Rectangle {
                readonly property bool on: root.picked.indexOf(index) >= 0
                width: Math.min(parent.width, SgsTheme.size("gapXl") * 8)
                height: SgsTheme.font.body * 2
                radius: SgsTheme.radius.sm
                color: on ? SgsTheme.color.bgControl : "transparent"
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: on ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - SgsTheme.size("gapSm") * 2
                    text: root.skillText(modelData, index)
                    color: on ? SgsTheme.color.textGold : SgsTheme.color.textMain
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

        Text {
            width: parent.width
            visible: root.opts.length === 0
            wrapMode: Text.WordWrap
            text: "当前没有可发动的主动技（服务端未下发 option_skill_ids）"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
    }
}
