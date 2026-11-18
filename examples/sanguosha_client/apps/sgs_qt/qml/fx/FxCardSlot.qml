// qml/fx/FxCardSlot.qml —— 展示牌阵列里的一个牌位（UI 方案书 10.1 第 18 行）
//
// ★只负责"一张牌长什么样"：有牌面 → CardFrame；查不到 → 牌背 +「?」（绝不编造）。
// ★固定尺寸由调用方给（w/h），本组件不做几何推断。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../components"

Item {
    id: root

    property real w: SgsTheme.dp(46)
    property real h: root.w / SgsTheme.ratio.card
    // cardDesc(rawId) 的结构：{ nameCn, code, suit, rank, cardType }
    property var desc: null

    width: root.w
    height: root.h

    function setCard(d) {
        root.desc = d || null;
    }

    readonly property bool known: {
        if (!root.desc) return false;
        var cn = String(root.desc.nameCn === undefined || root.desc.nameCn === null ? "" : root.desc.nameCn);
        var cd = String(root.desc.code === undefined || root.desc.code === null ? "" : root.desc.code);
        return cn.length > 0 || cd.length > 0;
    }

    CardFrame {
        anchors.fill: parent
        visible: root.known
        nameCn: root.known && root.desc ? String(root.desc.nameCn || "") : ""
        code: root.known && root.desc ? String(root.desc.code || "") : ""
        suit: root.known && root.desc ? Number(root.desc.suit || 0) : 0
        rank: root.known && root.desc ? Number(root.desc.rank || 0) : 0
        cardType: root.known && root.desc ? Number(root.desc.cardType || 0) : 0
        selectable: false
        selected: false
    }

    CardBack {
        anchors.fill: parent
        visible: !root.known
        emblem: "?"
    }
}
