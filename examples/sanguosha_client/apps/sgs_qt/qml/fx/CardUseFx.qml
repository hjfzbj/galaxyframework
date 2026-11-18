// qml/fx/CardUseFx.qml —— EVT_CARD_USE(4)：出牌表演（UI 方案书 10.1 第 4 行 / 10.3.4 B 表）
//
// ★表现（≤600ms，全部属性动画）：
//   ① 牌名字效：中央上方书法字冲入（FontFx.impact），颜色按牌类取 SgsTheme.fx.*；
//   ② 目标闪：每个目标座位一圈朱砂描边闪（固定 4 槽，多目标同批）；
//   ③ 视为角标：`em.skill` 非空（view_as_skill）时显示「视为【X】」。
// ★牌名一律取 em.cardNameCn（C++ 展示层按静态牌库补键）；拿不到就**不显示字效**，
//   绝不写"某牌"糊弄（8.11.9）。牌本体在中区展示由 StageScene/StageModel 负责，
//   本组件只管"这一刻的字效与目标闪"，不重复画牌。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    property int nextSlot: 0

    readonly property var flashSlots: [f0, f1, f2, f3]

    // 牌 code → fx 语义色名（与 SgsTheme.fx.* 同名；未知 → gold）
    function _schemeOf(code) {
        var c = String(code === undefined || code === null ? "" : code).toLowerCase();
        if (c === "sha") return "sha";
        if (c === "shan") return "shan";
        if (c === "tao") return "tao";
        if (c === "jiu") return "jiu";
        if (c === "wuxie") return "wuxie";
        return "gold";
    }

    // 牌 code → FontFx 动效档位（10.3.4 B 表「逐牌类字效」）。
    // ★原实现所有牌一律 "impact"：B 表明写的「闪=斜掠 / 桃·酒=上浮 / 无懈=金色横排」
    //   全被压成同一种冲击缩放，玩家分不出是杀还是闪。这里按 B 表逐条映射到已有的
    //   属性动画档位（impact / slide / floatUp / wave），零新增动画实现。
    function _modeOf(code) {
        var c = String(code === undefined || code === null ? "" : code).toLowerCase();
        if (c === "shan") return "slide";       // 【闪】银白「闪」斜掠
        if (c === "tao" || c === "jiu") return "floatUp";   // 【桃】翠绿 /【酒】琥珀上浮
        if (c === "wuxie") return "wave";       // 【无懈可击】金色「无懈」横排
        return "impact";                        // 【杀】斜切冲入 / 锦囊书法字
    }

    // 只出「牌名字效」（不含目标闪/连线）：真机出牌主路径是 CARD_MOVE(reason=use_card)，
    // 该事件不带 `targets[]`（目标集合只在 CARD_USE 里），故字效与目标闪要能分开调。
    function playName(em) {
        var nm = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
        var code = String(em.cardCode === undefined || em.cardCode === null ? "" : em.cardCode);
        if (nm.length === 0) return;
        var p = (root.host && typeof root.host.stageTopCenter === "function")
                ? root.host.stageTopCenter() : null;
        if (p === null) return;
        nameFx.x = p.x - nameFx.implicitWidth / 2;
        nameFx.y = p.y - nameFx.implicitHeight;
        nameFx.text = "【" + nm + "】";
        nameFx.colorScheme = _schemeOf(code);
        nameFx.mode = _modeOf(code);
        nameFx.play();
    }

    function play(em) {
        var nm = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
        var code = String(em.cardCode === undefined || em.cardCode === null ? "" : em.cardCode);

        // ① 牌名字效（中央上方）
        playName(em);

        // ② 目标闪（每个目标一格）
        var tg = [];
        if (em.targets && em.targets.length !== undefined) {
            for (var i = 0; i < em.targets.length; ++i) tg.push(Number(em.targets[i]));
        } else if (Number(em.target) >= 0) {
            tg.push(Number(em.target));
        }
        for (var j = 0; j < tg.length && j < root.flashSlots.length; ++j) {
            var slot = root.flashSlots[j];
            var r = (root.host && typeof root.host.seatRect === "function")
                    ? root.host.seatRect(tg[j]) : null;
            if (!r || r.w <= 0) continue;
            slot.flash(r.x, r.y, r.w, r.h, _schemeOf(code), root.reduceMotion);
        }

        // ③ 视为角标
        var vs = String(em.skill === undefined || em.skill === null ? "" : em.skill);
        if (vs.length > 0 && root.host && typeof root.host.skillName === "function") {
            var vsCn = String(root.host.skillName(vs));
            if (vsCn.length > 0) viewAs.text = "视为【" + vsCn + "】";
            viewAs.visible = vsCn.length > 0;
        } else {
            viewAs.visible = false;
        }
    }

    FontFx {
        id: nameFx
        fontStyle: "calligraphy"
        mode: "impact"
    }

    Text {
        id: viewAs
        objectName: "sgs.fx.viewAs"
        visible: false
        anchors.horizontalCenter: parent.horizontalCenter
        y: SgsTheme.dp(2)
        text: ""
        color: SgsTheme.fx.gold
        font.pixelSize: SgsTheme.font.caption
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
    }

    // 目标闪：单个描边矩形，240ms 淡出（一个槽同时只服务一个目标）
    FxSeatFlash { id: f0 }
    FxSeatFlash { id: f1 }
    FxSeatFlash { id: f2 }
    FxSeatFlash { id: f3 }
}
