// qml/ask/AskCardTargetPanel.qml —— AskType 3 CHOOSE_CARD_AND_TARGET / 12 RESPOND_GIVE
//                                    （方案书 9.2 第 5 / 12 行）
//
// ★两段式：先选牌、再选目标；两段都在同一浮层内，**不拆成两级弹窗**
//   （拆了会丢上下文，9.3 第 7 条只允许 depth>0 的嵌套叠加）。
// ★应答同时带 chosen_cards 与 chosen_targets（9.3 第 1 条），
//   牌 map 由宿主从 options[].card 取，目标取 target_seat。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal toggleCard(int optionIndex)
    signal toggleTarget(int seat)

    readonly property var cardOpts: {
        var out = [];
        var opts = (root.ask && root.ask.options) ? root.ask.options : [];
        for (var i = 0; i < opts.length; ++i)
            if (opts[i] && opts[i].card) out.push(i);
        return out;
    }
    readonly property var seats: {
        var out = [];
        var opts = (root.ask && root.ask.options) ? root.ask.options : [];
        for (var i = 0; i < opts.length; ++i) {
            if (opts[i] && opts[i].target_seat !== undefined) {
                var s = Number(opts[i].target_seat);
                if (out.indexOf(s) < 0) out.push(s);
            }
        }
        return out;
    }
    readonly property var pickedCards: (root.sel && root.sel.cards) ? root.sel.cards : []
    readonly property var pickedTargets: (root.sel && root.sel.targets) ? root.sel.targets : []

    function cardText(optIndex) {
        var opts = (root.ask && root.ask.options) ? root.ask.options : [];
        var o = opts[Number(optIndex)];
        if (!o || !o.card) return "第 " + (Number(optIndex) + 1) + " 张";
        if (o.card.nameCn !== undefined && String(o.card.nameCn).length > 0)
            return String(o.card.nameCn);
        return "第 " + (Number(optIndex) + 1) + " 张";
    }

    function cardOn(optIndex) {
        var opts = (root.ask && root.ask.options) ? root.ask.options : [];
        var o = opts[Number(optIndex)];
        if (!o || !o.card || o.card.id === undefined) return false;
        for (var i = 0; i < root.pickedCards.length; ++i)
            if (root.pickedCards[i] && Number(root.pickedCards[i].id) === Number(o.card.id))
                return true;
        return false;
    }

    Column {
        anchors.fill: parent
        spacing: SgsTheme.size("gapXs")

        // 第一段：牌
        Text {
            width: parent.width
            text: "① 选牌"
            color: root.pickedCards.length > 0 ? SgsTheme.color.textGold
                                               : SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
        Flow {
            width: parent.width
            height: Math.min(parent.height * 0.42,
                             SgsTheme.font.caption * 2.4 * Math.max(1, Math.ceil(root.cardOpts.length / 3)))
            spacing: SgsTheme.size("gapSm")

            Repeater {
                model: root.cardOpts

                delegate: Rectangle {
                    readonly property int optIndex: Number(modelData)
                    readonly property bool on: root.cardOn(optIndex)
                    width: Math.max(SgsTheme.size("gapXl") * 3,
                                    cardTxt.implicitWidth + SgsTheme.size("gapMd") * 2)
                    height: SgsTheme.font.caption * 2.2
                    radius: SgsTheme.radius.sm
                    color: on ? SgsTheme.color.bgControl : "transparent"
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: on ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                    Text {
                        id: cardTxt
                        anchors.centerIn: parent
                        text: root.cardText(optIndex)
                        color: on ? SgsTheme.color.textGold : SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        enabled: !root.timedOut
                        onClicked: root.toggleCard(optIndex)
                    }
                }
            }
        }

        // 第二段：目标
        Text {
            width: parent.width
            text: "② 选目标"
            color: root.pickedTargets.length > 0 ? SgsTheme.color.textGold
                                                 : SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
        Flow {
            width: parent.width
            spacing: SgsTheme.size("gapSm")

            Repeater {
                model: root.seats

                delegate: Rectangle {
                    readonly property int seat: Number(modelData)
                    readonly property bool on: root.pickedTargets.indexOf(seat) >= 0
                    width: Math.max(SgsTheme.size("badgeSize") * 2,
                                    seatLabel.implicitWidth + SgsTheme.size("gapMd") * 2)
                    height: SgsTheme.font.caption * 2.2
                    radius: SgsTheme.radius.pill
                    color: on ? SgsTheme.color.bgControl : "transparent"
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: on ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                    Text {
                        id: seatLabel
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
    }
}
