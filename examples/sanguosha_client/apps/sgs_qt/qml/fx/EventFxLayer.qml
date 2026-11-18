// qml/fx/EventFxLayer.qml —— 事件表现层（UI 方案书 10.1 / 10.3 / 10.3.2 红线）
//
// ★**纯消费** eventPushed(evt)：只读 em 的展示字段，不读 state_、不调用 Query、
//   不推演任何规则（10.3.2 第 1 条）。座位坐标/牌名/技能名一律由 `host` 注入
//   （host 是页面提供的**展示上下文**：布局坐标 + 静态牌库查表，不含规则）。
// ★**映射表驱动**：`FxRegistry` 里 `evt → 处理函数`，新增事件码只加一项；
//   未登记码**忽略且不报错**（10.3.2 第 2 条，向后兼容新事件码）。
// ★**队列串行**：按 seq 顺序入队播放，队列上限 32，超出丢最旧（第 4 条）。
//   Ask 面板永远可交互 —— 本层 `enabled: false`，不吃鼠标（第 3 条）。
// ★**reduceMotion**：只做状态变更、跳过飞行动画（第 5 条）；音频不受影响。
// ★**音频**走同一条队列（第 6 条）：evt → audioId 由 js/audio_map.js 唯一给出，
//   音频失败绝不丢弃事件（播放调用本身不抛错、不阻塞）。
// ★**战报**（10.2 方案 B）：播放事件时同步生成一行中文，文案唯一出处是
//   js/i18n.js::battleLine；本层只决定"什么时候写"，并做同批折叠（punish）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import "../js/i18n.js" as I18n
import "../js/audio_map.js" as AudioMap

Item {
    id: root
    objectName: "sgs.eventFxLayer"

    // ★10.3.2 第 3 条：不吃鼠标事件。z=19（低于 AskOverlay 的 30、高于座位层）。
    enabled: false
    z: 19

    // ---- 展示上下文（页面注入；纯展示，不含任何规则）----
    // 约定：host.seatCenter(seat) -> {x,y} / host.seatRect(seat) -> {x,y,w,h}
    //       host.mySeat / host.centerW / host.reduceMotion
    //       host.cardName(rawId) -> String / host.skillName(id) -> String
    //       host.heroOf(seat) -> String / host.markSkillUsed(seat, skillId)
    property var host: null
    property bool reduceMotion: SgsTheme.reduceMotion
    property bool battleLogEnabled: true
    property bool audioEnabled: true
    // ★取证开关（10.3.2 第 6 条"不得吞事件"的活证据）：`SGS_DEBUG=1` / `--debug` 时
    //   逐事件打一行 `fx.play evt=.. seq=.. ok=..`，让 L2 能断言"每个事件码真的进过分派"；
    //   非调试模式零输出（不给正常对局刷屏）。
    readonly property bool traceEvents: (typeof sgsDebug !== "undefined") && sgsDebug === true

    // ---- 交给页面的表现态（页面只绑这些，不再自己写事件分支）----
    signal dyingChanged(int seat)
    signal roundChanged(int round)
    signal stageChanged(int sourceSeat, int targetSeat, string cardName)
    signal skillFired(int seat, string skillId)
    signal aoeStarted(string cardName, var targets)
    signal aoeAnswered(int seat)
    signal aoeDamaged(int seat)
    signal aoeCleared()
    signal battleLog(string text)
    // 9.4：EVT_ASK_ANSWERED(19) → 被询问座位。页面据此收 Ask 浮层（只认服务端确认，
    //   不做乐观关闭）；这是**输入态**回填，与表现无关，故只透传座位号。
    signal askAnswered(int seat)
    // 指示线交给页面画：曲线控制点依赖 seatRing 求解出的 stage 中心，
    // 而 EventFxLayer 只拿得到 host.seatCenter（够画直线、不够画贝塞尔弯）。
    // 语义（谁是来源 / 哪些目标 / 拿牌反向）仍由本层判定后下发（10.3.4 A）。
    signal lineRequested(int fromSeat, var targets, string variant)

    // ---- 队列（10.3.2 第 4 条）----
    property var queue: []
    readonly property int queueLimit: 32
    property bool busy: false
    property int droppedCount: 0     // 超限丢弃计数（判据 V10-5b 用）
    property int playedCount: 0
    property int ignoredCount: 0     // 未登记码计数（判据 V10-2）

    // 同批折叠闸门：死亡奖惩 reason="punish" 是逐张派发（N 张 = N 条 CARD_MOVE），
    // 不折叠会一次刷 N 行「主公误杀忠臣…」。
    property bool punishOpen: false

    // ---- 注册表（唯一分派点）----
    FxRegistry {
        id: registry
        objectName: "sgs.fxRegistry"
    }

    // ---- 表现组件（每个都只做"长什么样"，规则/判定全部不碰）----
    // ★一律 `anchors.fill: parent`：每个组件的根 Item 必须与表现层同尺寸，
    //   否则根 Item 是 0×0 —— 内部 `anchors.centerIn/horizontalCenter: parent`
    //   会把文字摆到 (0,0) 甚至 x 为负被裁掉（实测「阶段提示」整条跑到左上角、
    //   「回合横幅」看不见）。这是纯布局口径，不涉及任何规则。
    TurnFx        { id: turnFx;      host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    PhaseFx       { id: phaseFx;     host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    CardMoveFx    { id: cardMoveFx;  host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    CardUseFx     { id: cardUseFx;   host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    DamageFx      { id: damageFx;    host: root.host; reduceMotion: root.reduceMotion
                    trace: root.traceEvents
                    anchors.fill: parent }
    DeathFx       { id: deathFx;     host: root.host; reduceMotion: root.reduceMotion
                    trace: root.traceEvents
                    anchors.fill: parent }
    JudgeFx       { id: judgeFx;     host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    PindianFx     { id: pindianFx;   host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    SkillFx       { id: skillFx;     host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    EquipFx       { id: equipFx;     host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    CardShownFx   { id: cardShownFx; host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    ChainsFx      { id: chainsFx;    host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    DyingTaoFx    { id: dyingTaoFx;  host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    HeroRevealFx  { id: revealFx;    host: root.host; reduceMotion: root.reduceMotion
                    anchors.fill: parent }
    // 本人回合横幅（8.6.1 / 10.3.3）：原内联在 GamePage，现由表现层统一持有
    // ★它自己按 host.bannerRect() 算 width/height/y（信息条高度），故**不能**再 anchors.fill
    TurnBannerFx  { id: bannerFx;    host: root.host; reduceMotion: root.reduceMotion }

    // 播放节拍：一条事件一个 step（同一 seq 的表现完整播完才上下一条）。
    Timer {
        id: stepTimer
        interval: Math.max(16, SgsTheme.anim.fxStep > 0 ? SgsTheme.anim.fxStep : 16)
        repeat: false
        onTriggered: { root.busy = false; root._pump(); }
    }

    Component.onCompleted: {
        _buildRegistry();
        // ★运行期证据（L2 抓 stdout 断言）：登记码数必须与 10.1 表一致（21 个）。
        //   这一行也是"映射表驱动"的活证据：漏登记会在门禁里直接看出来。
        console.log("fx.registry.count=" + registry.count
                    + " codes=" + registry.codes().join(","));
    }

    // ======================= 公开入口 =======================
    // 页面唯一调用点：GamePage 的 Connections.onEventPushed → root.onEvent(em)
    function onEvent(em) {
        if (!em) return;
        var a = root.queue.slice(0);
        // 队列上限：超出丢**最旧**（断线重连 recent_events 一次性涌入时不卡死）
        while (a.length >= root.queueLimit) {
            a.shift();
            root.droppedCount += 1;
        }
        a.push(em);
        root.queue = a;
        _pump();
    }

    // 重连 / 换局：直接清空，不补播（10.3.5 强制清空兜底）
    function reset() {
        root.queue = [];
        root.busy = false;
        root.punishOpen = false;
        stepTimer.stop();
    }

    // 已登记事件码（判据用：必须与 10.1 表一致）
    function registeredCodes() { return registry.codes(); }

    // ======================= 注册表 =======================
    // ★10.3.2 第 2 条：用 JS 对象注册，新增事件码只加一项。
    function _buildRegistry() {
        var table = {
            1:  root.onTurnChange,
            2:  root.onPhaseChange,
            3:  root.onCardMove,
            4:  root.onCardUse,
            5:  root.onDamage,
            6:  root.onHpChange,
            7:  root.onRecover,
            8:  root.onDying,
            9:  root.onDeath,
            10: root.onJudge,
            11: root.onPindian,
            12: root.onSkillFire,
            13: root.onChains,
            14: root.onFlip,
            15: root.onMarkChange,
            16: root.onEquipChange,
            17: root.onKingdomChange,
            18: root.onCardShown,
            19: root.onAskAnswered,
            20: root.onMessage,
            21: root.onGameStart
        };
        for (var k in table) registry.register(Number(k), table[k]);
    }

    // ======================= 队列泵 =======================
    function _pump() {
        if (root.busy) return;
        if (root.queue.length === 0) return;
        var a = root.queue.slice(0);
        var em = a.shift();
        root.queue = a;
        root._play(em);
        root.playedCount += 1;
        // reduceMotion：不做节拍等待，直接连播（只留状态变更）
        if (root.reduceMotion) { _pump(); return; }
        root.busy = true;
        stepTimer.restart();
    }

    function _play(em) {
        var code = Number(em.evt);
        // ① 表现（唯一分派点；未登记码返回 false → 计数，不报错）
        var handled = registry.dispatch(code, em);
        if (!handled) root.ignoredCount += 1;
        if (root.traceEvents)
            console.log("fx.play evt=" + code + " seq=" + Number(em.seq) + " ok=" + (handled ? 1 : 0));
        // ② 战报（10.2 方案 B）。★10.3.2 第 6 条：文案/音频出错**不得吞掉事件**——
        //   各自的失败只记日志（一次事件已经在 ① 里演完），后续事件照常入队播放。
        try { _writeBattleLog(em); }
        catch (e) { console.log("fx.battleLog.error=" + String(e)); }
        // ③ 音频（10.5，与动画同队列串行：同一次事件不播两遍）
        try { _playAudio(em); }
        catch (e2) { console.log("fx.audio.error=" + String(e2)); }
    }

    // ======================= 战报（10.2 方案 B） =======================
    function _logCtx() {
        return {
            cardName: function(raw) {
                if (!root.host || typeof root.host.cardName !== "function") return "";
                var v = root.host.cardName(Number(raw));
                return (v === undefined || v === null) ? "" : String(v);
            },
            skillName: function(id) {
                if (!root.host || typeof root.host.skillName !== "function") return "";
                var v = root.host.skillName(String(id));
                return (v === undefined || v === null) ? "" : String(v);
            }
        };
    }

    function _writeBattleLog(em) {
        if (!root.battleLogEnabled) return;
        var code = Number(em.evt);
        var reason = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        // 死亡奖惩同批折叠：首批开闸写一行，后续同 reason 的 CARD_MOVE 静默；跨事件关闸。
        if (code === 3 && reason === "punish") {
            if (root.punishOpen) return;
            root.punishOpen = true;
        } else {
            root.punishOpen = false;
        }
        var line = I18n.battleLine(em, _logCtx());
        if (line !== undefined && line !== null && String(line).length > 0) {
            // 取证：SGS_DEBUG 时打一行，L2 据此断言"战报真的生成了"（文案仍唯一出处 i18n）
            if (root.traceEvents) console.log("fx.battleLog=" + String(line));
            root.battleLog(String(line));
        }
    }

    // ======================= 音频（10.5） =======================
    function _playAudio(em) {
        if (!root.audioEnabled) return;
        var ctx = {
            cardCode: function(e2) {
                var cc = String(e2.cardCode === undefined || e2.cardCode === null ? "" : e2.cardCode);
                return cc;
            }
        };
        var a = AudioMap.forEvent(em, ctx);
        if (a) SgsAudio.play(a.id, a.group);
        var v = AudioMap.voiceForEvent(em, {
            heroOf: function(seat) {
                if (!root.host || typeof root.host.heroOf !== "function") return "";
                var h = root.host.heroOf(Number(seat));
                return (h === undefined || h === null) ? "" : String(h);
            }
        });
        if (v) SgsAudio.play(v.id, v.group);
    }

    // ======================= 21 类事件的处理函数 =======================
    // 约定：只改展示态 + 触发动效；不读 state_、不调 Query、不推演后续。
    function onTurnChange(em) {
        var seat = Number(em.seat);
        turnFx.play(seat);
        // 10.3.5 强制清空兜底：回合切换时残留牌位直接清（不播动画）
        stageChanged(-1, -1, "");
        aoeCleared();
        // 8.6.1：只在本人回合出「你的回合 · X阶段」横幅
        if (root.host && seat === Number(root.host.mySeat)) {
            var ph = (typeof root.host.currentPhase === "function")
                     ? Number(root.host.currentPhase()) : -1;
            bannerFx.play(ph);
        }
    }

    function onPhaseChange(em) {
        phaseFx.play(Number(em.value), String(em.skill ? em.skill : ""));
    }

    function onCardMove(em) {
        cardMoveFx.play(em);
        // ★真机上「使用牌入处理区」走的是 CARD_MOVE(reason=use_card)（engine.cpp:2301），
        //   EVT_CARD_USE(4) 只在【流离】改指时产生 —— 不在这里回填：
        //   ① 中央区左右两段的「出牌者 / 目标」标签在真机上永远是空值；
        //   ② 出牌字效（10.3.4 B 表【杀】/【闪】/【桃】逐牌类）永不出现。
        //   目标闪与分叉线仍需 `targets[]`，只在 CARD_USE 里画（不伪造目标）。
        var reason = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        if (Number(em.fromArea) === 3 && Number(em.toArea) === 2) {
            stageChanged(Number(em.seat), Number(em.target), "");
            if (reason === "use_card") cardUseFx.playName(em);
        }
    }

    function onCardUse(em) {
        var from = Number(em.seat);
        var tg = (em.targets && em.targets.length > 0) ? Number(em.targets[0]) : Number(em.target);
        stageChanged(from, tg, "");
        cardUseFx.play(em);
        // 10.3.4 A：确认态实线箭头。variant：拿牌/拆牌反向（steal）、求桃纯金（tao）
        var reason = String(em.reason === undefined || em.reason === null ? "" : em.reason);
        var variant = (reason === "steal" || reason === "gain") ? "steal"
                      : (reason === "tao" ? "tao" : "normal");
        var targets = [];
        if (em.targets && em.targets.length !== undefined) {
            for (var i = 0; i < em.targets.length; ++i) targets.push(Number(em.targets[i]));
        } else if (Number(em.target) >= 0) {
            targets.push(Number(em.target));
        }
        if (targets.length > 0) lineRequested(from, targets, variant);

        // 多目标 → AOE 队列条（8.11.6 / 10.3.4 A 分叉线）
        if (targets.length > 1) {
            var cn = (root.host && typeof root.host.cardName === "function")
                     ? String(root.host.cardName(Number(em.card))) : "";
            aoeStarted(cn, targets);
        }
    }

    function onDamage(em) {
        damageFx.playDamage(em);
        // 8.11.6：AOE 队列里"谁挨了"往前推一格（与 aoeAnswered 共用同一条队列）
        var t = Number(em.target);
        if (t >= 0) aoeDamaged(t);
    }

    function onHpChange(em) {
        damageFx.playHp(em);
    }

    function onRecover(em) {
        // 求桃成功 → 濒死态收口（10.3.1 五步序列第 ④ 步）
        if (root.host && Number(em.seat) === Number(dyingTaoFx.dyingSeat)) dyingTaoFx.stop();
        damageFx.playRecover(em);
    }

    function onDying(em) {
        var seat = Number(em.seat);
        dyingChanged(seat);
        dyingTaoFx.play(seat);
    }

    function onDeath(em) {
        dyingChanged(-1);
        dyingTaoFx.stopWith(true);  // ⑤ 全员放弃 → 桃形碎裂 → DeathFx 接阵亡（10.3.1）
        deathFx.play(em);
    }

    function onJudge(em) {
        judgeFx.play(em);
    }

    function onPindian(em) {
        pindianFx.play(em);
    }

    function onSkillFire(em) {
        var seat = Number(em.seat);
        var sid = String(em.skill ? em.skill : "");
        skillFired(seat, sid);
        skillFx.play(em);
        if (root.host && typeof root.host.markSkillUsed === "function" && sid.length > 0)
            root.host.markSkillUsed(seat, sid);
    }

    function onChains(em) {
        chainsFx.play(em, true);
    }

    function onFlip(em) {
        chainsFx.play(em, false);
    }

    function onMarkChange(em) {
        // 标记由座位快照刷出（8.10.4），这里只做一次数字脉冲提示
        damageFx.playMark(em);
    }

    function onEquipChange(em) {
        equipFx.play(em);
    }

    function onKingdomChange(em) {
        // 势力色由 RoleBadge 绑快照，表现层只做一次淡入提示
        turnFx.play(Number(em.seat));
    }

    function onCardShown(em) {
        cardShownFx.play(em);
    }

    function onAskAnswered(em) {
        // 10.3.5 RESPONSE 态 / 8.2.4 计时条归零由页面与 StageModel 各自消费；
        // 表现层只把 AOE 队列的"当前被询问者"往前推一格，并把座位号回填页面收 Ask。
        var seat = Number(em.seat);
        askAnswered(seat);
        aoeAnswered(seat);
    }

    function onMessage(em) {
        var mid = String(em.msgId === undefined || em.msgId === null ? "" : em.msgId);
        if (mid === "round_start") roundChanged(Number(em.value));
    }

    function onGameStart(em) {
        revealFx.play(em);
    }
}
