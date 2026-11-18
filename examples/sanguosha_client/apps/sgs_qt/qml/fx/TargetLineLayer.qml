// qml/fx/TargetLineLayer.qml —— 官方出牌指示线（UI 方案书 8.9 / 10.3.4，零位图）
//
// ★静态路径只算一次：lines[] 变化时 requestPaint()，动画**只改 opacity**（10.3.4 A/C）。
// ★草稿态：选牌/选目标中，朱砂 2dp 虚线（dash 6/4）、无箭头；目标集合只取
//   queryLegalTargets() 的返回值，本层不算规则（8.9 红线）。
// ★确认态：EVT_CARD_USE 后 3dp 朱砂外层 + 1dp 古铜金内芯 + 末端自绘三角箭头；
//   多目标**分叉指向全部目标**（同批一起生长），不是只连第一个（10.3.4 A）。
// ★拿牌/拆牌 reason=steal/gain 反向箭头；濒死求桃纯金 2dp + 桃形端点。
// ★z=20 与 EventFxLayer 同层，enabled:false 不吃鼠标，不占常驻布局。
// ★二次贝塞尔控制点向 stage 中心偏移 0.12·centerW，避免穿过武将立绘脸部。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    // 每项：{ x1,y1,x2,y2, draft:bool, variant:"normal"|"steal"|"tao" }
    property var lines: []
    property point bendAt: Qt.point(0, 0)      // stage 中心（父级注入）
    property real bendOffset: 0                 // 0.12·centerW
    property bool shown: false
    property bool reduceMotion: false

    z: 20
    enabled: false                            // ★不吃鼠标（V8-35）
    opacity: 0

    onShownChanged: {
        if (root.reduceMotion) { root.opacity = root.shown ? 1.0 : 0.0; return; }
        if (root.shown) { fadeOut.stop(); fadeIn.start(); }
        else { fadeIn.stop(); fadeOut.start(); }
    }
    NumberAnimation {
        id: fadeIn
        target: root; property: "opacity"; to: 1.0
        duration: 180                          // 10.3.4：确认态 180ms 生长
        easing.type: Easing.OutQuad
    }
    NumberAnimation {
        id: fadeOut
        target: root; property: "opacity"; to: 0.0
        duration: 240                          // 10.3.4：命中后 240ms 消散
        easing.type: Easing.InQuad
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        onPaint: root.paintLines(getContext("2d"))
    }
    onLinesChanged: canvas.requestPaint()
    onBendAtChanged: canvas.requestPaint()
    onWidthChanged: canvas.requestPaint()
    onHeightChanged: canvas.requestPaint()
    Component.onCompleted: canvas.requestPaint()

    function _bezier(p0, p1, p2, t) {
        var u = 1 - t;
        return Qt.point(u * u * p0.x + 2 * u * t * p1.x + t * t * p2.x,
                        u * u * p0.y + 2 * u * t * p1.y + t * t * p2.y);
    }

    function paintLines(ctx) {
        if (!ctx) return;
        ctx.reset();
        if (root.lines.length === 0) return;
        ctx.lineCap = "round";
        ctx.lineJoin = "round";

        for (var i = 0; i < root.lines.length; ++i) {
            var L = root.lines[i];
            var p0 = Qt.point(Number(L.x1), Number(L.y1));
            var p2 = Qt.point(Number(L.x2), Number(L.y2));
            // 控制点：中点向 stage 中心偏移，避免直穿武将立绘
            var mx = (p0.x + p2.x) / 2, my = (p0.y + p2.y) / 2;
            var dx = root.bendAt.x - mx, dy = root.bendAt.y - my;
            var len = Math.sqrt(dx * dx + dy * dy) || 1;
            var p1 = Qt.point(mx + dx / len * root.bendOffset,
                              my + dy / len * root.bendOffset);
            var draft = L.draft === true;
            var variant = String(L.variant ? L.variant : "normal");
            var outer = variant === "tao" ? SgsTheme.fx.gold
                                          : SgsTheme.color.cinnabarLight;

            var steps = 28;
            var pts = [];
            for (var s = 0; s <= steps; ++s)
                pts.push(root._bezier(p0, p1, p2, s / steps));

            if (draft) {
                // 草稿态：朱砂 2dp 虚线 6/4，无箭头（纯折线分段，不依赖 setLineDash）
                ctx.strokeStyle = outer;
                ctx.lineWidth = Math.max(1, SgsTheme.dp(2));
                var draw = true;
                for (var d = 0; d < pts.length - 1; ++d) {
                    if (!draw) { draw = !draw; continue; }
                    ctx.beginPath();
                    ctx.moveTo(pts[d].x, pts[d].y);
                    ctx.lineTo(pts[d + 1].x, pts[d + 1].y);
                    ctx.stroke();
                    if ((d + 1) % 2 === 0) draw = !draw;
                }
                continue;
            }

            // 确认态：外层 3dp 朱砂 / 内芯 1dp 古铜金
            ctx.strokeStyle = outer;
            ctx.lineWidth = Math.max(2, SgsTheme.dp(3));
            ctx.beginPath();
            ctx.moveTo(pts[0].x, pts[0].y);
            for (var a = 1; a < pts.length; ++a) ctx.lineTo(pts[a].x, pts[a].y);
            ctx.stroke();
            ctx.strokeStyle = SgsTheme.color.gold;
            ctx.lineWidth = Math.max(1, SgsTheme.dp(1));
            ctx.stroke();

            // 末端三角箭头（边长 10dp）；steal/gain 反向时改画在起点
            var tip = variant === "steal" ? pts[0] : pts[pts.length - 1];
            var prev = variant === "steal" ? pts[1] : pts[pts.length - 2];
            var ang = Math.atan2(tip.y - prev.y, tip.x - prev.x);
            var side = Math.max(6, SgsTheme.dp(10));
            ctx.fillStyle = outer;
            ctx.beginPath();
            ctx.moveTo(tip.x, tip.y);
            ctx.lineTo(tip.x - side * Math.cos(ang - 0.42),
                       tip.y - side * Math.sin(ang - 0.42));
            ctx.lineTo(tip.x - side * Math.cos(ang + 0.42),
                       tip.y - side * Math.sin(ang + 0.42));
            ctx.closePath();
            ctx.fill();

            // 求桃线：桃形端点（自绘圆点 + 小尖），纯金
            if (variant === "tao") {
                ctx.fillStyle = SgsTheme.fx.tao;
                ctx.beginPath();
                ctx.arc(tip.x, tip.y, Math.max(3, SgsTheme.dp(5)), 0, Math.PI * 2);
                ctx.fill();
            }
        }
    }
}
