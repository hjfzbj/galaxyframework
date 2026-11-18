// qml/fx/CardFlyAnim.qml —— 通用"卡牌飞行"动画（UI 方案书 10.3.3 / 10.3.4 C）
//
// ★用途：牌堆 → 手牌（摸牌）、手牌 → 弃牌堆（弃牌）、来源 → 目标（拿牌/出牌）。
//   一次只飞一张（多张由调用方按 60ms 错位排队），避免同帧几十个 Item 抖动。
// ★实现：**两段线性 x/y 属性动画**（3.7.4 白名单），不用 PathAnimation、不用粒子；
//   牌面本体是 `CardBack`（自绘牌背 + 角标），零位图。
// ★reduceMotion：不飞，直接 finished()（10.3.2 第 5 条）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../components"

Item {
    id: root

    property bool reduceMotion: false
    property bool running: false
    // 兜底尺寸：调用方不传时按 3.5 牌宽比算
    property real cardW: SgsTheme.dp(44)
    property real cardH: root.cardW / SgsTheme.ratio.card

    signal finished()

    // 从 (x1,y1) 中心 飞向 (x2,y2) 中心；emblem 为牌背角标（"?" 或 牌名首字）
    function fly(x1, y1, x2, y2, w, h, emblem) {
        var cw = (w !== undefined && Number(w) > 0) ? Number(w) : root.cardW;
        var ch = (h !== undefined && Number(h) > 0) ? Number(h) : (cw / SgsTheme.ratio.card);
        card.width = cw;
        card.height = ch;
        card.x = Number(x1) - cw / 2;
        card.y = Number(y1) - ch / 2;
        card.emblem = (emblem === undefined || emblem === null) ? "?" : String(emblem);
        card.visible = true;

        if (root.reduceMotion) {
            card.visible = false;
            root.finished();
            return;
        }
        root.running = true;
        moveX.stop(); moveY.stop(); fadeOutAnim.stop();
        card.opacity = 0.95;
        moveX.from = card.x; moveX.to = Number(x2) - cw / 2;
        moveY.from = card.y; moveY.to = Number(y2) - ch / 2;
        moveX.restart(); moveY.restart();
        doneTimer.restart();
    }

    function stop() {
        moveX.stop(); moveY.stop(); fadeOutAnim.stop(); doneTimer.stop();
        root.running = false;
        card.visible = false;
    }

    CardBack {
        id: card
        visible: false
        opacity: 0.95
    }

    NumberAnimation {
        id: moveX
        target: card
        property: "x"
        duration: Math.max(1, SgsTheme.anim.drawFly > 0 ? SgsTheme.anim.drawFly : 200)
        easing.type: Easing.OutQuad
    }
    NumberAnimation {
        id: moveY
        target: card
        property: "y"
        duration: Math.max(1, SgsTheme.anim.drawFly > 0 ? SgsTheme.anim.drawFly : 200)
        easing.type: Easing.OutQuad
    }
    NumberAnimation {
        id: fadeOutAnim
        target: card
        property: "opacity"
        to: 0.0
        duration: Math.max(1, 120)
    }

    Timer {
        id: doneTimer
        interval: Math.max(1, (SgsTheme.anim.drawFly > 0 ? SgsTheme.anim.drawFly : 200))
        repeat: false
        onTriggered: {
            root.running = false;
            fadeOutAnim.restart();
            card.visible = false;
            root.finished();
        }
    }
}
