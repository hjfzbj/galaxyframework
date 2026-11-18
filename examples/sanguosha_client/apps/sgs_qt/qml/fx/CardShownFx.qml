// qml/fx/CardShownFx.qml —— EVT_CARD_SHOWN(18)：展示牌阵列浮层（UI 方案书 10.1 第 18 行 / 10.3.1）
//
// ★表现：中央区横向牌阵列（最多 5 张，超出显示「+N」）+ 「X 号位展示 N 张牌」。
//   五谷丰登、观星、遗计等公开/半公开展示都走这一条事件码。
// ★牌面由 host.cardDesc(rawId) 查静态牌库（纯展示查表）；查不到显牌背 +「?」，
//   **绝不编造牌名**（8.11.9）。位图零使用（CardFrame 自绘，3.5）。
// ★固定 5 个槽位（不用 Repeater），避免动态建树；1.4s 后整体淡出。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../components"

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    property int shownCount: 0
    property string caption: ""

    readonly property var slots: [c0, c1, c2, c3, c4]
    readonly property real cardW: SgsTheme.dp(46)
    readonly property real cardH: root.cardW / SgsTheme.ratio.card

    function play(em) {
        var list = (em.cards && em.cards.length !== undefined) ? em.cards : [];
        if (list.length === 0) return;

        var n = list.length;
        root.shownCount = n;
        var who = (root.host && typeof root.host.seatName === "function")
                  ? String(root.host.seatName(Number(em.seat))) : (String(Number(em.seat) + 1) + " 号位");
        root.caption = who + " 展示 " + n + " 张牌";

        for (var i = 0; i < root.slots.length; ++i) {
            var slot = root.slots[i];
            if (i >= Math.min(n, 5)) { slot.visible = false; continue; }
            // 牌面文字来自 em.cardNames / em.cardCodes（C++ 展示层按静态牌库解好，
            // 与 cards 等长）；缺失就显牌背，不猜。
            var nm = String(em.cardNames && em.cardNames[i] ? em.cardNames[i] : "");
            var cd = String(em.cardCodes && em.cardCodes[i] ? em.cardCodes[i] : "");
            slot.setCard((nm.length > 0 || cd.length > 0) ? ({ nameCn: nm, code: cd }) : null);
            slot.visible = true;
        }
        moreTag.visible = n > 5;
        moreTag.text = n > 5 ? ("+" + (n - 5)) : "";

        panelBox.visible = true;
        if (root.reduceMotion) { panelBox.opacity = 1.0; hideTimer.restart(); return; }
        fadeIn.restart();
        hideTimer.restart();
    }

    // 阵列容器（背景仅一条暗带，不压座位）
    Item {
        id: panelBox
        objectName: "sgs.fx.cardShown"
        visible: false
        opacity: 0.0
        x: (root.width - width) / 2
        y: root.height * 0.36
        width: Math.min(5, Math.max(1, root.shownCount)) * root.cardW
               + Math.max(0, Math.min(5, root.shownCount) - 1) * SgsTheme.dp(8)
               + SgsTheme.dp(24)
        height: root.cardH + SgsTheme.dp(40)

        Rectangle {
            anchors.fill: parent
            radius: SgsTheme.radius.md
            color: SgsTheme.color.bgPanel
            opacity: 0.82
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim
        }

        // ★5 个固定槽位（不用 Repeater，避免动态建树）
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            y: SgsTheme.dp(8)
            spacing: SgsTheme.dp(8)

            FxCardSlot { id: c0; w: root.cardW; h: root.cardH }
            FxCardSlot { id: c1; w: root.cardW; h: root.cardH }
            FxCardSlot { id: c2; w: root.cardW; h: root.cardH }
            FxCardSlot { id: c3; w: root.cardW; h: root.cardH }
            FxCardSlot { id: c4; w: root.cardW; h: root.cardH }
        }

        Text {
            id: moreTag
            visible: false
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: SgsTheme.dp(2)
            text: ""
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.micro
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.dp(2)
            text: root.caption
            color: SgsTheme.color.textGold
            font.pixelSize: SgsTheme.font.caption
        }
    }

    NumberAnimation {
        id: fadeIn
        target: panelBox
        property: "opacity"
        from: 0.0; to: 1.0
        duration: Math.max(1, 200)
        easing.type: Easing.OutQuad
    }

    Timer {
        id: hideTimer
        interval: 1400
        repeat: false
        onTriggered: { panelBox.visible = false; panelBox.opacity = 0.0; }
    }
}
