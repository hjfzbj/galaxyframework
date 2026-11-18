// qml/ask/YesNoPanel.qml —— AskType 0 YES_NO / 18 TRUSTEE_CONFIRM（方案书 9.2 第 1 行）
//
// ★服务端产生点最多的一类（技能「是否发动」、濒死、无懈时机、托管确认）。
// ★应答语义（9.3 第 2 条）：是 = chosen_indices=[0]，否 = []；**单击即应答**，
//   不再经「确定」按钮（否则玩家要连点两下，且 0/1 下标会被误当成牌序号回传）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal submit(var answer)

    readonly property bool trustee: AskAnswer.isTrustee(root.askType)

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapSm")

        // 发起者提示（G-02）：响应类问句要说清「谁对你用了什么」
        Text {
            width: parent.width
            visible: root.ask && root.ask.actor !== undefined && Number(root.ask.actor) >= 0
            text: "发起者：" + (Number(root.ask.actor) + 1) + " 号位"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
            elide: Text.ElideRight
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: SgsTheme.size("gapLg")

            GiltButton {
                text: root.trustee ? "托管" : "是"
                enabled: !root.timedOut
                onClicked: root.submit(AskAnswer.yesNoAnswer(true))    // [0] = 是
            }
            GiltButton {
                text: root.trustee ? "取消托管" : "否"
                primary: false
                enabled: !root.timedOut
                onClicked: root.submit(AskAnswer.yesNoAnswer(false))   // [] = 否
            }
        }
    }
}
