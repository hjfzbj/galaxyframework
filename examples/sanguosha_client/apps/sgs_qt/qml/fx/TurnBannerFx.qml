// qml/fx/TurnBannerFx.qml —— 本人回合横幅「你的回合 · 出牌阶段」（UI 方案书 8.6.1 / 10.3.3）
//
// ★从 GamePage 内联块抽出（10.3.3 要求 fx/ 目录承担全部对局表演）；语义零改动：
//   只在 EVT_TURN_CHANGE(1) 且 turnSeat == 本人时出现，≤600ms 入场后自动淡出，
//   **不占常驻布局**、不改任何座位几何（8.1.4 基准表零改动）。
// ★阶段名查 js/i18n.js::phaseName（唯一出处），不写数字 switch。
// ★属性动画只改 opacity（3.7.4），reduceMotion 直接跳终态。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/i18n.js" as I18n

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    // 当前阶段（由页面在播放时传入；��传 = 只显示「你的回合」）
    property int phaseId: -1
    property real fade: 0.0

    objectName: "sgs.turnBanner"

    // 几何：优先用页面注入的横幅位（infoBar 高度），否则按主题间距兜底
    readonly property var box: (root.host && typeof root.host.bannerRect === "function")
                               ? root.host.bannerRect() : null

    width: parent ? parent.width : 0
    height: (box && box.h > 0) ? box.h : SgsTheme.dp(40)
    y: (box && box.h > 0) ? box.y : 0
    z: 15
    opacity: fade
    visible: fade > 0.01

    function play(phase) {
        root.phaseId = Number(phase);
        fade = 1.0;
        hideTimer.restart();
    }

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgBase2
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
    }

    Text {
        anchors.centerIn: parent
        text: {
            var nm = I18n.phaseName(root.phaseId);
            return nm.length > 0 ? ("你的回合 · " + nm + "阶段") : "你的回合";
        }
        color: SgsTheme.color.goldBright
        font.pixelSize: SgsTheme.font.title
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
    }

    // ★判据 V8-6.1 的落点：入场/淡出都是 fade 的属性动画
    Behavior on fade {
        NumberAnimation {
            duration: root.reduceMotion ? 0 : 240
            easing.type: Easing.OutQuad
        }
    }

    Timer {
        id: hideTimer
        interval: 1400
        repeat: false
        onTriggered: root.fade = 0.0
    }
}
