// qml/ask/RespondPanel.qml —— AskType 6/7/8/9/10/11 响应类（方案书 9.2 第 7–12 行）
//
// ★六类共用：都是「从 options 里选可用的响应牌（闪 / 杀 / 桃 / 无懈）或放弃」。
//   options 由服务端给出（含转化技项），本面板**不判断**是否有牌可出。
// ★转化技（【倾国】【龙胆】）的 viewas_skill 必须在选项上显示出来，
//   否则玩家不知道自己在用哪张当闪；回传由 buildAnswer() 原样带上（9.3 第 3 条）。
// ★「不响应」提交空应答（chosen_indices=[] 且无 cards）—— 与服务端「放弃」同义；
//   它不是「取消」按钮（取消只清本地选择，不发应答，8.8.2）。
// ★★布局约束（实测，勿再改回纵向列表 + 底部按钮）：浮层内可用内容区只有约 93dp
//   —— 8.1.1 定 h=clamp(0.34·centerH,160,220)，1280×800 下 centerH≈470 故一直贴 160 下限，
//   扣掉 GiltFrame 双层边框、工厂边距与骨架标题行后剩 ~93dp。
//   「标签 + 纵向 N 行牌 + 底部按钮」需要 23.4+2×28.8+36+间距 ≈ 125dp，必然裁掉第 2 张牌
//   （2026-11-16 实测 type=6 第二张「闪」整行不可见、按钮被裁）。
//   故：①「不响应」并入表头行右侧（省 40dp）；② 响应牌改为横向胶囊（省 N×28.8dp），
//   与本目录 AskCardTargetPanel 的胶囊同一款式；③ 选项多时内容区竖向可滚，不静默裁切。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "ask_answer.js" as AskAnswer

AskPanelBase {
    id: root

    signal toggleCard(int optionIndex)
    signal refuse()

    readonly property var opts: (root.ask && root.ask.options) ? root.ask.options : []
    readonly property var picked: (root.sel && root.sel.cards) ? root.sel.cards : []
    // ★9.2：需要什么牌 / 需几张，全部由 ask_answer.js 的映射表给出
    //   （respondHeadline）。本面板**不写** switch(type) —— 否则「QML 内零 type 数值分支」
    //   在 6 个响应类型上破口，加一类响应就得改本文件。
    readonly property string headline: AskAnswer.respondHeadline(root.ask)
    // ★D9-14：服务端对 9（自救）/ 10（救他人）下发同一个 prompt key `dying_peach`
    //   （sgs_core/src/engine.cpp:978），i18n 文案是「救回自己」→ 救队友时标题反向。
    //   映射表对 victim 类返回整句覆盖标题；自救仍走 i18n。
    captionOverride: AskAnswer.respondCaption(root.ask)

    function isPicked(o) {
        if (!o || !o.card || o.card.id === undefined) return false;
        for (var i = 0; i < root.picked.length; ++i)
            if (root.picked[i] && Number(root.picked[i].id) === Number(o.card.id)) return true;
        return false;
    }

    function cardText(o, i) {
        if (!o || !o.card) return "第 " + (i + 1) + " 张";
        var name = (o.card.nameCn !== undefined && String(o.card.nameCn).length > 0)
                   ? String(o.card.nameCn) : ("第 " + (i + 1) + " 张");
        if (o.viewas_skill !== undefined && String(o.viewas_skill).length > 0)
            name += "（转化：" + String(o.viewas_skill) + "）";
        return name;
    }

    Item {
        anchors.fill: parent

        // ---- 表头行：需要什么牌（左） + 不响应（右）----
        Item {
            id: headRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: refuseBtn.height

            Text {
                id: kindText
                anchors.left: parent.left
                anchors.right: refuseBtn.left
                anchors.rightMargin: SgsTheme.size("gapSm")
                anchors.verticalCenter: parent.verticalCenter
                text: root.headline
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                elide: Text.ElideRight
            }

            GiltButton {
                id: refuseBtn
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: "不响应"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: !root.timedOut
                onClicked: root.refuse()
            }
        }

        // ---- 响应牌：横向胶囊，一行放不下即换行；再多则纵向滚动 ----
        Flickable {
            id: chipArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: headRow.bottom
            anchors.topMargin: SgsTheme.size("gapXs")
            anchors.bottom: parent.bottom
            clip: true
            contentHeight: chipFlow.height
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick

            Flow {
                id: chipFlow
                width: chipArea.width
                spacing: SgsTheme.size("gapSm")

                Repeater {
                    model: root.opts

                    delegate: Rectangle {
                        readonly property bool on: root.isPicked(modelData)
                        width: Math.max(SgsTheme.size("gapXl") * 2,
                                        chipTxt.implicitWidth + SgsTheme.size("gapMd") * 2)
                        height: SgsTheme.font.caption * 2.2
                        radius: SgsTheme.radius.sm
                        color: on ? SgsTheme.color.bgControl : "transparent"
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        border.color: on ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                        Text {
                            id: chipTxt
                            anchors.centerIn: parent
                            text: root.cardText(modelData, index)
                            color: parent.on ? SgsTheme.color.textGold : SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.caption
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            enabled: !root.timedOut
                            onClicked: root.toggleCard(index)
                        }
                    }
                }
            }
        }
    }
}
