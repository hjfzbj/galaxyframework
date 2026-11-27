// qml/ask/AskOptionsPanel.qml —— AskType 4 CHOOSE_OPTIONS（方案书 9.2 第 4 行）
//
// ★服务端产生点：【耀武】【刚烈】【反间】【观星】+ 武器技（5 处，不含注释/比较）。
// ★交互：多选项单击即应答；回传 **option_id**（9.3 第 2 条），不是数组下标 ——
//   隐藏信息场景下服务端 option_id 可能不连续，用下标会答错选项。
// ★option_label 是英文 key，必须经 i18n.js 映射（服务端明文不下发中文）。
// ★用 ListView 而不是 Grid：选项最多 6 项，浮层高只有 clamp(0.34·H,160,220)，
//   Grid 换行后第二行会被 clip 掉半行（实测「受到 1 点伤害」整行不可见）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "../js/i18n.js" as I18n
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal submit(var answer)

    readonly property var opts: (root.ask && root.ask.options) ? root.ask.options : []

    function optionText(o, i) {
        if (!o) return "第 " + (i + 1) + " 项";
        if (o.option_label !== undefined && String(o.option_label).length > 0)
            return String(I18n.optionLabel(String(o.option_label)));
        if (o.skill_id !== undefined && String(o.skill_id).length > 0)
            return String(o.skill_id);
        return "第 " + (i + 1) + " 项";
    }

    Item {
        anchors.fill: parent

        ListView {
            id: list
            anchors.fill: parent
            clip: true
            model: root.opts
            boundsBehavior: Flickable.StopAtBounds
            spacing: SgsTheme.size("gapXs")

            delegate: Rectangle {
                width: list.width
                height: SgsTheme.font.body * 2
                radius: SgsTheme.radius.sm
                color: SgsTheme.color.bgControl
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.goldDim
                opacity: root.timedOut ? SgsTheme.alpha.disabled : 1.0

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - SgsTheme.size("gapSm") * 2
                    text: root.optionText(modelData, index)
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                    elide: Text.ElideRight
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    enabled: !root.timedOut
                    onClicked: root.submit(AskAnswer.optionAnswer(root.ask, index))
                }
            }
        }

        // ★选项最多 6 项而浮层内容区只有 ~80px（1024×476 中央区实测），
        //   没有滚动条时第 3 项起被静默裁掉（玩家不知道还能滚）。3.8.5 自绘条，
        //   未溢出自动隐藏。
        SgsScrollBar {
            flickable: list
            vertical: true
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
        }
    }
}
