// qml/fx/PhaseFx.qml —— EVT_PHASE_CHANGE(2)：阶段前进（UI 方案书 10.1 第 2 行 / 10.3.1）
//
// ★表现：中央区上方一行「进入 · 出牌阶段」轻提示，入场 240ms 后随事件队列淡出；
//   `skill` 非空时改文案为「【X】跳过该阶段」（10.1 第 2 行原文）。
// ★阶段中文名只查 js/i18n.js::phaseName（唯一出处），不在本文件写 switch 数字分支。
// ★座位卡的阶段光效（PhaseGlowLabel / SeatTimerBar）由 gameClient.phaseId 驱动，
//   本组件不重复常驻，只在切换瞬间做提示。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/i18n.js" as I18n

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    // 锚点（表现层坐标）：默认落在 stage 上沿中心；拿不到几何时退化为水平居中 + 顶部 6dp
    property real anchorCx: -1
    property real anchorY: -1

    // phaseId（0..5）+ 导致本次变更的技能 id（空 = 正常推进）
    function play(phaseId, skillId) {
        var nm = I18n.phaseName(Number(phaseId));
        if (nm.length === 0) return;                 // 未登记阶段号：不显示、不报错
        var sk = String(skillId === undefined || skillId === null ? "" : skillId);
        var skCn = "";
        if (sk.length > 0 && root.host && typeof root.host.skillName === "function")
            skCn = String(root.host.skillName(sk));

        label.text = (skCn.length > 0)
                     ? ("【" + skCn + "】跳过" + nm + "阶段")
                     : ("进入 · " + nm + "阶段");
        // 10.1 第 2 行：提示在「中央区上方」——坐标只问 host，不在本文件算布局
        var p = (root.host && typeof root.host.stageTopCenter === "function")
                ? root.host.stageTopCenter() : null;
        if (p) { root.anchorCx = Number(p.x); root.anchorY = Number(p.y); }
        label.visible = true;

        if (root.reduceMotion) { label.opacity = 1.0; hideTimer.restart(); return; }
        fadeIn.restart();
        hideTimer.restart();
    }

    Text {
        id: label
        objectName: "sgs.fx.phaseText"
        // ★不用 anchors：根 Item 尺寸随表现层变化，anchors 会在动画期间抖；
        //   显式 x/y 绑定 + implicitWidth 反算居中，文字变长也不会跑偏。
        x: root.anchorCx >= 0
           ? Math.round(root.anchorCx - implicitWidth / 2)
           : Math.round((root.width - implicitWidth) / 2)
        y: root.anchorY >= 0 ? Math.round(root.anchorY) : SgsTheme.dp(6)
        visible: false
        text: ""
        color: SgsTheme.color.textGold
        font.pixelSize: SgsTheme.font.title
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
        opacity: 0.0
    }

    NumberAnimation {
        id: fadeIn
        target: label
        property: "opacity"
        from: 0.0; to: 1.0
        duration: Math.max(1, 240)
        easing.type: Easing.OutQuad
    }
    NumberAnimation {
        id: fadeOut
        target: label
        property: "opacity"
        from: 1.0; to: 0.0
        duration: Math.max(1, 240)
    }

    Timer {
        id: hideTimer
        interval: 1100
        repeat: false
        onTriggered: {
            if (root.reduceMotion) { label.visible = false; label.opacity = 0.0; return; }
            fadeOut.restart();
            hideDone.restart();
        }
    }
    Timer {
        id: hideDone
        interval: Math.max(1, 240)
        repeat: false
        onTriggered: { label.visible = false; label.opacity = 0.0; }
    }
}
