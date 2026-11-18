// qml/fx/TurnFx.qml —— EVT_TURN_CHANGE(1)：回合高亮转移 + 轻动画（UI 方案书 10.1 第 1 行 / 10.3.1）
//
// ★只画"一圈脉冲描边"：座位卡自身的高亮（TurnRing / SeatTurnStrip）由
//   gameClient.turnSeat 驱动，本组件只负责那一刻的**入场提示**，不重复常亮态。
// ★属性动画只有 scale/opacity（3.7.4 白名单），零 Glow / 零位图。
// ★不吃鼠标（父层 enabled:false 已保证），不占常驻布局：环只在播放期可见。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    function play(seat) {
        var n = Number(seat);
        if (isNaN(n) || n < 0) return;
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(n) : null;
        if (!r || r.w <= 0 || r.h <= 0) return;

        ring.x = r.x - SgsTheme.dp(3);
        ring.y = r.y - SgsTheme.dp(3);
        ring.width = r.w + SgsTheme.dp(6);
        ring.height = r.h + SgsTheme.dp(6);
        ring.visible = true;

        if (root.reduceMotion) {          // 10.3.2 第 5 条：只做状态变更
            ring.opacity = 0.9;
            ring.scale = 1.0;
            hideTimer.restart();
            return;
        }
        pulse.restart();
        hideTimer.restart();
    }

    Rectangle {
        id: ring
        objectName: "sgs.fx.turnRing"
        visible: false
        color: "transparent"
        radius: SgsTheme.radius.md
        border.width: Math.max(2, Math.round(SgsTheme.size("borderThick")))
        border.color: SgsTheme.color.goldBright
        opacity: 0.0
        scale: 1.0
    }

    SequentialAnimation {
        id: pulse
        ParallelAnimation {
            NumberAnimation { target: ring; property: "opacity"; from: 0.0; to: 0.95
                              duration: Math.max(1, SgsTheme.anim.turn / 2); easing.type: Easing.OutQuad }
            NumberAnimation { target: ring; property: "scale"; from: 0.94; to: 1.03
                              duration: Math.max(1, SgsTheme.anim.turn); easing.type: Easing.OutQuad }
        }
        ParallelAnimation {
            NumberAnimation { target: ring; property: "opacity"; from: 0.95; to: 0.55
                              duration: Math.max(1, SgsTheme.anim.turn / 2) }
            NumberAnimation { target: ring; property: "scale"; from: 1.03; to: 1.0
                              duration: Math.max(1, SgsTheme.anim.turn / 2) }
        }
    }

    Timer {
        id: hideTimer
        interval: 600
        repeat: false
        onTriggered: { ring.visible = false; ring.opacity = 0.0; }
    }
}
