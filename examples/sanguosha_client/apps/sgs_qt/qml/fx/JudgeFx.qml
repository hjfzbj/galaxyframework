// qml/fx/JudgeFx.qml —— EVT_JUDGE(10)：判定翻牌与成败（UI 方案书 10.1 第 10 行 / 10.3.1）
//
// ★表现：中央区展示判定结果 —— 「✓ 判定成功」/「✗ 判定失败」大字（U+2713 / U+2717，
//   10.3.4 B 表指定），旁边显示判定牌名（em.cardNameCn），并提示「被【X】改判」
//   （em.target = retrial_by_seat，em.skill = 触发判定/改判的技能 id）。
// ★成败只认 em.value（1/0，服务端权威），本组件不做任何判定规则推演。
// ★判定牌的翻牌动画（180°）由 FontFx.mode="flip" 承担；reduceMotion 直接静态显示。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    function play(em) {
        var ok = Number(em.value) !== 0;
        var card = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
        var mark = ok ? "✓" : "✗";                       // U+2713 / U+2717
        var txt = mark + (ok ? " 判定成功" : " 判定失败");
        if (card.length > 0) txt += "（" + card + "）";

        var retrial = Number(em.target);                  // retrial_by_seat
        if (!isNaN(retrial) && retrial >= 0) {
            var who = (root.host && typeof root.host.seatName === "function")
                      ? String(root.host.seatName(retrial)) : (String(retrial + 1) + " 号位");
            txt += " · 被 " + who + " 改判";
        }

        var p = (root.host && typeof root.host.stageCenter === "function")
                ? root.host.stageCenter() : null;
        if (p === null) return;

        fx.text = txt;
        fx.colorScheme = ok ? "judge" : "dim";
        fx.mode = "flip";
        fx.fontStyle = "title";
        fx.x = p.x - fx.implicitWidth / 2;
        fx.y = p.y - fx.implicitHeight / 2;
        fx.play();
    }

    FontFx {
        id: fx
        visible: true
    }
}
