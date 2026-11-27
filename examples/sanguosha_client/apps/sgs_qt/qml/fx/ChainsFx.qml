// qml/fx/ChainsFx.qml —— EVT_CHAINS(13)/EVT_FLIP(14)：横置 / 翻面标记（UI 方案书 10.1 第 13/14 行）
//
// ★表现：受影响座位各飘一行「进入横置 / 解除横置 / 翻面 / 翻回正面」+ 座位描边闪。
//   座位上的常驻标记由 StatusMarks 读快照绘制，本组件只做**变化瞬间**的提示，
//   不自己维护"当前是否横置"（那是镜像态，读了就是越权）。
// ★em.seats 是 repeated 座位列表（C++ 展示层补键）；缺失时回落 em.seat 单个。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    property int nextSlot: 0

    readonly property var slots: [s0, s1, s2]
    readonly property var flashes: [f0, f1, f2]

    // chains=true → 横置事件；false → 翻面事件
    function play(em, chains) {
        var list = [];
        if (em.seats && em.seats.length !== undefined && em.seats.length > 0) {
            for (var i = 0; i < em.seats.length; ++i) list.push(Number(em.seats[i]));
        } else if (Number(em.seat) >= 0) {
            list.push(Number(em.seat));
        }
        if (list.length === 0) return;

        var on = Number(em.value) !== 0;
        var txt = chains ? (on ? "进入横置" : "解除横置")
                         : (on ? "翻面" : "翻回正面");

        for (var j = 0; j < list.length && j < root.slots.length; ++j) {
            var c = (root.host && typeof root.host.seatCenter === "function")
                    ? root.host.seatCenter(list[j]) : null;
            if (c === null || c.x < 0) continue;
            var slot = root.slots[j];
            slot.text = txt;
            slot.colorScheme = chains ? "judge" : "skill";
            slot.mode = "floatUp";
            slot.fontStyle = "caption";
            // ★时长必须走 SgsTheme 令牌（dur() 会乘 holdScale）：原实现写死 520ms，
            //   生产观感无碍，但 `--shot-hold-fx` 慢放对它无效 —— 取证截图几乎必然
            //   错过 520ms 窗口，被误判成"没画出来"（与 D10-13 同类坑）。
            slot.duration = Math.max(240, SgsTheme.anim.fxTotal > 0 ? SgsTheme.anim.fxTotal : 520);
            slot.anchorX = c.x;
            slot.anchorY = c.y;
            slot.play();

            var r = (root.host && typeof root.host.seatRect === "function")
                    ? root.host.seatRect(list[j]) : null;
            if (r !== null && r.w > 0)
                root.flashes[j].flash(r.x, r.y, r.w, r.h, chains ? "judge" : "skill", root.reduceMotion);
            // ★取证（与 fx.damage.float / fx.death.tag 同性质）：`SGS_DEBUG=1` 时打出
            //   飘字落点，用于区分「没画」与「画了但采样错过/落在屏外」。
            if (typeof sgsDebug !== "undefined" && sgsDebug === true)
                console.log("fx.chains.float seat=" + list[j] + " text=" + txt
                            + " at=" + Math.round(c.x) + "," + Math.round(c.y)
                            + " rect=" + (r ? Math.round(r.x) + "," + Math.round(r.y) : "null"));
        }
    }

    FxFloatSlot { id: s0 }
    FxFloatSlot { id: s1 }
    FxFloatSlot { id: s2 }
    FxSeatFlash { id: f0 }
    FxSeatFlash { id: f1 }
    FxSeatFlash { id: f2 }
}
