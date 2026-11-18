// qml/fx/StageModel.qml —— 中央处理区牌位本地状态机（UI 方案书 10.3.5 / F-81）
//
// ★纯 QML 本地展示态：不写 state_、不上传、不入录像、不影响 state_fp（10.3.5 红线①）。
// ★只消费 eventPushed(em) 的现有字段（seq/evt/seat/target/card/reason/cards/targets），
//   不调 Query、不算规则；牌面文字由父级注入的 resolve(rawId) 查表现有模型，
//   查不到就显「?」牌背，**绝不编造牌名或牌堆总量**（8.11.9 / V8-21）。
// ★五态 + 强制清空兜底：
//   ENTER 入区 → ACTIVE 结算中 → RESPONSE 响应牌并入 → RESOLVED 变暗
//   → DISCARD 淡出进弃牌堆 → IDLE；TURN_CHANGE / 下一张 CARD_USE 强制清空。
// ★队列上限 32，超出丢最旧（10.3.4 D ③）；reduceMotion 直接跳终态。
import QtQuick 2.15
import Sgs.Theme 1.0

QtObject {
    id: root

    // ★QtObject **没有** Item 的 default `data` 属性：直接内嵌 Timer 会报
    //   "Cannot assign to non-existent default property"，连 default property
    //   list<QtObject> 声明在 Qt 5.15 的 QtObject 上也不生效（实测）。
    //   故把 3 个 Timer 声明成显式 `property Timer` 组件属性 —— 仍是纯 QML 状态机，
    //   不引入任何视觉 Item，且 10.3.5 五态时序零改动。
    property Timer enterTimer: Timer {
        interval: 280
        repeat: false
        onTriggered: if (root.phase === "ENTER" || root.phase === "RESPONSE")
                         root._setPhase("ACTIVE")
    }
    property Timer discardTimer: Timer {
        interval: 240
        repeat: false
        onTriggered: {
            if (root.phase !== "RESOLVED") return;
            root._setPhase("DISCARD");
            root.clearTimer.restart();
        }
    }
    property Timer clearTimer: Timer {
        interval: 240
        repeat: false
        onTriggered: root.clear()
    }

    property string phase: "IDLE"
    property var cards: []
    property string caption: ""
    property bool reduceMotion: false
    // 本批新增牌位的起始下标（10.3.5 ENTER「同批多张按序错位 60ms」）：
    //   `_push` 前记录旧长度，StageScene 据此只让**新牌**播入场错位，老牌不重播。
    property int pushBase: 0
    readonly property int queueLimit: 32

    signal stagePhaseChanged(string p)

    function _setPhase(p) {
        if (root.phase === p) return;
        root.phase = p;
        root.stagePhaseChanged(p);
    }

    function clear() {
        root.enterTimer.stop();
        root.discardTimer.stop();
        root.clearTimer.stop();
        root.cards = [];
        root.caption = "";
        root._setPhase("IDLE");
    }

    function _push(desc) {
        var a = root.cards.slice(0);
        // 队列上限 32：丢最旧
        while (a.length >= root.queueLimit) a.shift();
        root.pushBase = a.length;      // 本批新牌从这一位开始（错位入场判据）
        a.push(desc);
        root.cards = a;                // 重新赋值触发绑定（不能直接改数组元素）
    }

    // ★牌面描述：优先用 C++ 展示层补的 `cardNameCn/cardCode`（CARD_MOVE 也补了），
    //   其次交给父级 resolve(rawId) 查手牌模型，最后回落「?」牌背。
    //   ★为什么不能只靠 resolve：牌一旦 HAND→PROCESSING 就已经从手牌模型里移走，
    //     真机上 resolve 恒查不到 → 中央区永远只显「?」（实测踩到）。
    function _descOf(em, resolve) {
        var cn = String(em.cardNameCn === undefined || em.cardNameCn === null ? "" : em.cardNameCn);
        var cc = String(em.cardCode === undefined || em.cardCode === null ? "" : em.cardCode);
        // 花色/点数/类别：C++ 从静态牌库补（10.3.5「牌面」含花色点数），缺一个就补 0
        var su = Number(em.cardSuit === undefined || em.cardSuit === null ? 0 : em.cardSuit);
        var rk = Number(em.cardRank === undefined || em.cardRank === null ? 0 : em.cardRank);
        var ty = Number(em.cardType === undefined || em.cardType === null ? 0 : em.cardType);
        if (cn.length > 0 || cc.length > 0)
            return { nameCn: cn, code: cc, suit: su, rank: rk, cardType: ty };
        var d = resolve ? resolve(Number(em.card)) : null;
        return d || { nameCn: "?", code: "", suit: 0, rank: 0, cardType: 0 };
    }

    // em = eventPushed 的 8+ 字段对象；resolve = function(rawId) -> {nameCn,code,suit,rank,cardType}
    // skillName = function(skillId) -> 中文技能名（页面注入；查不到返回空串）
    //   ★10.1 第 12 行要求「用 skill 名」：em.skill 是英文 id（如 `wusheng`），
    //   直接拼到 caption 会把内部 key 打到界面（2.5 禁止英文裸 key 上屏）。
    function onEvent(em, resolve, skillName) {
        if (!em) return;
        var code = Number(em.evt);
        var reason = String(em.reason ? em.reason : "");
        var fromA = Number(em.fromArea);
        var toA = Number(em.toArea);
        // 入处理区：HAND(3) → PROCESSING(2)。真机**所有**出牌/响应都走这条，
        // 而 EVT_CARD_USE(4) 只在【流离】改指时产生（engine.cpp:4022）——
        // 只认 code===4 会让五态机在真机恒 IDLE（本轮审查发现的功能级缺口）。
        var toProcessing = (code === 3 && fromA === 3 && toA === 2);

        // 强制清空兜底：回合切换，或新一张「使用牌」到来时仍有牌位
        if (code === 1) { root.clear(); return; }
        // ENTER = 使用牌入区：code 4，或 CARD_MOVE(reason=use_card)（engine.cpp:2301）
        var isEnter = (code === 4) || (toProcessing && reason === "use_card");
        if (isEnter && root.cards.length > 0
                && root.phase !== "DISCARD" && root.phase !== "IDLE") {
            root.clear();
        }

        if (isEnter) {                          // CARD_USE：入区
            root.cards = [];
            root._push(_descOf(em, resolve));
            root.caption = "出牌结算中";
            root._setPhase("ENTER");
            if (root.reduceMotion) root._setPhase("ACTIVE");
            else root.enterTimer.restart();
            return;
        }

        if (code === 19 || toProcessing
                || reason === "sha" || reason === "shan"
                || reason === "tao" || reason === "wuxie" || reason === "jiu") {
            // RESPONSE：响应牌并排进入 stage，原牌保留
            // ★判据优先用牌区（HAND→PROCESSING），reason 白名单只作老服务端回退：
            //   引擎 fire_cards_move 的 reason 取值随调用点变化（use_card/play_shan/
            //   play_respond/play_wuxie/lord_call…），拿 reason 当唯一判据会漏。
            if (root.cards.length === 0) return;
            root._push(_descOf(em, resolve));
            root.caption = "响应牌并入";
            root._setPhase("RESPONSE");
            if (root.reduceMotion) root._setPhase("ACTIVE");
            else root.enterTimer.restart();
            return;
        }

        if (code === 3 && (Number(em.toArea) === 1 || reason === "discard"
                || reason === "delayed_resolved" || reason === "judge_replace"
                || Number(em.count) > 1)) {
            // RESOLVED：全部牌位同时变暗下沉
            // ★count 由 C++ 展示层补键（em["count"]）；原先用 em.value 判断批量，
            //   而 CARD_MOVE 的 value 恒 0 → 批量收尾永远判不出来（实测踩到）。
            if (root.cards.length === 0) return;
            root.caption = "结算完成";
            root._setPhase("RESOLVED");
            if (root.reduceMotion) root._setPhase("IDLE");
            else root.discardTimer.restart();
            return;
        }

        if (code === 12) {                       // SKILL_FIRE：技能名中文浮现
            var sid = String(em.skill ? em.skill : "");
            var cn = (typeof skillName === "function" && sid.length > 0)
                     ? String(skillName(sid) || "") : "";
            // 查不到中文名就不写技能名：只显示「技能发动」，绝不把英文 id 打上屏
            root.caption = (cn.length > 0 ? ("【" + cn + "】") : "技能") + "发动";
            return;
        }
        if (code === 20 && String(em.msgId) === "round_start") {
            // 新一轮：不强行清牌位（当前结算可能仍在进行），只更新角标
            root.caption = "第 " + String(em.value) + " 轮";
        }
    }
}
