// qml/fx/DyingTaoFx.qml —— EVT_DYING(8)：濒死求桃视觉（UI 方案书 3.7.2 / 10.3.1 五步序列）
//
// ★表现（属性动画，零位图）：
//   ① 四条边缘半透明暗红呼吸（全屏边缘渐晕的廉价等价，3.7.1 允许"2 层半透明矩形"）；
//   ② 中央上方「X 号位濒死 · 求桃」书法字；
//   ③ 被询问者 → 濒死座位的纯金求桃线由页面 TargetLineLayer 画（它已有 variant="tao"），
//      本组件不重复画线（避免两条线并存，10.3.4 A「每次换人重画」只有一处实现）。
// ★**不显示求桃顺序表**：服务端不下发 dying_.order（10.3.1 明文），只显当前濒死者。
// ★结束条件：EVT_DEATH(9) 或 EVT_RECOVER(7) 到达（由 EventFxLayer 调 stop()）。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    property int dyingSeat: -1
    property bool active: false

    function play(seat) {
        root.dyingSeat = Number(seat);
        root.active = true;
        label.text = (root.host && typeof root.host.seatName === "function")
                     ? (String(root.host.seatName(Number(seat))) + "濒死 · 求桃")
                     : ("濒死 · 求桃");
        label.visible = true;
        edges.visible = true;
        // 10.1 第 8 行「座位描边闪烁」：原实现只有全屏边缘呼吸，濒死座位本体没有任何
        // 标记 —— 8 人局里玩家看不出**是谁**在濒死（文字只写座位号）。这里给该座位
        // 钉一圈持续呼吸的朱砂描边（属性动画只改 opacity，零 Glow）。
        _pinSeatRing(Number(seat));
        if (root.reduceMotion) {
            edges.opacity = 0.6;
            seatRing.opacity = 0.85;
            return;
        }
        breath.restart();
        seatBreath.restart();
    }

    function stop() { stopWith(false); }

    // ⑤ 全员放弃 → 桃形碎裂 → DeathFx 接阵亡（10.3.1）
    // ★为什么要显式区分成功/放弃：求桃成功时「桃」应该消失得干净，放弃时才需要
    //   "碎裂"这一下给玩家一个"救不回来了"的终结感；两者不区分就丢掉了官方这一步。
    function stopWith(shatter) {
        if (shatter === true && root.active && root.dyingSeat >= 0) _shatter();
        root.active = false;
        root.dyingSeat = -1;
        breath.stop();
        seatBreath.stop();
        seatRing.visible = false;
        seatRing.opacity = 0.0;
        label.visible = false;
        edges.visible = false;
        edges.opacity = 0.0;
    }

    function _pinSeatRing(seat) {
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(seat) : null;
        if (r === null || r.w <= 0) { seatRing.visible = false; return; }
        seatRing.x = r.x - SgsTheme.dp(2);
        seatRing.y = r.y - SgsTheme.dp(2);
        seatRing.width = r.w + SgsTheme.dp(4);
        seatRing.height = r.h + SgsTheme.dp(4);
        seatRing.visible = true;
    }

    // 碎裂：一个「桃」字放大 1→1.5 同时淡出（200ms，纯属性动画、零位图）
    function _shatter() {
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(root.dyingSeat) : null;
        if (r === null || r.w <= 0) return;
        shatter.text = "桃";
        shatter.x = r.x + r.w / 2 - shatter.width / 2;
        shatter.y = r.y + r.h * 0.34 - shatter.height / 2;
        shatter.opacity = 1.0;
        shatter.scale = 1.0;
        shatter.visible = true;
        if (root.reduceMotion) { shatter.visible = false; return; }
        shatterAnim.restart();
    }

    // ---- ①-0 濒死座位描边呼吸（10.1 第 8 行「座位描边闪烁」）----
    Rectangle {
        id: seatRing
        objectName: "sgs.fx.dyingRing"
        visible: false
        z: 3
        color: "transparent"
        radius: SgsTheme.radius.md
        border.width: Math.max(2, Math.round(SgsTheme.size("borderThick")))
        border.color: SgsTheme.fx.dying
        opacity: 0.0
    }
    SequentialAnimation {
        id: seatBreath
        loops: Animation.Infinite
        NumberAnimation { target: seatRing; property: "opacity"; from: 0.95; to: 0.35
                          duration: Math.max(1, SgsTheme.anim.breath > 0 ? SgsTheme.anim.breath : 700)
                          easing.type: Easing.InOutQuad }
        NumberAnimation { target: seatRing; property: "opacity"; from: 0.35; to: 0.95
                          duration: Math.max(1, SgsTheme.anim.breath > 0 ? SgsTheme.anim.breath : 700)
                          easing.type: Easing.InOutQuad }
    }

    // ---- ① 四条边缘暗红渐晕（4 个半透明矩形，非全屏遮罩，不吃交互）----
    Item {
        id: edges
        anchors.fill: parent
        visible: false
        opacity: 0.0

        Rectangle { anchors.left: parent.left;   anchors.top: parent.top
                    anchors.bottom: parent.bottom; width: SgsTheme.dp(10)
                    color: SgsTheme.fx.dying; opacity: 0.35 }
        Rectangle { anchors.right: parent.right; anchors.top: parent.top
                    anchors.bottom: parent.bottom; width: SgsTheme.dp(10)
                    color: SgsTheme.fx.dying; opacity: 0.35 }
        Rectangle { anchors.left: parent.left; anchors.right: parent.right
                    anchors.top: parent.top; height: SgsTheme.dp(8)
                    color: SgsTheme.fx.dying; opacity: 0.30 }
        Rectangle { anchors.left: parent.left; anchors.right: parent.right
                    anchors.bottom: parent.bottom; height: SgsTheme.dp(8)
                    color: SgsTheme.fx.dying; opacity: 0.30 }
    }

    SequentialAnimation {
        id: breath
        loops: Animation.Infinite
        NumberAnimation { target: edges; property: "opacity"; from: 1.0; to: 0.45
                          duration: Math.max(1, SgsTheme.anim.breath > 0 ? SgsTheme.anim.breath : 700)
                          easing.type: Easing.InOutQuad }
        NumberAnimation { target: edges; property: "opacity"; from: 0.45; to: 1.0
                          duration: Math.max(1, SgsTheme.anim.breath > 0 ? SgsTheme.anim.breath : 700)
                          easing.type: Easing.InOutQuad }
    }

    // ---- ② 中央上方书法字 ----
    Text {
        id: label
        objectName: "sgs.fx.dyingText"
        visible: false
        anchors.horizontalCenter: parent.horizontalCenter
        y: SgsTheme.dp(4)
        text: ""
        color: SgsTheme.fx.dying
        font.pixelSize: SgsTheme.font.title
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
    }

    // ---- ⑤ 桃形碎裂（放弃求桃的终结表现）----
    Text {
        id: shatter
        objectName: "sgs.fx.taoShatter"
        visible: false
        text: "桃"
        color: SgsTheme.fx.tao
        font.pixelSize: SgsTheme.font.title
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
        opacity: 0.0
    }
    ParallelAnimation {
        id: shatterAnim
        NumberAnimation { target: shatter; property: "scale"; from: 1.0; to: 1.5
                          duration: 200; easing.type: Easing.OutQuad }
        NumberAnimation { target: shatter; property: "opacity"; from: 1.0; to: 0.0
                          duration: 200; easing.type: Easing.InQuad }
        ScriptAction { script: shatter.visible = false }
    }
}
