// qml/fx/FxSeatFlash.qml —— 座位矩形一次性闪烁（UI 方案书 10.1 第 4/5 行）
//
// ★只做"一圈描边淡入淡出"：目标被使用时闪一下、受伤时闪一下共用。
// ★属性动画只有 opacity（3.7.4 白名单）；零 Glow / 零位图。
// ★reduceMotion：不闪（直接不可见），由文字/数值变化承担信息。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string scheme: "sha"

    readonly property color tint: {
        switch (root.scheme) {
        case "sha":    return SgsTheme.fx.sha;
        case "shan":   return SgsTheme.fx.shan;
        case "tao":    return SgsTheme.fx.tao;
        case "jiu":    return SgsTheme.fx.jiu;
        case "wuxie":  return SgsTheme.fx.wuxie;
        case "judge":  return SgsTheme.fx.judge;
        case "dying":  return SgsTheme.fx.dying;
        case "skill":  return SgsTheme.fx.skill;
        default:       return SgsTheme.fx.gold;
        }
    }

    function flash(x, y, w, h, scheme, reduceMotion) {
        root.scheme = String(scheme);
        if (reduceMotion) { box.visible = false; return; }
        box.x = x - SgsTheme.dp(2);
        box.y = y - SgsTheme.dp(2);
        box.width = w + SgsTheme.dp(4);
        box.height = h + SgsTheme.dp(4);
        box.visible = true;
        box.opacity = 0.0;
        anim.restart();
    }

    Rectangle {
        id: box
        visible: false
        color: "transparent"
        radius: SgsTheme.radius.md
        border.width: Math.max(2, Math.round(SgsTheme.size("borderThick")))
        border.color: root.tint
        opacity: 0.0
    }

    SequentialAnimation {
        id: anim
        NumberAnimation { target: box; property: "opacity"; from: 0.0; to: 0.85
                          duration: Math.max(1, 90); easing.type: Easing.OutQuad }
        NumberAnimation { target: box; property: "opacity"; from: 0.85; to: 0.0
                          duration: Math.max(1, 210); easing.type: Easing.InQuad }
        ScriptAction { script: box.visible = false }
    }
}
