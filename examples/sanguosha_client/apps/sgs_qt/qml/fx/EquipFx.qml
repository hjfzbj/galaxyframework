// qml/fx/EquipFx.qml —— EVT_EQUIP_CHANGE(16)：装备槽替换（UI 方案书 10.1 第 16 行 / 10.3.1）
//
// ★表现：座位装备槽闪一下 + 「装备【X】」/「更换装备」飘字；旧装备（em.oldCard）有牌名时
//   一并写出「替换【旧】」，让玩家知道换下来的是哪张（10.3.1「old_equip 飞向弃牌堆」的
//   文字等价 —— 牌位飞行要跨"座位→弃牌堆"两个坐标系，纯 QML 画会误导方向，故用文字）。
// ★槽位号（em.value）只用于选择闪烁区域，不参与任何装备规则判断。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    function play(em) {
        var seat = Number(em.seat);
        var newCn = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
        var oldCn = "";
        if (root.host && typeof root.host.cardName === "function" && Number(em.oldCard) > 0)
            oldCn = String(root.host.cardName(Number(em.oldCard)));

        var txt = newCn.length > 0 ? ("装备【" + newCn + "】") : "更换装备";
        if (oldCn.length > 0) txt += " · 替换【" + oldCn + "】";

        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(seat) : null;
        if (r === null || r.w <= 0) return;

        // 装备槽在座位卡下部：闪下半区（槽位号不参与判断，仅用于说明来源）
        slotFlash.flash(r.x, r.y + r.h * 0.62, r.w, r.h * 0.3, "gold", root.reduceMotion);

        var slot = (root.host && typeof root.host.equipSlotPoint === "function")
                   ? root.host.equipSlotPoint(seat) : null;
        var ax = (slot !== null) ? slot.x : (r.x + r.w / 2);
        var ay = (slot !== null) ? slot.y : (r.y + r.h * 0.55);
        floatSlot.text = txt;
        floatSlot.colorScheme = "gold";
        floatSlot.mode = "floatUp";
        floatSlot.fontStyle = "caption";
        floatSlot.duration = 520;
        floatSlot.anchorX = ax;
        floatSlot.anchorY = ay;
        floatSlot.play();
    }

    FxSeatFlash { id: slotFlash }
    FxFloatSlot { id: floatSlot }
}
