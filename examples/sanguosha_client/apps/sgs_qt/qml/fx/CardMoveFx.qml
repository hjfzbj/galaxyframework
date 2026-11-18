// qml/fx/CardMoveFx.qml —— EVT_CARD_MOVE(3)：摸牌 / 弃牌 / 拿牌（UI 方案书 10.1 第 3 行 / 10.3.1）
//
// ★三件事，全部只读事件字段：
//   ① **本次移动张数**（evt.count）飘字 —— 10.3.1 明文"不写总量"，牌堆剩余永远显「—」；
//   ② 本人摸牌：牌背从牌堆位逐张飞入手牌区（CardFlyAnim，200ms），新牌由 HandArea 高亮；
//      他人摸牌：只在座位上方显示"摸 N 张"，**不显示具体牌**（协议也只对 owner 下发 cards）；
//   ③ 拿牌/拆牌（reason=steal/gain）：**A → B 的方向性连线 + 中文文案**
//      —— 10.3.1 的关键要求："仅凭 handCount 变化玩家根本看不出发生了什么"。
// ★reduceMotion：不飞不画线，只留文字（10.3.2 第 5 条）。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var host: null
    property bool reduceMotion: false

    // ★牌区枚举（sgs/event.h CardArea）。QML 属性名不得以大写字母开头，
    //   故用 k 前缀；取值与协议一致，禁止在别处另写一套数字。
    readonly property int kAreaDeck: 0
    readonly property int kAreaDiscard: 1
    readonly property int kAreaHand: 3

    // 方向线状态（steal/gain）：from → to，240ms 后淡出
    property bool lineShown: false
    property point lineFrom: Qt.point(0, 0)
    property point lineTo: Qt.point(0, 0)
    property string lineText: ""

    function play(em) {
        var from = Number(em.fromArea);
        var to = Number(em.toArea);
        var reason = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        var cnt = Number(em.count);
        if (isNaN(cnt) || cnt <= 0) cnt = 1;

        var mover = Number(em.target);      // to_seat（摸牌/拿牌的获得者）
        if (isNaN(mover) || mover < 0) mover = Number(em.seat);

        // ③ 拿牌 / 拆牌：方向线 + 文案（优先于其它分支）
        if (reason === "steal" || reason === "gain") {
            var a = Number(em.seat);        // 原持有者
            var b = Number(em.target);      // 获得者
            var pa = _centerOf(a);
            var pb = _centerOf(b);
            if (pa !== null && pb !== null) {
                root.lineFrom = Qt.point(pa.x, pa.y);
                root.lineTo = Qt.point(pb.x, pb.y);
                root.lineText = _seatCn(b) + " 获得 " + _seatCn(a) + " 的一张牌";
                root.lineShown = true;
                lineHideTimer.restart();
            }
            return;
        }

        // ① 飘字：本次 N 张
        if (from === root.kAreaDeck && to === root.kAreaHand) {
            _floatAt(mover, "摸 " + cnt + " 张");
            // ② 本人摸牌才飞（他人牌面不可见，飞牌背没有信息量且会误导）
            if (root.host && mover === Number(root.host.mySeat)) _flyDraw(cnt);
            return;
        }
        if (to === root.kAreaDiscard) {
            _floatAt(Number(em.seat), "弃 " + cnt + " 张");
            if (root.host && Number(em.seat) === Number(root.host.mySeat)) _flyDiscard(cnt);
            return;
        }
    }

    function _seatCn(seat) {
        var n = Number(seat);
        if (isNaN(n) || n < 0) return "系统";
        var names = ["一", "二", "三", "四", "五", "六", "七", "八"];
        return (names[n] !== undefined ? names[n] : String(n + 1)) + " 号位";
    }

    function _centerOf(seat) {
        if (!root.host || typeof root.host.seatCenter !== "function") return null;
        var c = root.host.seatCenter(Number(seat));
        if (!c || c.x < 0) return null;
        return c;
    }

    function _floatAt(seat, txt) {
        var c = _centerOf(seat);
        if (c === null) return;
        var slot = root.slots[root.nextSlot % root.slots.length];
        root.nextSlot = root.nextSlot + 1;
        slot.text = String(txt);
        slot.colorScheme = "gold";
        slot.mode = "floatUp";
        slot.fontStyle = "caption";
        slot.duration = 480;
        slot.anchorX = c.x;
        slot.anchorY = c.y;
        slot.play();
    }

    property int nextSlot: 0
    readonly property var slots: [slot0, slot1, slot2]

    // 本人摸牌：牌背从牌堆位飞到手牌区（多张 → 60ms 错位，最多 3 张，其余只计数）
    // ★原实现只 `flyAnim.fly(...)` 一次：摸 4 张也只飞 1 张牌背，与 10.3.1 摸牌 ②
    //   「逐张从牌堆位飞行到手牌区」不符（注释承诺 60ms 错位但代码没排队）。
    //   这里用「待飞队列 + 60ms 节拍」，一次飞一张，超 3 张只补计数（避免同帧多 Item 抖动）。
    property int pendingFly: 0
    property real flyX1: 0
    property real flyY1: 0
    property real flyX2: 0
    property real flyY2: 0

    function _queueFly(x1, y1, x2, y2, n) {
        if (root.reduceMotion) return;                 // 10.3.2 第 5 条：不飞
        root.flyX1 = x1; root.flyY1 = y1;
        root.flyX2 = x2; root.flyY2 = y2;
        root.pendingFly = Math.max(1, Math.min(3, Number(n) || 1));
        root._flyNext();
    }

    function _flyNext() {
        if (root.pendingFly <= 0) return;
        root.pendingFly = root.pendingFly - 1;
        flyAnim.fly(root.flyX1, root.flyY1, root.flyX2, root.flyY2, 0, 0, "?");
    }

    function _flyDraw(n) {
        var p0 = (typeof root.host.deckPoint === "function") ? root.host.deckPoint() : null;
        var p1 = (typeof root.host.handPoint === "function") ? root.host.handPoint() : null;
        if (p0 === null || p1 === null) return;
        _queueFly(p0.x, p0.y, p1.x, p1.y, n);
    }

    // 本人弃牌：牌背从手牌区飞向弃牌堆
    function _flyDiscard(n) {
        var p0 = (typeof root.host.handPoint === "function") ? root.host.handPoint() : null;
        var p1 = (typeof root.host.discardPoint === "function") ? root.host.discardPoint() : null;
        if (p0 === null || p1 === null) return;
        _queueFly(p0.x, p0.y, p1.x, p1.y, n);
    }

    // 一张飞完 → 60ms 后飞下一张（10.3.1「逐张」）
    Connections {
        target: flyAnim
        function onFinished() { flyStagger.restart(); }
    }
    Timer {
        id: flyStagger
        interval: 60
        repeat: false
        onTriggered: root._flyNext()
    }

    // ---- 方向线（拿牌/拆牌）：静态路径 + 只改 opacity（10.3.4 A）----
    Canvas {
        id: line
        anchors.fill: parent
        visible: root.lineShown
        opacity: root.lineShown ? 1.0 : 0.0
        antialiasing: true
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            if (!root.lineShown) return;
            var bend = (root.host && typeof root.host.stageCenter === "function")
                       ? root.host.stageCenter() : { x: (root.lineFrom.x + root.lineTo.x) / 2,
                                                     y: (root.lineFrom.y + root.lineTo.y) / 2 };
            // 二次贝塞尔控制点向 stage 中心偏移 0.12·width（10.3.4 A）
            var cx = (root.lineFrom.x + root.lineTo.x) / 2;
            var cy = (root.lineFrom.y + root.lineTo.y) / 2;
            var mx = cx + (bend.x - cx) * 0.24;
            var my = cy + (bend.y - cy) * 0.24;
            var bw = Math.max(2, Math.round(SgsTheme.size("borderThick")));
            ctx.lineWidth = bw;
            ctx.strokeStyle = SgsTheme.fx.gold;
            ctx.beginPath();
            ctx.moveTo(root.lineFrom.x, root.lineFrom.y);
            ctx.quadraticCurveTo(mx, my, root.lineTo.x, root.lineTo.y);
            ctx.stroke();
            // 箭头（拿牌方向：获得者 ← 原持有者，端点在 to）
            var ang = Math.atan2(root.lineTo.y - my, root.lineTo.x - mx);
            var L = bw * 5;
            ctx.beginPath();
            ctx.moveTo(root.lineTo.x, root.lineTo.y);
            ctx.lineTo(root.lineTo.x - L * Math.cos(ang - 0.4), root.lineTo.y - L * Math.sin(ang - 0.4));
            ctx.lineTo(root.lineTo.x - L * Math.cos(ang + 0.4), root.lineTo.y - L * Math.sin(ang + 0.4));
            ctx.closePath();
            ctx.fillStyle = SgsTheme.fx.gold;
            ctx.fill();
        }
    }

    onLineShownChanged: line.requestPaint()

    Timer {
        id: lineHideTimer
        interval: 1400
        repeat: false
        onTriggered: { root.lineShown = false; }
    }

    // 方向文案（中央偏下，不压座位）
    Text {
        objectName: "sgs.fx.moveText"
        visible: root.lineShown && root.lineText.length > 0
        x: (root.width - width) / 2
        y: root.height * 0.5
        text: root.lineText
        color: SgsTheme.fx.gold
        font.pixelSize: SgsTheme.font.body
        font.bold: true
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
    }

    CardFlyAnim { id: flyAnim; reduceMotion: root.reduceMotion }

    FxFloatSlot { id: slot0 }
    FxFloatSlot { id: slot1 }
    FxFloatSlot { id: slot2 }
}
