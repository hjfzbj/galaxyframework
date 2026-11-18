// qml/fx/PindianFx.qml —— EVT_PINDIAN(11)：拼点（UI 方案书 10.1 第 11 行 / 10.3.6 预留）
//
// ★★服务端**零产生点**（sgs_core 无拼点实现，10.3.6 已登记 S-3）：本组件按协议预留，
//   只有 Mock 推 EVT_PINDIAN 或将来服务端补上才会出现；真实对局里不出现**不判 FAIL**。
// ★表现：双方各一张牌并排（A 左 B 右）+ 中间「VS」+ 胜者座位金框高亮 +「X 号位拼点获胜」。
// ★牌源：em.card（A，decode 已有）+ em.cardB（B，C++ 展示层补键）；查不到显牌背。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    function play(em) {
        var a = Number(em.seat);
        var b = Number(em.target);
        var winner = Number(em.value);

        // 牌面：A 取 em.cardNameCn/cardCode，B 取 em.cardBNameCn/cardBCode
        // （C++ 展示层按静态牌库解好）；缺失侧显牌背，不猜。
        var aNm = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
        var aCd = String(em.cardCode === undefined || em.cardCode === null ? "" : em.cardCode);
        var bNm = String(em.cardBNameCn === undefined || em.cardBNameCn === null ? "" : em.cardBNameCn);
        var bCd = String(em.cardBCode === undefined || em.cardBCode === null ? "" : em.cardBCode);
        cardA.setCard((aNm.length > 0 || aCd.length > 0) ? ({ nameCn: aNm, code: aCd }) : null);
        cardB.setCard((bNm.length > 0 || bCd.length > 0) ? ({ nameCn: bNm, code: bCd }) : null);

        var who = (root.host && typeof root.host.seatName === "function")
                  ? String(root.host.seatName(winner)) : (String(winner + 1) + " 号位");
        title.text = (winner >= 0) ? (who + " 拼点获胜") : "拼点";
        if (winner >= 0)
            winFlash.flash(root.boxX, root.boxY, box.width, box.height, "gold", root.reduceMotion);

        box.visible = true;
        if (root.reduceMotion) { box.opacity = 1.0; hideTimer.restart(); return; }
        fadeIn.restart();
        hideTimer.restart();
    }

    property real boxX: box.x
    property real boxY: box.y

    Item {
        id: box
        objectName: "sgs.fx.pindian"
        visible: false
        opacity: 0.0
        x: Math.round((root.width - width) / 2)
        y: Math.round(root.height * 0.34)
        width: cardA.width * 2 + SgsTheme.dp(56)
        height: cardA.height + SgsTheme.dp(36)

        Rectangle {
            anchors.fill: parent
            radius: SgsTheme.radius.md
            color: SgsTheme.color.bgPanel
            opacity: 0.85
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim
        }

        FxCardSlot {
            id: cardA
            w: SgsTheme.dp(46)
            h: SgsTheme.dp(46) / SgsTheme.ratio.card
            anchors.left: parent.left
            anchors.leftMargin: SgsTheme.dp(8)
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            anchors.centerIn: parent
            text: "VS"
            color: SgsTheme.fx.gold
            font.pixelSize: SgsTheme.font.caption
            font.bold: true
        }

        FxCardSlot {
            id: cardB
            w: SgsTheme.dp(46)
            h: SgsTheme.dp(46) / SgsTheme.ratio.card
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.dp(8)
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.dp(1)
            text: "拼点"
            color: SgsTheme.color.textGold
            font.pixelSize: SgsTheme.font.micro
        }
    }

    FxSeatFlash { id: winFlash }

    NumberAnimation {
        id: fadeIn
        target: box
        property: "opacity"
        from: 0.0; to: 1.0
        duration: Math.max(1, 200)
    }

    Timer {
        id: hideTimer
        interval: 1600
        repeat: false
        onTriggered: { box.visible = false; box.opacity = 0.0; }
    }
}
