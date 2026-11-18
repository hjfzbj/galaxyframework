// qml/fx/SkillFx.qml —— EVT_SKILL_FIRE(12)：技能发动（UI 方案书 10.1 第 12 行 / 10.3.6）
//
// ★表现：技能中文名金色浮现（FontFx.impact）+ 来源→每个目标的指示线 + `costs[]` 消耗牌名。
// ★10.3.6 按 kind 分级（锁定银白 / 主公金 / 主动·触发金）需要 heroSkills() 的 kind，
//   本组件**不自己查**：由 host.skillScheme(id) 注入配色档位（页面查 heroSkills 展示数据），
//   拿不到就用金——不猜、不推断。
// ★改判 / 锁定技这类没有目标的技能：目标列表为空时只出字效，不画线。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    property bool lineShown: false
    property point lineFrom: Qt.point(0, 0)
    property var lineTos: []

    function play(em) {
        var sid = String(em.skill === undefined || em.skill === null ? "" : em.skill);
        if (sid.length === 0) return;
        var cn = (root.host && typeof root.host.skillName === "function")
                 ? String(root.host.skillName(sid)) : "";
        var label = cn.length > 0 ? ("【" + cn + "】") : "";

        // 消耗牌（costs 是 CardInfo map 列表；只有 owner 视角才有内容）
        var costs = [];
        if (em.costs && em.costs.length !== undefined) {
            for (var i = 0; i < em.costs.length; ++i) {
                var c = em.costs[i] || ({});
                var nm = String(c.nameCn === undefined || c.nameCn === null ? "" : c.nameCn);
                if (nm.length > 0) costs.push(nm);
            }
        }
        if (costs.length > 0) label += " 消耗 " + costs.join("、");
        if (label.length === 0) return;

        var p = (root.host && typeof root.host.seatCenter === "function")
                ? root.host.seatCenter(Number(em.seat)) : null;
        if (p === null) return;

        fx.text = label;
        // 按 kind 分级（锁银 / 主金 / 其它技能色）
        var sch = "skill";
        if (root.host && typeof root.host.skillScheme === "function")
            sch = String(root.host.skillScheme(sid));
        fx.colorScheme = sch;
        fx.mode = "impact";
        fx.fontStyle = "calligraphy";
        fx.x = p.x - fx.implicitWidth / 2;
        fx.y = p.y - SgsTheme.dp(48);
        fx.play();

        // 来源 → 目标 指示线
        var tos = [];
        if (em.targets && em.targets.length !== undefined) {
            for (var j = 0; j < em.targets.length; ++j) tos.push(Number(em.targets[j]));
        }
        if (tos.length > 0 && !root.reduceMotion) {
            root.lineFrom = Qt.point(p.x, p.y);
            root.lineTos = tos;
            root.lineShown = true;
            lineTimer.restart();
        }
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        visible: root.lineShown
        opacity: root.lineShown ? 0.9 : 0.0
        antialiasing: true
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            if (!root.lineShown) return;
            var bw = Math.max(2, Math.round(SgsTheme.size("borderThick")));
            ctx.lineWidth = bw;
            ctx.strokeStyle = SgsTheme.fx.skill;
            for (var i = 0; i < root.lineTos.length; ++i) {
                var c = (root.host && typeof root.host.seatCenter === "function")
                        ? root.host.seatCenter(Number(root.lineTos[i])) : null;
                if (c === null || c.x < 0) continue;
                ctx.beginPath();
                ctx.moveTo(root.lineFrom.x, root.lineFrom.y);
                ctx.lineTo(c.x, c.y);
                ctx.stroke();
            }
        }
    }
    onLineShownChanged: canvas.requestPaint()

    Timer {
        id: lineTimer
        interval: 700
        repeat: false
        onTriggered: root.lineShown = false
    }

    FontFx {
        id: fx
        fontStyle: "calligraphy"
    }
}
