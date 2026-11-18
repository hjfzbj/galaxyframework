// qml/fx/DamageFx.qml —— EVT_DAMAGE(5)/RECOVER(7)/HP_CHANGE(6)/MARK_CHANGE(15)
// （UI 方案书 10.1 第 5/6/7/15 行、10.3.1 伤害·回复行、10.3.4 B 表）
//
// ★表现：目标座位上方飘字（伤害 −N 朱砂 / 回复 +N 翠绿 / 体力变化 ±N 金 / 标记 ◆±N 银），
//   伤害额外给目标座位一次描边红闪（`FxSeatFlash`，10.1 第 5 行「目标红闪」），
//   字效复用 FontFx 的 floatUp（上浮淡出，纯属性动画、零位图、≤600ms）。
// ★伤害属性染色：DamageEvt.damage_property（0 普通 / 1 火 / 2 雷）→ 火偏朱砂、雷偏判定紫
//   （3.8.1 语义色，主题包可换）；**不在这里写规则判断**，只取色。
// ★并发：固定 4 个飘字槽位轮转（同帧可见 ≤4 组，10.3.4 C），槽位满时复用最旧的一个，
//   绝不动态建树（避免 Repeater/粒子）。
// ★reduceMotion：FontFx 内部直接跳终态，仍能看见文字。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    property int nextSlot: 0
    // 取证用：`SGS_DEBUG=1` 时打一行飘字落点（V10-8 断言"落在目标座位上"）
    property bool trace: false

    readonly property var slots: [slot0, slot1, slot2, slot3]

    // 座位上方锚点；拿不到座位几何就直接不飘（不猜坐标）
    // ★纵向取**武将立绘区中线**（卡顶 +0.34·h），不是卡顶 +6dp：
    //   8 人局上排座位卡紧贴顶部信息条，按卡顶摆会压在牌框上沿与势力/身份徽章行上，
    //   实测截图里「−1」正好糊在徽章带上（方案书 10.1 第 5 行要求"目标座位上方飘字"，
    //   语义是"落在这个座位上、看得清"，不是"贴住卡片上边框"）。
    function _anchorOf(seat) {
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(Number(seat)) : null;
        if (!r || r.w <= 0) return null;
        return { x: r.x + r.w / 2, y: r.y + r.h * 0.34 };
    }

    function _float(txt, scheme, seat) {
        var p = _anchorOf(seat);
        if (p === null) return;
        var s = root.slots[root.nextSlot % root.slots.length];
        root.nextSlot = root.nextSlot + 1;
        s.text = String(txt);
        s.colorScheme = String(scheme);
        s.mode = "floatUp";
        s.fontStyle = "title";
        // 3.8.3 时长表：伤害飘字 600ms（`--shot-hold-fx` 慢放时由 SgsTheme.holdScale 放大）
        s.duration = Math.max(240, SgsTheme.anim.damageFloat > 0 ? SgsTheme.anim.damageFloat : 420);
        s.anchorX = p.x;
        s.anchorY = p.y;
        s.play();
        if (root.trace)
            console.log("fx.damage.float seat=" + Number(seat) + " text=" + String(txt)
                        + " at=" + Math.round(p.x) + "," + Math.round(p.y)
                        + " slot=" + Math.round(s.x) + "," + Math.round(s.y)
                        + " " + Math.round(s.width) + "x" + Math.round(s.height));
    }

    // EVT_DAMAGE：em.seat = 来源（-1 = 无来源），em.target = 受伤者，em.value = 点数
    function playDamage(em) {
        var victim = Number(em.target);
        if (isNaN(victim) || victim < 0) victim = Number(em.seat);
        var n = Number(em.value);
        if (isNaN(n) || n <= 0) n = 1;
        var prop = Number(em.damageProperty);
        // 10.1 第 5 行：火/雷用色相区分（普通伤害走朱砂）
        var scheme = (prop === 2) ? "judge" : "sha";
        _float("−" + n, scheme, victim);
        // ★10.1 第 5 行「目标红闪」：原实现只有飘字，座位本体没有任何反馈 —— 8 人局里
        //   玩家很难从一行小字判断"是谁挨打"。这里补一次座位描边闪（与出牌目标闪共用
        //   FxSeatFlash，火/雷沿用同一色相档位）。血条格数仍由座位快照刷新（G-04）。
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(victim) : null;
        if (r !== null && r.w > 0) seatFlash.flash(r.x, r.y, r.w, r.h, scheme, root.reduceMotion);
    }

    // EVT_RECOVER：em.seat = 被回复者，em.value = 点数
    function playRecover(em) {
        var n = Number(em.value);
        if (isNaN(n) || n <= 0) n = 1;
        _float("+" + n, "tao", Number(em.seat));
    }

    // EVT_HP_CHANGE：decode 侧已把 delta 取负（见 game_client.cpp case 6）
    function playHp(em) {
        var d = Number(em.value);
        if (isNaN(d) || d === 0) return;
        _float((d > 0 ? "+" : "") + d, "gold", Number(em.seat));
    }

    // EVT_MARK_CHANGE：标记数量变化（8.10.4 / 10.1 第 15 行）
    function playMark(em) {
        var mid = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        if (mid.length === 0) return;
        var d = Number(em.value);
        if (isNaN(d) || d === 0) return;
        _float("◆" + (d > 0 ? "+" : "") + d, "dim", Number(em.seat));
    }

    FxFloatSlot { id: slot0 }
    FxFloatSlot { id: slot1 }
    FxFloatSlot { id: slot2 }
    FxFloatSlot { id: slot3 }
    // 受伤座位描边闪（10.1 第 5 行「目标红闪」）；与飘字共用同一 anchor 口径
    FxSeatFlash { id: seatFlash }
}
