// qml/ask/AskTargetPanel.qml —— AskType 2 CHOOSE_TARGET（方案书 9.2 第 3 行）
//
// ★服务端产生点 8 处（过河拆桥 / 顺手牵羊 / 决斗 / 借刀杀人…），
//   合法目标集合**只**来自 options[].target_seat（G-06 语义 id），
//   本面板不得自行推导距离 / 攻击范围（1.3 约束① / 14.6 第 1 条）。
// ★应答走 chosen_targets（9.3 第 1 条）；target_max=1 时点第二个目标是**被拒绝**
//   （不是替换 —— 替换会静默改掉玩家已选的目标，9.5 V9-8）。
// ★9.2：options 里没有 target_seat 时，本面板只显示说明，真正的点选发生在
//   **座位环**（GamePage.onSeatClicked → askOverlay.toggleTarget）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal toggleTarget(int seat)

    readonly property var seats: {
        var out = [];
        var opts = (root.ask && root.ask.options) ? root.ask.options : [];
        for (var i = 0; i < opts.length; ++i) {
            var o = opts[i];
            if (o && o.target_seat !== undefined) {
                var s = Number(o.target_seat);
                if (out.indexOf(s) < 0) out.push(s);
            }
        }
        // ★无 options 的 CHOOSE_TARGET（服务端只给 target_min/max）→ 座位环承担选择，
        //   本面板只显示说明，不凭空生成座位按钮（那是编造合法集合）。
        return out;
    }
    readonly property var picked: (root.sel && root.sel.targets) ? root.sel.targets : []

    function isPicked(seat) { return root.picked.indexOf(Number(seat)) >= 0; }

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapSm")

        Flow {
            width: parent.width
            spacing: SgsTheme.size("gapSm")

            Repeater {
                model: root.seats

                delegate: Rectangle {
                    readonly property int seat: Number(modelData)
                    readonly property bool on: root.isPicked(modelData)
                    width: Math.max(SgsTheme.size("badgeSize") * 2,
                                    seatTxt.implicitWidth + SgsTheme.size("gapLg") * 2)
                    height: SgsTheme.font.body * 2
                    radius: SgsTheme.radius.pill
                    color: on ? SgsTheme.color.bgControl : SgsTheme.color.bgPanel
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: on ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                    Text {
                        id: seatTxt
                        anchors.centerIn: parent
                        text: (seat + 1) + " 号位"
                        color: on ? SgsTheme.color.textGold : SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        enabled: !root.timedOut
                        onClicked: root.toggleTarget(seat)
                    }
                }
            }
        }

        Text {
            width: parent.width
            visible: root.seats.length === 0
            wrapMode: Text.WordWrap
            text: "请在座位环上点选目标（合法目标由服务端下发）"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
    }
}
