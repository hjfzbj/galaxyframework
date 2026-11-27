// qml/pages/GamePage.qml —— 对局主界面（UI 方案书 4.5.5 布局黄金约束）
//
// ★四区几何公式的**唯一实现**在 js/layout.js（4.5.5 四区几何公式），本页只调用，
//   不写任何区域宽高字面量（4.5.5 红线 1 / V3-3 静态检查扩展到几何字面量）：
//     MenuBar    = W × menuH                     (0, 0)
//     CenterArea = centerW × centerH             (0, menuH)
//     ChatArea   = chatW × centerH               (centerW, menuH)
//     UserArea   = W × userH（独占整行，横跨含聊天区在内的全宽）
// ★红线 2：中央表演区 stage 不得被任何常驻面板覆盖。座位按「左右两列 + 顶部一排」
//   贴边摆放，stage 占据中央留白；Ask 浮层是唯一允许临时遮挡的层（z=30，只覆盖中央区）。
// ★红线 3：用户区高度恒定 —— 全部取自 Layout.userH(H)，不随手牌张数 / Ask 面板变化。
// ★「返回」= 强制退出对局 = 逃跑（总体方案书 8.10），必须二次确认并走 GameClient
//   调用链，禁止做成纯界面回退。
// ★第 8 章：座位环改 SeatRing（8.1.2 / 8.1.3 运行时求解）、他人卡改 SeatUnit、
//   本人框改 MyHeroFrame、手牌改 HandArea（8.5.1）、stage 改 StageScene（10.3.5），
//   并接入 askState 达标态 / 出牌指示线 / AOE 队列 / hover 详情 / 身份推测。
//   ★四区几何、MenuBar / ChatArea / UserArea 四列 objectName 一律零改动（V4-14 / V5-6 / V5-8）。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../panels"
import "../fx"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt
import "../js/i18n.js" as I18n
import "../js/identity_table.js" as IdTable
// ★10.5：页面侧音效 id 只从映射表出（本页零音频 id 字面量）
import "../js/audio_map.js" as AudioMap
// ★9.2 实现约束：AskType 的一切语义（承载页 / 出牌阶段 / 需要什么牌）只由
//   ask_answer.js 的映射表回答。页面**不写** `Number(ask.type) === 13` 这类数值分支，
//   否则加一个类型就要改页面（14.6 第 1 条）。
import "../ask/ask_answer.js" as AskAnswer

Item {
    id: root

    // ======================= 4.5.5 四区几何 =======================
    readonly property int menuH: Layout.menuH(height)
    readonly property int userH: Layout.userH(height)
    readonly property int chatW: Layout.chatW(width)
    readonly property int centerW: width - chatW
    readonly property int centerH: height - menuH - userH
    // 宽高比保护：W/H > 2.0 时中央区左右各留 letterbox
    readonly property int letterbox: Layout.letterbox(width, height)

    // ======================= 用户区（★#193 官方布局重排） =======================
    // 行1 toolRow：托管（小，装备栏上方靠左）+ 阶段提示（条件，托管右侧）+ 状态小字
    // 行2：装备栏 | 手牌区（手牌数在右）| MyHeroFrame（最右，原托管/阶段位置）
    readonly property real userPad: Layout.userPad()
    readonly property real userGap: Layout.userGap()
    readonly property real userInnerH: Layout.userInnerH(height)
    readonly property real toolH: Layout.toolRowH(height)
    readonly property real equipW: Layout.equipRailW(width)
    readonly property real heroW: Layout.myHeroW(width, height, SgsTheme.ratio.hero)
    readonly property real handW: Layout.handAreaW(width, height, SgsTheme.ratio.hero)
    readonly property real col1X: userPad
    readonly property real col2X: col1X + equipW + userGap
    readonly property real col3X: width - userPad - heroW   // ★MyHeroFrame 最右
    readonly property real row2Y: userPad + toolH + userGap  // 行2 顶（装备栏/手牌区/武将框）
    readonly property real row2H: userInnerH - toolH - userGap

    // ======================= 数据 =======================
    readonly property var self: gameClient.selfSeatInfo
    // ★2026-11-22：本人身份（sgs::RoleId）。开局 GameStartPush 后才有效；
    //   身份提示由「开局金框文字」承担，不再只靠座位卡上的小徽章。
    readonly property int myRoleId: (root.self && root.self.role !== undefined
                                     && Number(root.self.role) !== 255)
                                    ? Number(root.self.role) : -1
    readonly property var ask: gameClient.currentAsk
    // ★2026-11-22 主动技「由玩家点按钮才发动」：
    //   引擎在出牌阶段会先发一个 YES_NO（prompt = 技能 id）询问是否发动主动技。
    //   官方交互不是自动弹模态框，而是**技能按钮高亮 → 玩家点技能才进入选牌/选目标**。
    //   因此这里识别「prompt 命本人主动技 id」的 Ask，暂缓弹窗，交给技能胶囊 + 提示条。
    readonly property string activeSkillAskId: {
        if (!root.hasAsk || Number(root.ask.type) !== 0) return "";
        var p = String(root.ask.prompt ? root.ask.prompt : "");
        if (p.length === 0) return "";
        var ms = root.mySkills || [];
        for (var i = 0; i < ms.length; ++i) {
            if (String(ms[i].id) === p && String(ms[i].kind) === "active") return p;
        }
        return "";
    }
    readonly property bool skillAskDeferred: root.activeSkillAskId.length > 0
    // 主动技提示条的按钮可用性：仅在「确有待答的主动技询问」且未超时时可点
    readonly property bool skillAskAnswerable:
        root.skillAskDeferred && root.hasAsk && !root.askTimedOut
    // ★加 !! 的原因：currentAsk 为"无效 QVariant"时 QML 侧拿到的是 undefined，
    //   `undefined && x` 的结果仍是 undefined，直接绑给 bool 会告警
    //   "Unable to assign [undefined] to bool"。!! 把它收敛成 false。
    // ★8.7：`hasAsk` 必须**同时**确认这条 Ask 是发给本人的（`currentAsk.seat == mySeat`）。
    //   原实现只看 `ask.type !== undefined`，一旦协议把别人的 Ask 误投给本端（或重连后
    //   残留），本人会看到别人的选项、还替别人倒计时。缺 `seat` 字段视为本人（旧基线兼容）。
    readonly property int askSeatOf: (ask && ask.seat !== undefined)
                                     ? Number(ask.seat) : -1
    readonly property bool askIsMine: root.askSeatOf < 0
                                      || root.askSeatOf === Number(gameClient.mySeat)
    readonly property bool hasAsk: !!ask && ask.type !== undefined && root.askIsMine
    readonly property bool isMyTurn: gameClient.turnSeat >= 0 && gameClient.turnSeat === gameClient.mySeat
    // 4.5.5 PromptStrip：仅本人回合 / 本人 currentAsk 时**创建**（不是隐藏）
    readonly property bool showPrompt: root.isMyTurn || root.hasAsk
    readonly property int seatCount: {
        // ★V8-23 / V8-24 诊断开关 `--seat-count N`：只改「先看几人局」的展示数据，
        //   不改协议、不发请求、不写 GameClient（与 --page 同一性质）。
        if (typeof startupSeatCount !== "undefined"
                && Number(startupSeatCount) >= 2 && Number(startupSeatCount) <= 8)
            return Math.round(Number(startupSeatCount));
        var n = Number(gameClient.roomInfo.seat_count ? gameClient.roomInfo.seat_count : 0);
        if (n > 0) return n;
        n = gameClient.playerCount;
        return n > 0 ? n : 8;                 // 2.2 G-20 降级：缺值按 8 人占位
    }
    // 8.1 座位映射：他人座位按 (seat - mySeat + N) % N 排到第 1…N-1 个槽位。
    // ★这是**几何映射**不是规则：号位语义仍由服务端 seat 决定，坐下 → 开局不换号。
    readonly property var otherSeats: {
        var out = [];
        var n = root.seatCount;
        var me = gameClient.mySeat >= 0 ? gameClient.mySeat : 0;
        for (var i = 1; i < n; ++i) out.push((me + i) % n);
        return out;
    }
    readonly property string marqueeText: {
        var a = gameClient.announcements;
        // ★2026-11-22：无公告时不再伪造「暂无公告 · 移入可暂停滚动」占位文案。
        //   旧文案既不符事实（没有公告），也永远不会滚动，是"横幅一点不动"的直接观感来源。
        //   行业标准：无公告就不出现横幅（区域留空）。
        if (!a || a.length === 0) return "";
        var s = "";
        for (var i = 0; i < a.length; ++i) {
            s += "〈" + String(a[i].title ? a[i].title : "公告") + "〉｜"
                 + String(a[i].content ? a[i].content : "") + "　　";
        }
        return s;
    }

    // ======================= 第 8 章：展示层派生数据（QML 不算规则） =======================
    // ★8.2.4 / V8-45 达标态：唯一时间源是脱敏广播 AskStatePush(0x1114) 的 timeoutMs。
    //   本地单调钟只负责「广播到达后按墙钟收缩」，绝不拿 roomInfo.play_time_sec
    //   冒充 ask_time_ms_default（V8-44 红线），降级链固定 askState → askTimeMsDefault
    //   → 静态满条。★V8-46：本页只读 7 个公开键，绝不碰 options / hero_candidates /
    //   card id / prompt 明文 / 手牌 / 判定区内容。
    readonly property var askPub: gameClient.askState || ({})
    readonly property int pubDeciderSeat: {
        var v = Number(root.askPub.deciderSeat);
        return isNaN(v) ? -1 : v;
    }
    readonly property int pubTimeoutMs: {
        var v = Number(root.askPub.timeoutMs);
        return isNaN(v) ? 0 : Math.max(0, v);
    }
    readonly property string pubAskType: String(root.askPub.askType ? root.askPub.askType : "")
    readonly property bool hasAskState: root.pubTimeoutMs > 0 && root.pubDeciderSeat >= 0
    readonly property string timerMode: root.hasAskState ? "exact"
        : (Number(gameClient.askTimeMsDefault) > 0 ? "reference" : "static")

    // ★8.7 单调钟：`askStartMs` / `turnStartMs` 存的是 **SgsMonotonicClock 读数**
    //   （进程启动起的单调毫秒），不是墙钟时间戳。原实现用 `Date.now()`，NTP 校时
    //   或用户改系统时间会让倒计时跳变甚至倒退（2.5 第 6 条 / 8.7 明令禁 wall clock）。
    property real askStartMs: 0
    property real turnStartMs: 0
    property int askTick: 0
    readonly property int askRemainMs: {
        var t = root.askTick;                       // 显式依赖：唯一 Timer 每 200ms 触发重算
        if (root.pubTimeoutMs <= 0) return 0;
        var el = SgsMonotonicClock.nowMs() - root.askStartMs;
        return Math.max(0, root.pubTimeoutMs - Math.round(el) + t * 0);
    }
    readonly property int timerTotalMs: root.timerMode === "exact" ? root.pubTimeoutMs
        : (root.timerMode === "reference" ? Number(gameClient.askTimeMsDefault) : 0)
    readonly property int timerRemainingMs: {
        if (root.timerMode === "exact") return root.askRemainMs;
        if (root.timerMode === "reference") {
            var el2 = SgsMonotonicClock.nowMs() - root.turnStartMs;
            return Math.max(0, root.timerTotalMs - Math.round(el2));
        }
        return 0;
    }
    // ★8.7「同源不重复计时」：**全页只此一个** 200ms Timer。它只做两件事——
    //   ① 推进 `askTick` 让所有条重算同一个单调读数；② 到点把面板置超时态。
    //   原实现有两套 200ms Timer（本处 + 下方 askRemaining 递减），两套各自计时
    //   会漂移，导致 PromptStrip 的条与 PlayTimerBar 对不上。
    Timer {
        interval: 200
        repeat: true
        running: root.timerMode !== "static" || (root.hasAsk && root.askRemaining > 0)
        onTriggered: {
            root.askTick += 1;
            if (root.pubTimeoutMs > 0) {
                root.askRemaining = root.askRemainMs;
                if (root.askRemaining === 0) root.askTimedOut = true;   // G-03：超时面板禁用
            } else if (root.hasAsk && root.askRemaining > 0) {
                // 本人 Ask 未带 timeout_ms（旧基线）→ 仍按本地秒表递减，但同样只用本 Timer
                root.askRemaining = Math.max(0, root.askRemaining - interval);
                if (root.askRemaining === 0) root.askTimedOut = true;
            }
            // ★10.5 C21：剩余 ≤5 秒提醒一次（C22 超时音由 onAskTimedOutChanged 统一出）
            if (root.hasAsk && !root.askTimedOut && !root.askWarn5
                    && root.askRemaining > 0 && root.askRemaining <= 5000) {
                root.askWarn5 = true;
                root.playUiSfx("warning5");
            }
        }
    }
    Connections {
        target: gameClient
        function onAskStateChanged() {
            root.askStartMs = SgsMonotonicClock.nowMs();
            root.askTick += 1;
            // 8.11.5：当前被询问者变化时重画求桃金线（decider 只来自脱敏广播）
            root.refreshTargetLines();
        }
        function onTurnChanged() {
            root.turnStartMs = SgsMonotonicClock.nowMs();
            root.askTick += 1;
            // 8.6.1 本人回合横幅已移到表现层（EventFxLayer → TurnBannerFx），
            //   由 EVT_TURN_CHANGE(1) 驱动；这里只收濒死提示灯（濒死只在当局窗口内有效）。
            root.dyingSeat = -1;
            root.refreshTargetLines();
        }
        function onEventPushed(em) { root.onGameEvent(em); }
        // ★9.4 / G-03：服务端 Ask 超时（0x1110）→ 面板禁用 + 「已超时，系统代答」。
        //   本地 200ms 单调钟只是同源兜底；权威来自这条信号。
        function onAskTimedOut(askSeq) { root.askTimedOut = true; }
        // ★2026-11-24 全员选将完成（GameStart 事件）：选将浮层收口后才提示身份
        //   （与 Component.onCompleted / onMyRoleIdChanged 的门控同口径）。
        function onHeroPickDoneChanged() {
            if (gameClient.heroPickDone && root.myRoleId >= 0) identityHint.show();
        }
    }

    // ======================= 第 10 章：表现层上下文（fxHost） =======================
    // ★只提供**展示数据**：布局坐标（seatRing 求解结果）、静态牌库查表（cardName）、
    //   技能中文名（heroSkills 展示模型）。**不含任何规则 Query** —— fx 层因此不越权
    //   （V10-12：qml/fx/ 内零 queryLegal*/isCardPlayable/state 调用）。
    QtObject {
        id: fxHost

        readonly property int mySeat: Number(gameClient.mySeat)
        readonly property int centerW: root.centerW

        function seatRect(seat) {
            var r = seatRing.rectOf(Number(seat));
            if (!r) return null;
            // rectOf 返回 {x,y,w,h}（SeatRing 内部口径）；这里统一成小写键给 fx 层
            return { x: Number(r.x), y: Number(r.y),
                     w: Number(r.w !== undefined ? r.w : r.width),
                     h: Number(r.h !== undefined ? r.h : r.height) };
        }
        function seatCenter(seat) {
            var n = Number(seat);
            if (n === Number(gameClient.mySeat)) return root.mySeatCenter();
            var c = seatRing.centerOf(n);
            return (c && c.x >= 0) ? { x: c.x, y: c.y } : null;
        }
        function seatName(seat) {
            var n = Number(seat);
            return n >= 0 ? Fmt.cnSeat(n + 1) : "系统";
        }
        function cardName(raw) { return String(gameClient.cardName(Number(raw)) || ""); }
        // 技能中文名 / 档位：数据源是 heroSkills() 的展示模型（mySkills / seatSkills）
        function _skillRow(id) {
            var s = String(id);
            if (s.length === 0) return null;
            var lists = [root.mySkills];
            for (var k in root.seatSkills) lists.push(root.seatSkills[String(k)] || []);
            for (var i = 0; i < lists.length; ++i) {
                var L = lists[i] || [];
                for (var j = 0; j < L.length; ++j)
                    if (String(L[j].id) === s) return L[j];
            }
            return null;
        }
        function skillName(id) {
            var row = _skillRow(id);
            return row ? String(row.name) : "";
        }
        function skillScheme(id) {
            var row = _skillRow(id);
            if (!row) return "skill";
            var k = String(row.kind ? row.kind : "");
            if (k === "locked") return "shan";        // 锁定技：银白
            if (k === "lord") return "gold";          // 主公技：金
            return "skill";                            // 主动 / 触发：技能色
        }
        function heroOf(seat) {
            var n = Number(seat);
            if (n === Number(gameClient.mySeat))
                return String(root.self && root.self.heroId ? root.self.heroId : "");
            var p = root.seatPlayers[String(n)] || ({});
            return String(p.heroId ? p.heroId : "");
        }
        // 武将中文名（开局揭晓「武将逐个翻亮」用，10.1 第 21 行）：
        //   只查静态武将表（G-12 heroInfo），不读任何对局状态。
        function heroName(seat) {
            var id = heroOf(seat);
            if (id.length === 0) return "";
            var info = gameClient.heroInfo(id) || ({});
            return String(info.name ? info.name : "");
        }
        // 座位数（开局揭晓按座位序逐个翻亮的终止条件）
        function seatCount() { return Number(root.seatCount); }
        function myRole() {
            return (root.self && root.self.role !== undefined) ? Number(root.self.role) : -1;
        }
        function lordSeat() { return Number(gameClient.lordSeat); }
        function currentPhase() { return Number(gameClient.phaseId); }
        function markSkillUsed(seat, sid) {
            root.markSkillUsed(Number(seat), String(sid === undefined || sid === null ? "" : sid));
        }

        // 中央区几何（stage 由 SeatRing 求解，页面不再算第二套）
        function stageCenter() {
            var s = seatRing.stage;
            return { x: s.x + s.w / 2, y: s.y + s.h / 2 };
        }
        function stageTopCenter() {
            var s = seatRing.stage;
            return { x: s.x + s.w / 2, y: s.y + SgsTheme.dp(8) };
        }
        function bannerRect() {
            return { x: 0, y: 0, w: ringArea.width, h: infoBar.height };
        }
        // 牌堆位 / 弃牌位 / 手牌区的"视觉锚点"（与 StageScene 的左右两段同口径：
        // 左段 0.22 的中心 = 0.11、右段 0.78~1.0 的中心 = 0.89）。
        function deckPoint() {
            var s = seatRing.stage;
            return { x: s.x + s.w * 0.11, y: s.y + s.h * 0.35 };
        }
        function discardPoint() {
            var s = seatRing.stage;
            return { x: s.x + s.w * 0.89, y: s.y + s.h * 0.35 };
        }
        function handPoint() {
            return { x: root.width * 0.5, y: root.height - root.userH * 0.45 };
        }
        function equipSlotPoint(seat) {
            var r = seatRect(seat);
            return r ? { x: r.x + r.w / 2, y: r.y + r.h * 0.7 } : null;
        }
    }

    // ======================= 第 10 章：表现态回填（fx 层 → 页面属性） =======================
    // ★页面只接"表现态变成了什么"，不再自己判断"哪个事件该干什么"（10.3.2 第 2 条）。
    Connections {
        target: fxLayer

        function onDyingChanged(seat) {
            root.dyingSeat = Number(seat);
            root.refreshTargetLines();
        }
        function onRoundChanged(n) {
            var v = Number(n);
            if (!isNaN(v) && v > 0) root.roundNo = v;     // 8.11.9 权威轮次
        }
        function onStageChanged(sourceSeat, targetSeat, cardName) {
            root.stageSourceSeat = Number(sourceSeat);
            root.stageTargetSeat = Number(targetSeat);
            root.stageCardName = String(cardName === undefined || cardName === null ? "" : cardName);
            root.stageSourcePoint = root.stageEnterPoint(Number(sourceSeat));
        }
        function onSkillFired(seat, skillId) {
            var sid = String(skillId === undefined || skillId === null ? "" : skillId);
            root.firedSkillId = sid;
            root.firedSeat = Number(seat);
            if (sid.length > 0) {
                root.firedSeq = root.firedSeq + 1;
                if (!SgsTheme.reduceMotion) skillPulseAnim.restart();
                // 「已发动」标记由 fx 层调 host.markSkillUsed（同一处，不重复）
            }
        }
        function onAoeStarted(cardName, targets) {
            var arr = [];
            if (targets && targets.length !== undefined) {
                for (var i = 0; i < targets.length; ++i) arr.push(Number(targets[i]));
            }
            root.aoeTargets = arr;
            root.aoeResponded = [];
            root.aoeHurt = [];
            var cn = String(cardName === undefined || cardName === null ? "" : cardName);
            root.aoeCardName = cn.length > 0 ? cn : "群体锦囊";
            root.aoeActive = arr.length > 1;
        }
        function onAoeAnswered(seat) {
            if (!root.aoeActive) return;
            var r = root.aoeResponded.slice(0);
            var s = Number(seat);
            if (r.indexOf(s) < 0) r.push(s);
            root.aoeResponded = r;
            root.playUiSfx("aoe");           // 10.5 C20 AOE 逐目标推进（每目标一次）
            if (root.aoeResponded.length + root.aoeHurt.length >= root.aoeTargets.length)
                aoeHideTimer.restart();
        }
        function onAoeDamaged(seat) {
            if (!root.aoeActive) return;
            var h = root.aoeHurt.slice(0);
            var t = Number(seat);
            if (h.indexOf(t) < 0) h.push(t);
            root.aoeHurt = h;
            if (root.aoeResponded.length + root.aoeHurt.length >= root.aoeTargets.length)
                aoeHideTimer.restart();
        }
        function onAoeCleared() { root.clearAoe(); }
        // 10.3.4 A：确认态指示线由表现层判定语义（来源 / 目标 / 反向），页面只负责
        //   "用 seatRing 解出的中心点连成贝塞尔弯"——控制点依赖布局，属页面职责。
        function onLineRequested(fromSeat, targets, variant) {
            root.drawConfirmLines(Number(fromSeat), targets, String(variant));
        }
        // 9.4：Ask 浮层收起只认 EVT_ASK_ANSWERED(19) 指向本人座位（服务端已确认）。
        function onAskAnswered(seat) {
            if (root.hasAsk && Number(seat) === Number(gameClient.mySeat))
                root.askAnswered = true;
        }
        // 10.2 方案 B：本地战报行由 fx 层生成（文案唯一出处 i18n.battleLine），
        // 这里只负责写进 ChatListModel（与 0x1112 GameLogPush 同一入口，5.5.2）。
        function onBattleLog(text) {
            var t = String(text === undefined || text === null ? "" : text);
            if (t.length === 0) return;
            if (gameClient.chatMessages) gameClient.chatMessages.appendBattleLog(t);
            // ★空态判据同源：本地战报不经 0x1112（服务端至今无发送点），只写模型不会
            //   让 onGameLogReceived 触发 → 不在这里计数就会出现「有战报但显示暂无战报」。
            root.battleCount += 1;
        }
    }
    Component.onCompleted: {
        root.askStartMs = SgsMonotonicClock.nowMs();
        root.turnStartMs = SgsMonotonicClock.nowMs();
        root.uiReady = true;
        // ★M-4 / V4-15 取证开关（main.cpp --exit-confirm）：走真实 confirmExit()
        //   弹出二次确认框；延后一帧等 DialogLayer 就绪，不触发 onOk、不发协议。
        if (typeof startupExitConfirm !== "undefined" && startupExitConfirm)
            Qt.callLater(function() { root.confirmExit(); });
        // ★2026-11-24 官方流程：GameStartPush 提前到选将开始前，身份此时已随快照下发，
        //   但**身份提示必须等选将结束（heroPickDone）**再弹，否则玩家在选将前就看到
        //   「您当前的身份是反贼」，与官方流程（选将对话框内提示身份）重复且顺序错误。
        if (root.myRoleId >= 0 && gameClient.heroPickDone) identityHint.show();
    }
    // ★2026-11-22 开局身份文字提示：身份由 GameStartPush 下发（MY_ROLE），
    //   到达后弹一次「您当前的身份是反贼」。必须挂在 root 作用域——
    //   写进中心区子项会被当成子项的不存在属性（实测 QML 告警）。
    onMyRoleIdChanged: if (root.myRoleId >= 0 && gameClient.heroPickDone) identityHint.show()

    // 8.2.1 / 8.10 / 8.11.2 展示数据：距离、攻击范围、合法目标、技能名一律来自 C++ Query，
    // QML 只做「映射成 Map<seat, value>」的搬运，不做任何规则判断（1.3 约束①）。
    readonly property var seatPlayers: {
        var m = {};
        var pl = gameClient.players;
        if (!pl) return m;
        for (var i = 0; i < root.otherSeats.length; ++i) {
            var s = root.otherSeats[i];
            m[String(s)] = pl.playerAt(s) || ({});
        }
        return m;
    }
    readonly property var seatSkills: {
        var m = {};
        for (var i = 0; i < root.otherSeats.length; ++i) {
            var s = root.otherSeats[i];
            var p = root.seatPlayers[String(s)] || ({});
            m[String(s)] = root.normalizeSkills(String(p.heroId ? p.heroId : ""),
                                                p.grantedSkills || []);
        }
        return m;
    }
    readonly property var seatDistances: {
        var m = {};
        var me = gameClient.mySeat;
        if (me < 0) return m;
        for (var i = 0; i < root.otherSeats.length; ++i) {
            var s = root.otherSeats[i];
            m[String(s)] = gameClient.distanceTo(me, s);
        }
        return m;
    }
    readonly property int myAttackRange: gameClient.mySeat >= 0
                                          ? gameClient.attackRangeOf(gameClient.mySeat) : -1
    readonly property int myHandLimit: gameClient.mySeat >= 0
                                        ? gameClient.handLimitOf(gameClient.mySeat) : -1
    readonly property int myHandCount: gameClient.handCards
                                        ? gameClient.handCards.count() : 0
    readonly property var mySkills: root.normalizeSkills(
        String(root.self && root.self.heroId ? root.self.heroId : ""),
        (root.self && root.self.grantedSkills) ? root.self.grantedSkills : [])

    // 8.9 / 10.3.4：合法目标集合只来自 queryLegalTargets()，草稿指示线据此画分叉虚线。
    property var legalTargets: []
    property var selCardIds: []
    property var confirmLines: []

    // 8.11.6 AOE 群体结算队列（数据来自 em.targets / EVT_ASK_ANSWERED / EVT_DAMAGE）
    property bool aoeActive: false
    property var aoeTargets: []
    property var aoeResponded: []
    property var aoeHurt: []
    property int aoeCurrentSeat: root.aoeActive ? root.pubDeciderSeat : -1
    property string aoeCardName: ""
    // ★第 10 章：AOE 队列的状态由 EventFxLayer 统一驱动（emit aoeStarted/aoeAnswered/
    //   aoeDamaged/aoeCleared），本页只保留这些展示属性供 AoeFx 绑定。
    // 10.3.5 中央处理区三段（牌名不编造：查不到走「?」牌背）
    property string stageCardName: ""
    property int stageSourceSeat: -1
    property int stageTargetSeat: -1
    // 10.3.5 ENTER 飞行起点（StageScene 坐标）；来源未知时为 (-1,-1)
    property point stageSourcePoint: Qt.point(-1, -1)

    // 8.11.5 濒死与求桃：EVT_DYING(8) 点灯 → EVT_DEATH(9) / EVT_RECOVER(7) / 回合切换收灯。
    // ★只做呈现：濒死座位、当前被询问者都来自服务端事件与 askState，QML 不推断求桃顺序
    //   （服务端不下发顺序表，8.11.5 明写「不显示接下来轮到谁」）。
    property int dyingSeat: -1

    // 8.10.2 技能发动脉冲：EVT_SKILL_FIRE(12) 的 skill 命中哪一枚 chip，哪一枚亮 240ms。
    // ★纯展示态：不判断"能否发动"，只把服务端已经发生的事件映射成高亮（8.10 红线）。
    property string firedSkillId: ""
    property int firedSeat: -1
    property int firedSeq: 0
    property real skillPulse: 0
    // 8.10.2 / 8.10.3：限定技 / 觉醒技「已发动」= 纯本地展示态 { seat: { skillId: true } }。
    // ★只由 EVT_SKILL_FIRE(12) 点亮，不上传、不写 state_、不入录像、不参与录像回放。
    property var usedSkills: ({})

    // 8.10.2 SkillRail / 他人 SkillChip 的 hover 全文浮层（全页唯一，避免被 PlayStrip 裁切）
    property Item skillTipAnchor: null
    property string skillTipTitle: ""
    property string skillTipBody: ""

    SequentialAnimation {
        id: skillPulseAnim
        NumberAnimation { target: root; property: "skillPulse"; from: 0.0; to: 1.0; duration: 120 }
        NumberAnimation { target: root; property: "skillPulse"; from: 1.0; to: 0.0; duration: 120 }
    }

    // 出牌记录空态计数（显示层判据；数据本体在 ChatListModel(kind=BattleLog)，5.5.2）
    // ★0x1112 GameLogPush → GameClient 同时进 ChatListModel(appendBattleLog) 与本信号；
    //   显示走 model 按 kind 分流，这里只数条数供「暂无战报」空态判断。
    property int battleCount: 0
    // ★8.11.9 第 N 轮：**权威值只来自 `evt=20 (round_start)` 的 value**（服务端
    //   `round_no`）。`roomInfo` 里从来没有 `round` 键 —— 旧实现读它恒得 undefined
    //   并回落成 1，整局永远显示「第 1 轮」（本轮复审确认的落地缺口）。
    //   新对局上升沿归 1；快照不下发轮次时保留本地最后一次事件值。
    property int roundNo: 1
    // 手牌选中集合（纯 UI 态，不进协议、不写 GameClient）
    property var selCards: []
    property int askRemaining: 0
    property bool askTimedOut: false
    // ★9.4：收到 EVT_ASK_ANSWERED(19) 指向本人座位后，Ask 浮层立即收起
    //   （禁止客户端在提交后自行乐观关闭；只认服务端这条事件）
    property bool askAnswered: false
    // ★QML 实测陷阱：onXxxChanged 在属性**初始赋值**时也会触发（早于 Component.onCompleted），
    //   此刻 myHeroFrame / seatRing / targetLines 尚未创建。用 uiReady 挡住早期的
    //   mapToItem / id 引用，避免启动瞬间抛 ReferenceError（V8-42 零 QML 报错）。
    property bool uiReady: false

    Connections {
        target: gameClient
        function onGameLogReceived(seq, text) { root.battleCount += 1; }
        function onGameStateChanged() {
            // 新对局开始（inGame 上升沿）清零上一局计数；结算后保留当局战报
            if (gameClient.inGame && !root._inGamePrev) {
                root.battleCount = 0;
                root.roundNo = 1;      // 8.11.9：新对局轮次归 1，等 evt=20 覆写
            }
            root._inGamePrev = gameClient.inGame;
        }
    }
    property bool _inGamePrev: false

    onAskChanged: {
        root.askTimedOut = false;
        root.askAnswered = false;
        root.askWarn5 = false;
        root.askRemaining = (root.ask && root.ask.timeout_ms) ? Number(root.ask.timeout_ms) : 0;
        root.selCards = [];
        root.selCardIds = [];
        root.legalTargets = [];
        root.refreshTargetLines();
    }

    // ★10.5 C21 / C22：Ask 倒计时「剩余 5 秒」只提醒一次；归零只播一次超时音。
    //   两条都挂在**唯一**的计时读数上（与 8.7 同源计时一致），不另起 Timer。
    property bool askWarn5: false
    onAskTimedOutChanged: if (root.askTimedOut) root.playUiSfx("timeout")

    // ★原此处另起一个 200ms Timer 递减 `askRemaining`（与上方 Timer 各算一套），
    //   已按 8.7「同源不重复计时」合并进上方**唯一** Timer —— 同一单调读数、
    //   同一 tick 推进，PromptStrip 的 CountdownBar 与 PlayTimerBar 不再互相漂移。

    // ======================= 0 层：桌面背景 =======================
    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.bgTable
    }

    // ======================= 5 层：濒死全屏边缘红色渐晕（8.11.5）=======================
    // ★低强度、只压四条边（各 6% 边长），中间完全透明：不遮挡手牌 / 按钮 / 聊天，
    //   也不吃鼠标（enabled:false）。纯 Rectangle.gradient，零位图、零 Blur（3.7.4）。
    Item {
        objectName: "sgs.dyingVignette"
        anchors.fill: parent
        z: 5
        enabled: false
        visible: root.dyingSeat >= 0
        opacity: 0.30
        Rectangle {
            anchors.top: parent.top
            width: parent.width
            height: Math.round(parent.height * 0.06)
            gradient: Gradient {
                GradientStop { position: 0.0; color: SgsTheme.color.danger }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: Math.round(parent.height * 0.06)
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: SgsTheme.color.danger }
            }
        }
        Rectangle {
            anchors.left: parent.left
            width: Math.round(parent.width * 0.05)
            height: parent.height
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: SgsTheme.color.danger }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }
        Rectangle {
            anchors.right: parent.right
            width: Math.round(parent.width * 0.05)
            height: parent.height
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: SgsTheme.color.danger }
            }
        }
    }

    // ======================= 菜单栏 MenuBar =======================
    Item {
        id: menuBar
        objectName: "sgs.menuBar"
        z: 10
        x: 0
        y: 0
        width: root.width
        height: root.menuH

        Rectangle {
            anchors.fill: parent
            color: SgsTheme.color.bgBase2
            opacity: 0.94
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            color: SgsTheme.color.goldDim
        }

        // ---- 公告横幅（左，弹性占宽，右界 0.62·W）----
        // ★2026-11-22：与首页共用 SgsMarqueeBar —— 滚动 repeatCount 次后自动收起，
        //   不再无限循环；收起后此区域留空（等同没有公告栏）。
        SgsMarqueeBar {
            x: SgsTheme.size("gapLg")
            y: SgsTheme.size("gapLg") / 2
            width: Math.max(0, root.width * 0.62 - SgsTheme.size("gapLg"))
            height: root.menuH - SgsTheme.size("gapLg")
            flat: true
            text: root.marqueeText
            onClicked: AppUi.openSubPage("pages/AnnouncePage.qml")
        }

        // ---- 右按钮组：设置 / 皮肤 / 返回（★#190 菜单栏纯图标 + hover 文字提示）----
        Row {
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapLg")
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapMd")

            GiltIconButton {
                size: SgsTheme.size("iconBtn")
                iconId: "settings"
                text: "设置"
                // 不中断对局（4.5.5 MenuBar 表）
                onClicked: AppUi.openSubPage("pages/SettingsPage.qml")
            }
            GiltIconButton {
                size: SgsTheme.size("iconBtn")
                iconId: "skin"
                text: "皮肤"
                onClicked: {
                    AppUi.toast("皮肤选择见设置页「主题」分组（A-01 降级口径）");
                    AppUi.openSubPage("pages/SettingsPage.qml");
                }
            }
            GiltIconButton {
                size: SgsTheme.size("iconBtn")
                iconId: "back"
                text: "退出对局"
                onClicked: root.confirmExit()
            }
        }
    }

    // ======================= 中央区域 CenterArea =======================
    Item {
        id: centerArea
        objectName: "sgs.centerArea"
        z: 10
        x: root.letterbox
        y: root.menuH
        width: root.centerW - root.letterbox * 2
        height: root.centerH

        // ---- 牌局信息条（第 N 轮 / 阶段 / 牌堆 —）----
        Rectangle {
            id: infoBar
            objectName: "sgs.gameInfoBar"
            // ★8.1.1：`(padX, padY, …, 28)` —— 内缩、高 28dp。宽度取**让位值**：
            //   8.1.1 原写全宽 `centerW-2·padX`，但 8.1.2/8.1.4 的顶排 `topY=25`
            //   落在本条的 12–40 带内，1280×800 实测被座位卡切断金色下边框。
            //   8.1.3 红线要求 8.1.4 坐标表零改动、3–8 人 seatW 恒 127，故本条
            //   改为右缘收在「最左一张顶排座位卡」左边再退 gap（layout.js::infoBarW）。
            x: Layout.padX
            y: Layout.padY
            width: Layout.infoBarW(parent.width, seatRing.nTop, seatRing.seatW,
                                   Layout.padX, SgsTheme.dp(12))
            height: Layout.gameInfoH(root.centerH)
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.bgPanel
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim

            Text {
                anchors.fill: parent
                anchors.leftMargin: SgsTheme.size("gapMd")
                anchors.rightMargin: SgsTheme.size("gapMd")
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                // ★8.11.9：协议不下发牌堆剩余张数 → 恒显 "—"，禁止显示总数
                // ★阶段名走 SgsIcons.phaseName（六段名唯一来源，0 基）；不要用 i18n 的
                //   ask 提示串（那是整句提示，塞进信息条会被 elide 成半个词）。
                // ★8.1.1 只列三项（第 N 轮 / 阶段 / 牌堆）：「你的回合 / 等待 N 号位
                //   操作」归 8.6.1 的 PlayTimerBar（非本人回合改显）与 turnBanner，
                //   本条已按顶排让位收窄，再塞第四项必被 elide 掉半句。
                text: "第 " + String(root.roundNo) + " 轮"
                      + "　阶段 " + (SgsIcons.phaseName(Number(gameClient.phaseId)) || "—")
                      + "　牌堆 —"
                color: root.isMyTurn ? SgsTheme.color.goldBright : SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // 8.6.1 全局出牌计时概览条：与 Ask CountdownBar / 座位 SeatTimerBar
        // 同源不重复计时，只读注入 totalMs / remainingMs，组件自己不起 Timer。
        // ★行高 18dp = 6dp 条（8.1.1 定值）+ 12dp 文字位：非本人回合条隐藏、改显
        //   「等待 X 号位操作」，6dp 高放不下 12sp 字（原先只给 6dp，文字溢出到
        //   信息条上）。行 y = 42，底 60 < 8 人局最上一张侧列座位 y=61.25。
        PlayTimerBar {
            id: playTimer
            objectName: "sgs.playTimerBar"
            x: Layout.padX
            y: infoBar.y + infoBar.height + SgsTheme.dp(2)
            width: Layout.infoBarW(parent.width, seatRing.nTop, seatRing.seatW,
                                   Layout.padX, SgsTheme.dp(12))
            height: SgsTheme.dp(18)
            totalMs: root.timerTotalMs
            remainingMs: root.timerRemainingMs
            active: root.isMyTurn && root.timerMode !== "static"
            waitingText: (!root.isMyTurn && gameClient.turnSeat >= 0)
                         ? ("等待 " + String(gameClient.turnSeat + 1) + " 号位操作") : ""
            reduceMotion: SgsTheme.reduceMotion
        }

        // ---- 4.5.8 / 2026-11-22 开局身份文字提示 ----
        // 用户实测：身份原先只体现为座位卡上的小徽章，且选将卡上的「主公候选」角标
        // 容易让人误读为「我的身份」。现在身份以**文字**明确提示一次：
        //   「您当前的身份是反贼 / 主公 / 忠臣 / 内奸」，3.6s 后淡出，不遮挡操作。
        Rectangle {
            id: identityHint
            objectName: "sgs.identityHint"
            visible: opacity > 0.01
            opacity: 0
            z: 40
            // 中央表演区顶边（几何由 SeatRing 求解，经 fxHost 只读搬运）
            x: fxHost.stageTopCenter().x - width / 2
            y: fxHost.stageTopCenter().y + SgsTheme.dp(6)
            width: identityLabel.implicitWidth + SgsTheme.size("gapXl") * 2
            height: SgsTheme.font.body * 2.4
            radius: SgsTheme.radius.pill
            color: SgsTheme.color.bgPanel
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldBright

            Text {
                id: identityLabel
                anchors.centerIn: parent
                text: "您当前的身份是" + SgsIcons.roleName(root.myRoleId)
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.body
                font.bold: true
            }

            SequentialAnimation {
                id: identityAnim
                NumberAnimation { target: identityHint; property: "opacity"; from: 0; to: 1; duration: 180 }
                PauseAnimation { duration: 3600 }
                NumberAnimation { target: identityHint; property: "opacity"; from: 1; to: 0; duration: 420 }
            }

            function show() { identityAnim.restart(); }
        }
        // ---- 六段阶段进度条（中央区底部）----
        PhaseIndicator {
            id: phaseStrip
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: Layout.phaseStripH(root.height)
            phaseId: gameClient.phaseId
        }

        // ---- 8.6.1 本人回合横幅 ----
        // ★第 10 章已移到表现层：`fx/TurnBannerFx.qml`（由 EventFxLayer 在
        //   EVT_TURN_CHANGE(1) 且 turnSeat == mySeat 时播放）。页面不再持有横幅实例，
        //   避免"同一件事两处实现"——横幅的入场/淡出与事件队列必须同源（10.3.2 第 4 条）。

        // ---- 座位环 + 中央表演区（第 8 章 8.1.2 / 8.1.3 / 8.1.5 / 10.3.5）----
        Item {
            id: ringArea
            // ★ringArea 与 centerArea **同一坐标系**：8.1.4 基准表「相对中央区
            //   1024×516」的座位矩形才能逐项对上（V8-23 ±1dp）。infoBar / phaseStrip
            //   是同区低 z 叠层：信息条 12–40 但**横向让位**到顶排最左座位之左
            //   （layout.js::infoBarW），与顶排 25–194 零交叠；阶段条在底部
            //   492..516dp，座位最低 455dp，互不重叠。
            anchors.fill: parent
            // ★8.1.3 求解输入 gap 固定 12dp（方案书 8.1.4 基准表口径，均乘 s）；
            //   不用 gapMd —— 那个令牌值随主题变化，会让 seatW 偏离基准表（实测 130≠127）。
            readonly property real seatGap: SgsTheme.dp(12)

            // 8.1.2 唯一座位环：几何由 solveSeatLayout() 逐 dp 运行时求解，
            // 组件只接展示层入参，不订阅信号、不调 Query（10.3.3 ⑤）。
            SeatRing {
                id: seatRing
                objectName: "sgs.seatRingLayer"
                anchors.fill: parent
                count: root.seatCount
                mySeat: gameClient.mySeat >= 0 ? gameClient.mySeat : 0
                padX: Layout.padX
                padY: Layout.padY
                gap: ringArea.seatGap
                seatPlayers: root.seatPlayers
                seatSkills: root.seatSkills
                seatUsedSkills: root.usedSkills
                seatDistances: root.seatDistances
                attackRange: root.myAttackRange
                legalTargets: root.legalTargets
                seatGuesses: AppUi.seatGuesses
                turnSeat: gameClient.turnSeat
                phaseId: gameClient.phaseId
                lordSeat: gameClient.lordSeat
                deciderSeat: root.pubDeciderSeat
                askType: root.pubAskType
                timerTotalMs: root.timerTotalMs
                timerRemainingMs: root.timerRemainingMs
                timerMode: root.timerMode
                reduceMotion: SgsTheme.reduceMotion
                replayMode: AppUi.replayMode
                firedSeat: root.firedSeat
                firedSkillId: root.firedSkillId
                firedSeq: root.firedSeq
                skillPulse: root.skillPulse
                onHoverHero: root.showHeroDetail(info)
                onHoverLeft: AppUi.closeHeroDetail()
                onGuessPicked: AppUi.setSeatGuess(seat, value)
                // ★9.2（type=2/3/12/13）：「在座位环点选目标」必须真的能选中。
                //   原实现恒 openSeatInfo(seat) —— 出牌阶段选了牌也永远选不上目标，
                //   MainPlayPanel 的第②步成了死指引。见 root.onSeatClicked()。
                onSeatClicked: root.onSeatClicked(seat)
            }

            // ---- 中央表演区 stage（8.1.1 常驻禁入矩形；坐标来自 8.1.3 求解结果）----
            Item {
                id: stage
                objectName: "sgs.stage"
                x: seatRing.stage.x
                y: seatRing.stage.y
                width: seatRing.stage.w
                height: seatRing.stage.h
                z: 2

                Rectangle {
                    anchors.fill: parent
                    radius: SgsTheme.radius.md
                    color: SgsTheme.color.bgPanel
                    opacity: 0.55
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: SgsTheme.color.goldDim
                }

                // 8.11.6 AOE 群体结算队列条：**不在 stage 内**（8 个目标位需 648dp，
                //   stage 只有 369dp，塞进去会横向溢出），改挂到 stage 与阶段进度条之间的
                //   中央空带（见下方 aoeStrip，全宽受左右侧列夹住）。
                // 10.3.5 三段处理区（ENTER / ACTIVE / RESPONSE / RESOLVED / DISCARD）
                StageScene {
                    id: stageScene
                    anchors.fill: parent
                    sourceSeat: root.stageSourceSeat
                    targetSeat: root.stageTargetSeat
                    cardName: root.stageCardName
                    sourcePoint: root.stageSourcePoint
                    reduceMotion: SgsTheme.reduceMotion
                }

                // 8.11.5 濒死提示「X 号位濒死，求桃」：压在 stage 上沿留白内（不遮牌面），
                // 只显当前濒死者，**不显示求桃顺序队列**（服务端不下发顺序表）。
                Text {
                    objectName: "sgs.dyingText"
                    visible: root.dyingSeat >= 0
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: SgsTheme.dp(1)
                    text: root.dyingSeat >= 0
                          ? (Fmt.cnSeat(root.dyingSeat + 1) + "濒死，求桃") : ""
                    color: SgsTheme.color.danger
                    font.pixelSize: SgsTheme.font.title
                    font.bold: true
                    style: Text.Outline
                    styleColor: SgsTheme.color.inkMain
                }
            }

            // ---- 8.11.6 AOE 群体结算队列条（临时层，只在群体牌结算期间出现）----
            // ★8.1.1 原定「信息条下方 32dp」：与 8.1.2 顶排座位起点（padY+0.025·centerH
            //   ≈ 25dp）重叠，会把顶排武将卡整条盖住；实测改挂中央空带后
            //   ① 8 个目标位全放得下（96+8×62+8×7=648dp）② 零遮挡座位与 stage。
            AoeFx {
                id: aoeFx
                objectName: "sgs.aoeStrip"
                readonly property real bandW: Math.max(
                    SgsTheme.dp(360),
                    ringArea.width - 2 * (seatRing.seatW + SgsTheme.dp(34)))
                visible: root.aoeActive
                x: Math.round((ringArea.width - width) / 2)
                y: seatRing.stage.y + seatRing.stage.h + SgsTheme.dp(8)
                width: Math.min(SgsTheme.dp(700), bandW)
                height: SgsTheme.dp(32)
                z: 3
                cardName: root.aoeCardName
                targets: root.aoeTargets
                responded: root.aoeResponded
                hurt: root.aoeHurt
                currentSeat: root.aoeCurrentSeat
                reduceMotion: SgsTheme.reduceMotion
            }

            // ---- 20 层：官方出牌指示线（草稿虚线 / 确认实线，enabled:false 不吃鼠标）----
            TargetLineLayer {
                id: targetLines
                objectName: "sgs.targetLineLayer"
                anchors.fill: parent
                // ★8.1.1：与 EventFxLayer 同层 z=20。原实现未设 z（默认 0），
                //   被 stage(z=2) 与 AOE 条(z=3) 压住 —— 指示线跨越中央表演区
                //   的那一段几乎不可见，属功能级失效。
                z: 20
                bendAt: Qt.point(seatRing.stage.x + seatRing.stage.w / 2,
                                 seatRing.stage.y + seatRing.stage.h / 2)
                bendOffset: root.centerW * 0.12
                reduceMotion: SgsTheme.reduceMotion
            }

            // ---- 20 层 EventFxLayer：事件表现层（10.1–10.5），不吃鼠标（3.8.3）----
            // ★页面**不再写事件分支**：onGameEvent 只把 em 交给本层，一切"表现"由
            //   fx/EventFxLayer.qml 的映射表（FxRegistry）驱动；页面只接表现态信号。
            EventFxLayer {
                id: fxLayer
                objectName: "sgs.eventFxLayerHost"
                anchors.fill: parent
                host: fxHost
                reduceMotion: SgsTheme.reduceMotion
                // ★12 章 3.8.6：回放默认静音 —— 事件音效与台词一律不播（BGM 由路由停播）
                audioEnabled: !AppUi.replayMode
            }

            // 8.10.2 技能全文浮层：全页唯一一枚，挂在本层避免被 PlayStrip / 座位卡裁切。
            // 只读展示 heroSkills() 的中文 desc，不判断能否发动（8.10 红线）。
            SgsTooltip {
                objectName: "sgs.skillTip"
                shown: root.skillTipAnchor !== null
                title: root.skillTipTitle
                body: root.skillTipBody
                anchorItem: root.skillTipAnchor
            }
        }

        // ---- 30 层 Ask 浮层：只覆盖中央区（临时层，4.5.5 层级表）----
        AskOverlay {
            id: askOverlay
            anchors.fill: parent
            z: 30
            // 选将 Ask(type=17) 由本页 heroPickLayer 的选将对话框承载（2026-11-24 官方流程）
            // ★8.7 / 9.4：超时后**面板仍要显示**，由 timedOut 入参把它整体置灰并写
            //   「已超时，系统代答」。原实现超时时把 ask 置空 → 面板直接消失，
            //   AskPanelBase 里那句文案永远执行不到（判据 V9-7b 是子串假绿）。
            //   ★交互安全：所有面板的 MouseArea / 按钮都 `enabled: !timedOut`，
            //   submitNow() 也再守一道，故"看得见但点不动"。
            ask: (root.hasAsk && !root.skillAskDeferred
                  && !AskAnswer.pageHosted(Number(root.ask.type)))
                 ? root.ask : ({})
            // ★9.3：选牌一律走 chosen_cards —— 牌源就是手牌模型，选中下标由 HandArea 维护
            handModel: gameClient.handCards
            handSel: root.selCards
            timedOut: root.askTimedOut
            answered: root.askAnswered
        }

        // ---- 主动技「是否发动」提示条（2026-11-22）----
        // 官方交互：出牌阶段的主动技不是一个自动弹出的模态框，而是技能按钮高亮，
        // 玩家点技能按钮才进入选牌/选目标。这里用一个**非模态**浮条承载同一次 YES_NO，
        // 提供「发动 / 跳过」与倒计时；不遮挡手牌，不中断玩家思考。
        Rectangle {
            id: skillAskBar
            objectName: "sgs.skillAskBar"
            visible: root.skillAskDeferred
            z: 29
            // ★本浮条挂在 ringArea（中央区）内，坐标必须用**父项**坐标；
            //   旧写法混用 root.row2Y（根坐标）导致浮条跑到顶部压住座位卡。
            //   贴中央区底边 = 手牌区正上方，不遮挡座位与手牌。
            x: (parent.width - width) / 2
            y: parent.height - height - SgsTheme.dp(10)
            width: skillAskRow.width + SgsTheme.size("gapLg") * 2
            height: SgsTheme.dp(46)
            radius: SgsTheme.radius.pill
            color: SgsTheme.color.bgPanel
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
            border.color: SgsTheme.color.goldBright

            Row {
                id: skillAskRow
                anchors.centerIn: parent
                spacing: SgsTheme.size("gapMd")

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.askTimedOut
                          ? ("技能【" + root.skillNameOf(root.activeSkillAskId) + "】已超时，系统代答")
                          : ("可发动技能【" + root.skillNameOf(root.activeSkillAskId) + "】"
                             + (root.askRemaining > 0
                                ? "（" + Math.ceil(root.askRemaining / 1000) + " 秒）" : ""))
                    color: root.askTimedOut ? SgsTheme.color.textDanger : SgsTheme.color.textGold
                    font.pixelSize: SgsTheme.font.caption
                }
                GiltButton {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "发动"
                    pixelSize: SgsTheme.font.caption
                    horizontalPadding: SgsTheme.size("gapMd")
                    enabled: root.skillAskAnswerable
                    onClicked: root.answerActiveSkill(true)
                }
                GiltButton {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "跳过"
                    primary: false
                    pixelSize: SgsTheme.font.caption
                    horizontalPadding: SgsTheme.size("gapMd")
                    enabled: root.skillAskAnswerable
                    onClicked: root.answerActiveSkill(false)
                }
            }
        }
    }

    // ======================= 聊天区域 ChatArea =======================
    Item {
        id: chatArea
        objectName: "sgs.chatArea"
        z: 10
        x: root.centerW
        y: root.menuH
        width: root.chatW
        height: root.centerH

        // ---- 身份构成条（5.5.1）----
        // ★展示本局**身份配比**（公开信息，identity_table.js 按 7.5 表展开），
        //   不是逐座位身份（隐藏信息）；顺序固定 主→忠→内→反，不对应座位号、不泄露 role。
        Rectangle {
            id: roleBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Layout.roleBarH(root.height)
            color: SgsTheme.color.bgPanel
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim

            // 标签边长 clamp((chatW-16-(N-1)·gap)/N, 20, 26)dp（5.5.1 基准 26×26 / 间距 4dp；
            // ★窄屏 4.5.5 断点降到 20×20 / 间距 3dp）
            readonly property int badgeN: Math.max(1, root.seatCount)
            readonly property int badgeGap: Layout.isNarrow(root.width) ? 3 : 4
            readonly property real badgeSide: {
                var side = (root.chatW - 16 - (badgeN - 1) * badgeGap) / badgeN;
                return Math.max(20, Math.min(26, side));
            }
            readonly property var roleList: IdTable.composition(root.seatCount)

            Row {
                anchors.centerIn: parent
                spacing: roleBar.badgeGap

                Repeater {
                    model: roleBar.roleList

                    RoleBadge {
                        role: Number(modelData)
                        badgeSize: roleBar.badgeSide
                    }
                }
            }

            // hover 显示配比摘要（5.5.1「本局共 N 人：主公 1、忠臣 2、内奸 1、反贼 4」）
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onEntered: AppUi.toast(IdTable.summary(root.seatCount))
            }

            Text {
                anchors.fill: parent
                anchors.leftMargin: SgsTheme.size("gapSm")
                anchors.rightMargin: SgsTheme.size("gapSm")
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                text: IdTable.summary(root.seatCount)
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                opacity: 0    // 仅作无障碍兜底（hover 走 toast），不占视觉
            }
        }

        // ---- 出牌记录框（5.5.2）----
        // ★数据源 = ChatListModel(kind=BattleLog)（appendBattleLog ← 0x1112 GameLogPush /
        //   EventFxLayer 战报），与聊天框共用同一 model、按 kind 分流显示；
        //   最多 500 行（ChatListModel::kMaxRows）、按 seq 顺序、滚动到底。
        GiltFrame {
            id: battleBox
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: roleBar.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            height: Layout.battleLogH(root.height)
            clipContent: true

            Text {
                id: battleTitle
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.margins: SgsTheme.size("gapSm")
                text: "出牌记录"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.body
            }

            ListView {
                id: battleList
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: battleTitle.bottom
                anchors.bottom: parent.bottom
                anchors.margins: SgsTheme.size("gapSm")
                clip: true
                spacing: 0
                model: gameClient.chatMessages

                // ★与聊天消息不同底色区分（5.5.2）：kind=BattleLog 行独立底色 + 左侧 3dp 类型色条
                // ★2026-11-17（V10-3 取证）：原实现「Row.implicitHeight = 子项 height，
                //   子项 height 又绑 Row.implicitHeight」→ 隐式高度恒 0，每行只有 2dp，
                //   **多条战报全部叠在同一 y 上**（单条时看不出来，一局打出十几条就是一团墨）。
                //   改为由文本的 implicitHeight 反推行高，行高与内容严格同源。
                delegate: Item {
                    width: battleList.width
                    readonly property bool isBattle: Number(kind) === 2
                    height: isBattle ? (battleMsg.implicitHeight + 2) : 0
                    visible: isBattle

                    Row {
                        id: battleRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        spacing: SgsTheme.size("gapXs")

                        // 左侧 3dp 类型色条（战报恒为 gold 类型色）
                        Rectangle {
                            width: 3
                            height: battleMsg.implicitHeight
                            color: SgsTheme.color.gold
                        }
                        // 无昵称前缀（5.5.2），与聊天消息不同底色
                        Rectangle {
                            width: battleList.width - 3 - SgsTheme.size("gapXs")
                            height: battleMsg.implicitHeight
                            color: SgsTheme.color.bgControl

                            Text {
                                id: battleMsg
                                x: SgsTheme.size("gapXs")
                                y: 0
                                width: parent.width - SgsTheme.size("gapXs") * 2
                                text: String(message)
                                color: SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }

                // 按 seq 顺序滚动到底（5.5.2）
                onCountChanged: positionViewAtEnd()
                Component.onCompleted: positionViewAtEnd()
            }

            Text {
                anchors.centerIn: parent
                visible: root.battleCount === 0
                text: "暂无战报"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // ---- 聊天框（5.5.3：tab 房间 / 世界；私聊只留分流能力不设 tab）----
        GiltFrame {
            id: chatBox
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: battleBox.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.bottom: parent.bottom
            clipContent: true

            property int chanIndex: 0
            // 频道串必须显式传权威值（5.5.3 ★C-01 口径）：room:<roomId> / __world__
            readonly property string roomChannel: "room:" + String(gameClient.roomId)
            readonly property string worldChannel: "__world__"
            // PVE 无框架房间时禁用房间 tab（5.5.3）
            readonly property bool hasRoomChannel: Number(gameClient.roomId) > 0
            // ★5.5.3「PVE 无框架房间时禁用该 tab」：旧实现只在**点击**房间 tab 时
            //   拦截，首帧 chanIndex 仍是 0（空房间 tab），而 channelNow() 已回落到
            //   __world__ —— 发出的世界消息被房间 tab 过滤掉，自己看不见自己的消息。
            //   故无房间频道时初始化即落世界 tab，roomId 后置清零时也自动回落。
            onHasRoomChannelChanged: if (!hasRoomChannel) chanIndex = 1
            Component.onCompleted: if (!hasRoomChannel) chanIndex = 1
            // allow_chat=false → 房间 tab 隐藏输入行（消息列表只读可见）；世界 tab 不受影响（F-16）
            readonly property bool chatLocked: gameClient.roomInfo.allow_chat === false
            readonly property bool inputVisible: !(chatLocked && chanIndex === 0)
            // Tab 未读红点（5.5.3）：非当前 tab 来消息置位，切到该 tab 清位
            property var unread: [false, false]
            function markUnread(idx) {
                if (idx === chanIndex) return;
                var u = unread.slice(0);
                u[idx] = true;
                unread = u;
            }

            // 新消息未读红点（5.5.3）：非当前 tab 来消息置位
            Connections {
                target: gameClient
                function onChatReceived(m) {
                    if (!m || m.kind === undefined) return;
                    if (Number(m.kind) === 2) return;          // BattleLog 不占未读
                    var ch = String(m.channel);
                    var idx;
                    if (ch.indexOf("room:") === 0) idx = 0;
                    else if (ch === "__world__") idx = 1;
                    else idx = 1 - chatBox.chanIndex;          // dm 占位随另一 tab
                    chatBox.markUnread(idx);
                }
            }

            SgsTabBar {
                id: chanTabs
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                tabs: ["房间", "世界"]
                unread: chatBox.unread
                currentIndex: chatBox.chanIndex
                onActivated: {
                    // PVE 无框架房间时禁用房间 tab（5.5.3）
                    if (index === 0 && !chatBox.hasRoomChannel) {
                        AppUi.toast("PVE 无房间频道，请用世界聊天");
                        chatBox.chanIndex = 1;
                        chanTabs.currentIndex = 1;
                        return;
                    }
                    chatBox.chanIndex = index;
                    var u = chatBox.unread.slice(0);
                    u[index] = false;
                    chatBox.unread = u;
                    chatList.positionViewAtEnd();
                }
            }

            Text {
                id: chatClosedHint
                anchors.top: chanTabs.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: SgsTheme.size("gapXs")
                anchors.rightMargin: SgsTheme.size("gapXs")
                anchors.topMargin: SgsTheme.size("gapXs")
                // ★5.5.3 只读提示必须**独占一行**：旧实现与下方 ListView 同锚
                //   `chanTabs.bottom`，只读态下「本房已关闭聊天」压在消息列表第一行上
                //   （M-6 手动项场景，静态「字样存在」判据查不出叠层）。
                height: visible ? implicitHeight + SgsTheme.size("gapXs") : 0
                verticalAlignment: Text.AlignVCenter
                visible: chatBox.chatLocked && chatBox.chanIndex === 0
                text: "本房已关闭聊天"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
            }

            ListView {
                id: chatList
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: chatClosedHint.bottom
                anchors.bottom: chatBox.inputVisible ? chatInput.top : parent.bottom
                anchors.margins: SgsTheme.size("gapSm")
                clip: true
                spacing: 0
                // ★5.5.3 数据模型：ChatListModel 按 kind 分流——
                //   BattleLog(2) → 出牌记录框（上方，已分流）；Chat(0)/System(1) → 本列表；
                //   私聊 dm:<lo>:<hi>（5.5 占位）：分流能力保留，本期不设 tab、随列表展示。
                model: gameClient.chatMessages

                delegate: Item {
                    width: chatList.width
                    readonly property bool isBattle: Number(kind) === 2
                    readonly property bool isRoom: String(channel).indexOf("room:") === 0
                    readonly property bool isWorld: String(channel) === "__world__"
                    // 当前 tab 过滤：房间 tab 只看 room: 频道；世界 tab 看 __world__ 与 dm 占位
                    readonly property bool passFilter: chatBox.chanIndex === 0
                                                       ? (isRoom || (!isRoom && !isWorld && !isBattle))
                                                       : (isWorld || (!isRoom && !isWorld && !isBattle))
                    height: (!isBattle && passFilter) ? (chatRow.implicitHeight + 2) : 0
                    visible: height > 0

                    Row {
                        id: chatRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: SgsTheme.size("gapXs")

                        // 时间（2.5 第 6 条：对内 epoch、对外本地时间；timeText 由 ChatListModel 格式化）
                        Text {
                            id: chatTime
                            text: String(timeText)
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: chatRow.width - chatTime.width - SgsTheme.size("gapXs")
                            text: system === true
                                  ? String(message)
                                  : ("[" + String(senderName) + "] " + String(message))
                            color: system === true ? SgsTheme.color.textGold : SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.caption
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                // 消息自动滚到底（5.5.3）
                onCountChanged: positionViewAtEnd()
                Component.onCompleted: positionViewAtEnd()
            }

            Row {
                id: chatInput
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: SgsTheme.size("gapSm")
                spacing: SgsTheme.size("gapXs")
                visible: chatBox.inputVisible

                SgsTextField {
                    id: chatField
                    width: parent.width - sendBtn.width - SgsTheme.size("gapXs")
                    placeholder: "说点什么…"
                    onAccepted: root.sendChat(chatField.text, root.chatChannel())
                }
                GiltButton {
                    id: sendBtn
                    text: "发送"
                    pixelSize: SgsTheme.font.caption
                    // 发送按钮禁用态（5.5.3）：空串禁用；world 冷却由服务端拒收 + 错误提示兜底
                    enabled: chatField.text.replace(/^\s+|\s+$/g, "").length > 0
                    onClicked: root.sendChat(chatField.text, root.chatChannel())
                }
            }
        }
    }

    // ======================= 用户区域 UserArea =======================
    Item {
        id: userArea
        objectName: "sgs.userArea"
        z: 10
        x: 0
        y: root.height - root.userH
        width: root.width
        height: root.userH

        Rectangle {
            anchors.fill: parent
            color: SgsTheme.color.bgUser
            opacity: 0.96
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            color: SgsTheme.color.goldDim
        }

        // ---- 行2 第 1 列：装备栏（5 行，占满整列）----
        // ★8.4.1：判定图标已按十周年官方最新方式移到 PromptStrip 的 PhaseTag 右侧
        //   （JudgeChips），**本栏不再放判定区** —— 首版在列底又放了一套 JudgeMark，
        //   与 PromptStrip 的 JudgeChips 重复，已删除。
        GiltFrame {
            id: equipCol
            objectName: "sgs.equipCol"
            x: root.col1X
            y: root.row2Y
            width: root.equipW
            height: root.row2H
            clipContent: true

            EquipSlotView {
                id: equipSlots
                // ★8.4.1：行数由后端 equipSlots 数组长度决定（不写死 5），N 行占满整列
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.margins: SgsTheme.size("gapXs")
                rowGap: SgsTheme.size("gapXs")
                slots: root.self && root.self.equipSlots ? root.self.equipSlots : []
                rowH: {
                    var n = Math.max(1, slots.length);
                    return Math.max(SgsTheme.size("equipSlotH") - 2,
                                    Math.min(SgsTheme.size("equipSlotH") + SgsTheme.size("gapMd"),
                                             (height - rowGap * (n - 1)) / n));
                }
            }
        }

        // ---- 行2 第 2 列：PromptStrip（按需创建）+ PlayStrip 手牌 ----
        Item {
            id: handCol
            objectName: "sgs.handCol"
            x: root.col2X
            y: root.row2Y
            width: root.handW
            height: root.row2H

            Loader {
                id: promptStrip
                // ★4.5.5：非本人回合/无 Ask 时 PromptStrip **不创建任何控件**，
                //   PlayStrip 用满 H_in（不是"隐藏"、不是"禁用"）。
                // ★2026-11-22：主动技的 YES_NO 由非模态浮条承载，此时也不再创建
                //   PromptStrip（否则底部同时出现「确定/取消」，仍是自动弹框观感）。
                active: root.showPrompt && !root.skillAskDeferred
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: active ? Layout.promptH(root.height) : 0
                sourceComponent: promptComponent
            }

            // ---- PlayStrip：手牌区（高度恒定，先重叠压缩后横向滚动 + 两端渐隐）----
            Item {
                id: playStrip
                objectName: "sgs.playStrip"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: promptStrip.bottom
                anchors.topMargin: promptStrip.active ? root.userGap : 0
                anchors.bottom: parent.bottom

                readonly property real cardH: Math.max(SgsTheme.size("cardH") * 0.8,
                                                       Math.min(height, Layout.handCardH(height, root.height)))

                // ★8.5 / 8.5.1 唯一手牌区实现（HandArea.qml）：
                //   step = clamp((avail-cardW)/(N-1), 0.28·cardW, cardW+8)，
                //   只有 N > N_max 才 Flickable 横向滚动 + 两端渐隐；选中牌上浮 12dp
                //   且父层 clip:false 不裁切；groupId>0 的转化组合整组选中（V8-7）；
                //   卡牌 hover 描述只认 C++ gameClient.cardDesc(code)（G-13）。
                HandArea {
                    id: handArea
                    objectName: "sgs.handCards"
                    anchors.fill: parent
                    anchors.rightMargin: SgsTheme.dp(56)   // 让出右缘 SkillRail 列宽
                    cardModel: gameClient.handCards
                    cardH: playStrip.cardH
                    selected: root.selCards
                    discardMode: root.hasAsk
                                 && (String(root.ask.prompt) === "discard"
                                     || Number(gameClient.phaseId) === 4)
                    onCardClicked: root.onHandCardClicked(index, cardId, groupId)
                }

                // ★#193：手牌计数在**手牌区右侧**（原 MyHeroFrame 行2 / actionCol 提示行迁来）：
                //   手牌 当前/上限（超限 danger）· 范围 N · 需弃 M 张（条件）。
                Column {
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.dp(2)
                    anchors.top: parent.top
                    spacing: 0
                    Text {
                        anchors.right: parent.right
                        text: "手牌 " + root.myHandCount
                              + (root.myHandLimit >= 0 ? "/" + root.myHandLimit : "/—")
                        color: (root.myHandLimit >= 0 && root.myHandCount > root.myHandLimit)
                               ? SgsTheme.color.textDanger : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.micro
                    }
                    Text {
                        anchors.right: parent.right
                        visible: root.myAttackRange >= 0
                        text: "范围 " + root.myAttackRange
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.micro
                    }
                    Text {
                        anchors.right: parent.right
                        // ★#193 修：text 绑定无条件求值，ask 为 undefined 时
                        //   `root.ask.min_choose` 抛 TypeError —— 必须先守卫再取值。
                        visible: root.hasAsk && root.ask && root.ask.min_choose !== undefined
                                 && Number(root.ask.min_choose) > 0
                        text: (root.hasAsk && root.ask && root.ask.min_choose !== undefined)
                              ? ("需弃 " + Number(root.ask.min_choose) + " 张") : ""
                        color: SgsTheme.color.textDanger
                        font.pixelSize: SgsTheme.font.micro
                    }
                }

                // ★4.5.5 SkillRail：本人技能按钮竖列，内嵌在 PlayStrip **右缘**，
                //   从右下角起往上逐枚堆叠（skill_i 的 y = playH − (i+1)·(chipH+4)，
                //   x = handW − chipW − 4）。每枚金框暗棕胶囊 + 技能中文名 + 类型角标，
                //   最多 5 枚 +「⋯」展开。数据 heroSkills(heroId) / grantedSkills（8.10）。
                //   尺寸 56×22 走 SgsTheme.dp（4.5.5 红线 1：不写裸 px）。
                Item {
                    id: skillRail
                    objectName: "sgs.skillRail"
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    width: SgsTheme.dp(56)
                    height: Math.min(skillRail.skillModel.length, skillRail.maxChips)
                            * (SgsTheme.dp(22) + 4)

                    // ★#193：顶部让出手牌计数行（约 26dp），技能胶囊按可用高度自适应
                    readonly property int maxChips: Math.max(
                        0, Math.min(5, Math.floor(Math.max(0, parent.height - SgsTheme.dp(26))
                                                  / (SgsTheme.dp(22) + 4))))
                    readonly property var skillModel: {
                        // ★数据唯一来源 normalizeSkills()（heroSkills + grantedSkills），
                        //   带 id / desc：id 用于发动脉冲命中，desc 供 hover 全文（8.10.2）。
                        var out = [];
                        var ms = root.mySkills || [];
                        for (var i = 0; i < ms.length && out.length < 5; ++i) out.push(ms[i]);
                        return out;
                    }

                    Column {
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        spacing: 4

                        Repeater {
                            model: Math.min(skillRail.skillModel.length, skillRail.maxChips)
                            delegate: Rectangle {
                                id: skillChip
                                width: SgsTheme.dp(56)
                                height: SgsTheme.dp(22)
                                radius: SgsTheme.radius.pill
                                // 8.10.3 锁定技底色加深；8.10.2 已用限定/觉醒技整体置灰
                                color: skillChip.usedOnce ? SgsTheme.color.bgBase2
                                      : (skillChip.skind === "locked" ? SgsTheme.color.bgControl
                                                                      : SgsTheme.color.bgPanel)
                                opacity: skillChip.usedOnce ? 0.55 : 1.0
                                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                                // ★2026-11-22：主动技待发动时，对应技能胶囊高亮金框（由玩家点击才执行）
                                border.color: root.activeSkillAskId === skillChip.sid
                                              ? SgsTheme.color.goldBright
                                              : (skillChip.usedOnce ? SgsTheme.color.disabled
                                                 : (skillChip.skind === "locked" ? SgsTheme.color.goldBright
                                                    : (skillChip.isLordSkill ? SgsTheme.color.gold
                                                                             : SgsTheme.color.goldDim)))

                                readonly property string sid: String(skillRail.skillModel[index].id)
                                readonly property string skind: String(skillRail.skillModel[index].kind
                                                                       ? skillRail.skillModel[index].kind
                                                                       : "active")
                                readonly property bool isLordSkill: skillChip.skind === "lord"
                                                                    || skillChip.skind === "zhugong"
                                readonly property bool granted: skillRail.skillModel[index].granted === true
                                // 8.10.2：限定 / 觉醒技已发动 → 纯本地态（root.usedSkills[本人座位]）
                                readonly property bool mineUsed: {
                                    var m = root.usedSkills[String(gameClient.mySeat)];
                                    return !!(m && m[skillChip.sid] === true);
                                }
                                readonly property bool usedOnce: (skillChip.skind === "limited"
                                                                  || skillChip.skind === "awaken")
                                                                 && skillChip.mineUsed

                                // 8.10.2 发动金光脉冲（240ms，纯 opacity，零 Glow）
                                Rectangle {
                                    anchors.fill: parent
                                    radius: parent.radius
                                    color: SgsTheme.color.goldBright
                                    opacity: (root.firedSkillId.length > 0
                                              && root.firedSeat === gameClient.mySeat
                                              && root.firedSkillId === skillChip.sid)
                                             ? 0.35 * root.skillPulse : 0
                                }

                                // 8.10.4 获得的技能：虚线描边区分（纯 Shape，零位图）
                                Shape {
                                    anchors.fill: parent
                                    visible: skillChip.granted
                                    ShapePath {
                                        strokeWidth: 1
                                        strokeColor: SgsTheme.color.gold
                                        strokeStyle: ShapePath.DashLine
                                        dashPattern: [2, 2]
                                        fillColor: "transparent"
                                        startX: 1; startY: 1
                                        PathLine { x: skillChip.width - 1; y: 1 }
                                        PathLine { x: skillChip.width - 1; y: skillChip.height - 1 }
                                        PathLine { x: 1; y: skillChip.height - 1 }
                                        PathLine { x: 1; y: 1 }
                                    }
                                }
                                // 8.10.3 类型视觉区分：左侧字形（锁定=实心方块 / 主公=金菱形 /
                                //   触发=空心圆 / 主动=实心三角），一律自绘、零图片
                                Item {
                                    x: SgsTheme.dp(3)
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: SgsTheme.dp(5)
                                    height: width
                                    Rectangle {
                                        anchors.fill: parent
                                        visible: skillChip.skind === "locked" || skillChip.isLordSkill
                                        rotation: skillChip.isLordSkill ? 45 : 0
                                        radius: skillChip.isLordSkill ? 1 : 0
                                        color: SgsTheme.color.goldBright
                                    }
                                    Rectangle {
                                        anchors.fill: parent
                                        visible: skillChip.skind === "triggered"
                                        radius: width / 2
                                        color: "transparent"
                                        border.width: 1
                                        border.color: SgsTheme.color.goldDim
                                    }
                                    Shape {
                                        id: myActiveGlyph
                                        anchors.fill: parent
                                        visible: skillChip.skind !== "locked" && !skillChip.isLordSkill
                                                 && skillChip.skind !== "triggered"
                                        ShapePath {
                                            strokeWidth: 0
                                            fillColor: SgsTheme.color.gold
                                            startX: 0; startY: 0
                                            PathLine { x: myActiveGlyph.width; y: myActiveGlyph.height / 2 }
                                            PathLine { x: 0; y: myActiveGlyph.height }
                                            PathLine { x: 0; y: 0 }
                                        }
                                    }
                                }
                                Text {
                                    anchors.centerIn: parent
                                    width: parent.width - SgsTheme.dp(14)
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignHCenter
                                    text: (skillChip.granted ? "获·" : "")
                                          + String(skillRail.skillModel[index].name)
                                    color: skillChip.usedOnce ? SgsTheme.color.textDim
                                                              : SgsTheme.color.gold
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                // 8.10.2 已用限定 / 觉醒技「已」角标
                                Text {
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 1
                                    visible: skillChip.usedOnce
                                    text: "已"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.micro
                                }
                                // 8.10.2：悬停/点击 → 技能名 + 类型 + 中文 desc 全文（只读）
                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.onSkillChipClicked(skillChip.sid)
                                    onEntered: {
                                        root.skillTipAnchor = skillChip;
                                        root.skillTipTitle =
                                            String(skillRail.skillModel[index].name);
                                        root.skillTipBody =
                                            String(skillRail.skillModel[index].desc);
                                    }
                                    onExited: if (root.skillTipAnchor === skillChip) {
                                        root.skillTipAnchor = null;
                                        root.skillTipTitle = "";
                                        root.skillTipBody = "";
                                    }
                                }
                            }
                        }

                        // 最多 5 枚 +「⋯」展开（展开入口 8.10 收口，本章只给占位）
                        Rectangle {
                            visible: skillRail.skillModel.length > 5
                            width: SgsTheme.dp(56)
                            height: SgsTheme.dp(22)
                            radius: SgsTheme.radius.pill
                            color: SgsTheme.color.bgPanel
                            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            border.color: SgsTheme.color.goldDim
                            Text {
                                anchors.centerIn: parent
                                text: "⋯"
                                color: SgsTheme.color.gold
                                font.pixelSize: SgsTheme.font.caption
                            }
                        }
                    }
                }
            }
        }

        // ---- 行2 第 3 列（★#193 最右）：本人武将框（8.2.2 / 8.2.3 / 8.11.4 锚定叠层）----
        GiltFrame {
            id: heroCol
            objectName: "sgs.heroCol"
            x: root.col3X
            y: root.row2Y
            width: root.heroW
            height: root.row2H
            // ★HeroNameTag 按官方形态要漏出武将图外，本框不裁切（8.2.2）
            clipContent: false

            MyHeroFrame {
                id: myHeroFrame
                anchors.fill: parent
                self: root.self
                mySeat: gameClient.mySeat
                lordSeat: gameClient.lordSeat
                handCount: root.myHandCount
                handLimit: root.myHandLimit
                attackRange: root.myAttackRange
                needDiscard: (root.hasAsk && root.ask.min_choose !== undefined)
                             ? Number(root.ask.min_choose) : 0
                skills: root.mySkills
                reduceMotion: SgsTheme.reduceMotion
                onHoverHero: root.showHeroDetail(info)
                onHoverLeft: AppUi.closeHeroDetail()
            }
        }

        // ---- 行1 toolRow（objectName 沿用 sgs.actionCol）：托管 + 阶段提示 + 状态 ----
        // ★#193（2026-11-16 用户定稿，对标三国杀官方布局）：
        //   ① 托管按钮**做小**放在**装备栏上方靠左**（本行左端）；
        //   ② 「出牌阶段」提示**仅本人回合 / 本人有 Ask 时显示**（showPrompt），
        //      放手牌区上方靠左、托管按钮右侧（装备栏与手牌区交界处）；
        //   ③ 原「设置」快捷按钮删除（与 MenuBar 设置图标重复入口，红线③）；
        //   ④ 手牌计数移手牌区右侧（playStrip 右上，见下），本行只留状态小字。
        // ★整段出牌引导主展示在 PromptStrip（4.5.5 / 8.6.1），本行不重复。
        Row {
            id: actionCol
            objectName: "sgs.actionCol"
            x: root.col1X
            y: root.userPad
            width: root.equipW + root.userGap + root.handW
            height: root.toolH
            spacing: SgsTheme.size("gapSm")

            // 8.8.1 托管（小）：requestToggleTrustee(0x1204)，与本地 AutoPlay 两条路径
            GiltButton {
                width: SgsTheme.dp(64)
                height: parent.height
                text: (root.self && root.self.trustee === true) ? "取消托管" : "托管"
                primary: false
                pixelSize: SgsTheme.font.caption
                horizontalPadding: SgsTheme.size("gapXs")
                // ★10.5 B8 / C26：托管开关音（走 GiltButton 的统一音效点，不另调 SgsAudio）
                sfxKind: "trustee"
                onClicked: gameClient.requestToggleTrustee(!(root.self && root.self.trustee === true))
            }

            // 阶段提示（条件显示：本人回合 / 本人有 Ask）
            Rectangle {
                id: phaseBox
                visible: root.showPrompt
                width: phaseText.implicitWidth + SgsTheme.size("gapSm")
                height: parent.height
                radius: SgsTheme.radius.sm
                color: root.phaseColor()
                Text {
                    id: phaseText
                    anchors.centerIn: parent
                    text: (SgsIcons.phaseName(Number(gameClient.phaseId)) || "—") + "阶段"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            // 状态小字（等待 X 号位操作 / 等待开局 / 房号）
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(0, parent.width - SgsTheme.dp(64) - phaseBox.width
                                   - SgsTheme.size("gapSm") * 3)
                elide: Text.ElideRight
                text: (gameClient.turnSeat >= 0 && !root.isMyTurn
                       ? ("等待 " + String(gameClient.turnSeat + 1) + " 号位操作")
                       : (root.isMyTurn ? "" : "等待开局"))
                      + (gameClient.sessionId > 0 ? "　人机对战" : "　房号 " + String(gameClient.roomId))
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }
    }

    // ======================= PromptStrip 内容（Load 按需） =======================
    Component {
        id: promptComponent

        Item {
            id: promptRoot

            // ① 文字行：PhaseTag + JudgeChips + PromptText
            Item {
                id: promptTextRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: parent.height * 0.38

                Rectangle {
                    id: phaseTag
                    anchors.left: parent.left
                    anchors.leftMargin: Math.max(4, Math.round(parent.width * 0.02))
                    anchors.verticalCenter: parent.verticalCenter
                    width: phaseTagText.implicitWidth + SgsTheme.size("gapSm") * 2
                    height: phaseTagText.implicitHeight + SgsTheme.size("gapXs")
                    radius: SgsTheme.radius.sm
                    color: root.phaseColor()

                    Text {
                        id: phaseTagText
                        anchors.centerIn: parent
                        // ★标签只放六段短名（准备/判定/摸牌/出牌/弃牌/结束）；
                        //   i18n 的 play_phase 等是**整句提示**，放进标签会被撑成一句话。
                        text: SgsIcons.phaseName(Number(gameClient.phaseId)) || "—"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                }

                Row {
                    id: judgeChips
                    anchors.left: phaseTag.right
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: SgsTheme.size("gapXs")

                    Repeater {
                        model: {
                            var ja = root.self && root.self.judgeArea ? root.self.judgeArea : [];
                            return ja.length > 3 ? ja.slice(0, 3) : ja;
                        }
                        delegate: Text {
                            text: String(modelData && modelData.nameCn
                                         ? String(modelData.nameCn).charAt(0) : "判")
                            color: SgsTheme.color.cinnabarLight
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }
                }

                Text {
                    anchors.left: judgeChips.right
                    anchors.leftMargin: SgsTheme.size("gapSm")
                    anchors.right: discardStat.visible ? discardStat.left : parent.right
                    anchors.rightMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                    text: root.promptLine()
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.title
                }

                // 8.11.4 弃牌面板顶部常驻一行：「手牌上限 N · 需弃 M 张（已选 k/M）」
                // ★N 只认 handLimitOf(mySeat)（G-17 权威值），M 只认 currentAsk.min_choose，
                //   k 是本地选中数（纯数量校验，不做规则判断）；与本人框「当前/上限」同源。
                Text {
                    id: discardStat
                    visible: root.showDiscardStat()
                    anchors.right: parent.right
                    anchors.rightMargin: Math.max(4, Math.round(parent.width * 0.02))
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                    text: "手牌上限 " + String(root.myHandLimit)
                          + " · 需弃 " + String(root.discardNeed()) + " 张"
                          + "（已选 " + String(root.selCards.length) + "/"
                          + String(root.discardNeed()) + "）"
                    color: root.selCards.length >= root.discardNeed()
                           ? SgsTheme.color.textGold : SgsTheme.color.textDanger
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            // ② 倒计时条：紧贴文字行下方
            //   ★8.7：超时（G-03）后**清条**并禁用面板 —— 原实现只在超时后禁用按钮，
            //   条还留着空槽，看上去像「还能操作」；且未判 `currentAsk.seat`。
            CountdownBar {
                id: promptCountdown
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: promptTextRow.bottom
                visible: root.hasAsk && !root.askTimedOut
                         && root.ask.timeout_ms !== undefined
                totalMs: (root.hasAsk && root.ask.timeout_ms) ? Number(root.ask.timeout_ms) : 0
                remainingMs: root.askTimedOut ? 0 : root.askRemaining
            }

            // ③ 按钮行：按需出现子集（★非常住，不用的按钮**不创建**）
            //   ★用 Loader.active 而不是 visible：visible 只是不画，控件照样实例化；
            //   4.5.5 明写「不用的按钮不创建」，故一律按需构造。
            //   显隐规则：确定/取消随 Ask 出现；「结束出牌」只在出牌阶段的 Ask 上出现
            //   （prompt 键驱动，不硬编码协议号）；细粒度矩阵由第 8 章 8.8.2 收口。
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: promptCountdown.bottom
                anchors.topMargin: SgsTheme.size("gapXs")
                spacing: SgsTheme.size("gapSm")

                Loader {
                    active: root.hasAsk
                    sourceComponent: GiltButton {
                        text: "确定"
                        // 8.8.1 / V8-16：弃牌阶段 min_choose 未选满时禁用
                        enabled: root.confirmEnabled()
                        pixelSize: SgsTheme.font.button
                        onClicked: root.confirmAsk()
                    }
                }
                Loader {
                    active: root.hasAsk
                    sourceComponent: GiltButton {
                        text: "取消"
                        primary: false
                        enabled: !root.askTimedOut
                        pixelSize: SgsTheme.font.button
                        // 8.8.2：只清本地选择，**不发应答**（见 clearAskSelection 注释）
                        onClicked: root.clearAskSelection()
                    }
                }
                Loader {
                    // ★8.8.2：只有「出牌阶段空闲 Ask」才出现「结束出牌」。
                    //   判定语义收在 ask_answer.js::isIdlePlay（type=13 且 prompt=play_phase），
                    //   页面不再写 type 数值比较（9.2 / 14.6 第 1 条）。
                    active: root.hasAsk && AskAnswer.isIdlePlay(root.ask)
                    sourceComponent: GiltButton {
                        text: "结束出牌"
                        primary: false
                        enabled: !root.askTimedOut
                        pixelSize: SgsTheme.font.button
                        onClicked: gameClient.answerAsk({ indices: [] })
                    }
                }
            }
        }
    }

    // ======================= 第 8 章：座位卡已迁至 components/SeatUnit.qml =======================
    // ★旧的第 4 章三 Row/Column + gameSeatComponent 骨架整体删除：座位几何现在由
    //   Layout.solveSeatLayout() 逐 dp 求解，卡内叠层由 SeatUnit.qml 按 8.2.1 归一化
    //   锚定实现（8.1.2 / 8.1.3 / 8.2.4）。本页只负责把 C++ Query 的结果搬进组件。

    // ---- 8.10 / 8.11 技能数据归一化：只搬中文名 / desc / 类型，不判断能否发动 ----
    function normalizeSkills(heroId, granted) {
        var out = [];
        var gs = granted || [];
        var i, s, nm;
        for (i = 0; i < gs.length; ++i) {
            s = gs[i];
            nm = String(s.name ? s.name : (s.nameCn ? s.nameCn : ""));
            if (nm.length === 0) continue;
            out.push({ id: String(s.id ? s.id : ""), name: nm,
                       desc: String(s.desc ? s.desc : ""),
                       kind: String(s.kind ? s.kind : "active"),
                       granted: true });     // 8.10.4：granted_skills 走虚线描边 +「获·」前缀
        }
        if (String(heroId).length > 0) {
            var hs = gameClient.heroSkills(String(heroId)) || [];
            for (i = 0; i < hs.length; ++i) {
                s = hs[i];
                nm = String(s.name ? s.name : (s.nameCn ? s.nameCn : ""));
                if (nm.length === 0) continue;
                var dup = false;
                for (var j = 0; j < out.length; ++j)
                    if (out[j].name === nm) { dup = true; break; }
                if (dup) continue;
                var kind = String(s.kind ? s.kind
                                  : (s.locked === true ? "locked"
                                     : (s.lord === true ? "lord" : "active")));
                out.push({ id: String(s.id ? s.id : ""), name: nm,
                           desc: String(s.desc ? s.desc : ""), kind: kind });
            }
        }
        return out;
    }

    // ---- 8.5 / V8-7：groupId>0 的转化组合整组一起选中 ----
    // ★9.2（type=2/3/12/13）：座位环点击的统一入口 —— 有本人 Ask 且该座位在**服务端给出的**
    //   合法目标集合里时，点击＝选/取消目标（askOverlay.toggleTarget）；否则维持
    //   「打开座位资料」。合法目标的来源只有两处：AskPush.options[].target_seat，
    //   或 C++ queryLegalTargets()（出牌阶段由所选的牌决定）；QML 不自算距离/攻击范围。
    function onSeatClicked(seat) {
        if (root.hasAsk && !root.askTimedOut) {
            var ts = askOverlay.targetCandidates(root.legalTargets);
            if (ts.indexOf(Number(seat)) >= 0) {
                askOverlay.toggleTarget(seat);
                return;
            }
        }
        root.openSeatInfo(seat);
    }

    function onHandCardClicked(index, cardId, groupId) {
        var a = root.selCards.slice(0);
        var g = Number(groupId ? groupId : 0);
        if (g > 0) {
            var m = gameClient.handCards;
            var group = [];
            if (m) {
                for (var i = 0; i < m.count(); ++i) {
                    var c = m.cardAt(i);
                    if (Number(c.groupId ? c.groupId : 0) === g) group.push(i);
                }
            }
            if (group.length === 0) group.push(index);
            var all = true;
            for (var j = 0; j < group.length; ++j)
                if (a.indexOf(group[j]) < 0) all = false;
            for (var k = 0; k < group.length; ++k) {
                var at = a.indexOf(group[k]);
                if (all) { if (at >= 0) a.splice(at, 1); }
                else if (at < 0) a.push(group[k]);
            }
        } else {
            var p = a.indexOf(index);
            if (p >= 0) a.splice(p, 1); else a.push(index);
        }
        root.selCards = a;
        root.syncSelCardIds();
        root.updateLegalTargets();
    }

    function syncSelCardIds() {
        var out = [];
        var m = gameClient.handCards;
        if (m) {
            for (var i = 0; i < root.selCards.length; ++i) {
                var c = m.cardAt(Number(root.selCards[i]));
                if (c && c.cardId !== undefined) out.push(String(c.cardId));
            }
        }
        root.selCardIds = out;
    }

    // ---- 8.9 / V8-14：合法目标集合只来自 C++ queryLegalTargets()，QML 不自算 ----
    function updateLegalTargets() {
        var out = [];
        if (root.selCardIds.length > 0) {
            var r = gameClient.queryLegalTargets(String(root.selCardIds[0])) || [];
            for (var i = 0; i < r.length; ++i)
                out.push(Number(r[i].seat !== undefined ? r[i].seat : r[i]));
        }
        root.legalTargets = out;
        root.refreshTargetLines();
    }

    function mySeatCenter() {
        if (!root.uiReady) return Qt.point(-1, -1);
        var p = myHeroFrame.mapToItem(ringArea, myHeroFrame.width / 2,
                                      myHeroFrame.height / 2);
        return Qt.point(p.x, p.y);
    }

    // 10.3.5 ENTER 起点：来源座位中心（本人取武将框中心）从 SeatRing 口
    //   换算到 StageScene 坐标。只做几何换算，不读任何对局状态。
    function stageEnterPoint(seat) {
        if (!root.uiReady || Number(seat) < 0) return Qt.point(-1, -1);
        var p;
        if (Number(seat) === Number(gameClient.mySeat)) {
            p = myHeroFrame.mapToItem(seatRing, myHeroFrame.width / 2,
                                      myHeroFrame.height / 2);
        } else {
            p = seatRing.centerOf(Number(seat));
        }
        if (!p || p.x < 0 || p.y < 0) return Qt.point(-1, -1);
        var s = stageScene.mapFromItem(seatRing, p.x, p.y);
        return Qt.point(s.x, s.y);
    }

    // 草稿态：选牌后向全部合法目标分叉画朱砂虚线（10.3.4 A）
    // ★8.11.5 额外一条：濒死期间当「当前被询问者」存在时，从他到濒死座位画纯金求桃线
    //   （variant="tao"，端点桃形）。被询问者只认 askState.deciderSeat —— 服务端不下发
    //   求桃顺序，QML 不推断「下一个是谁」。
    function refreshTargetLines() {
        if (!root.uiReady) return;
        var arr = [];
        if (root.legalTargets.length > 0) {
            var p0 = root.mySeatCenter();
            for (var i = 0; i < root.legalTargets.length; ++i) {
                var c = seatRing.centerOf(root.legalTargets[i]);
                if (c.x < 0) continue;
                arr.push({ x1: p0.x, y1: p0.y, x2: c.x, y2: c.y,
                           draft: true, variant: "normal" });
            }
        }
        if (root.dyingSeat >= 0 && root.pubDeciderSeat >= 0
                && root.pubDeciderSeat !== root.dyingSeat) {
            var from = seatRing.centerOf(root.pubDeciderSeat);
            var to = seatRing.centerOf(root.dyingSeat);
            if (from.x >= 0 && to.x >= 0) {
                arr.push({ x1: from.x, y1: from.y, x2: to.x, y2: to.y,
                           draft: false, variant: "tao" });
            }
        }
        targetLines.lines = arr;
        targetLines.shown = arr.length > 0;
    }

    // 确认态：EVT_CARD_USE 后实线 + 箭头，多目标分叉；steal/gain 反向、求桃纯金。
    // ★10.3.2：语义（谁是来源 / 哪些目标 / 反向还是求桃）由 fx/EventFxLayer 判定后
    //   经 lineRequested 下发；本函数只做"用 seatRing 中心点连线"这件布局相关的事。
    function drawConfirmLines(fromSeat, targets, variant) {
        var p0 = (fromSeat === gameClient.mySeat)
                 ? root.mySeatCenter() : seatRing.centerOf(fromSeat);
        if (!p0 || p0.x < 0) return;
        var tg = [];
        if (targets && targets.length !== undefined) {
            for (var i = 0; i < targets.length; ++i) tg.push(Number(targets[i]));
        }
        var v = (variant === "steal" || variant === "tao") ? variant : "normal";
        var arr = [];
        for (var j = 0; j < tg.length; ++j) {
            var c = (tg[j] === gameClient.mySeat)
                    ? root.mySeatCenter() : seatRing.centerOf(tg[j]);
            if (!c || c.x < 0) continue;
            arr.push({ x1: p0.x, y1: p0.y, x2: c.x, y2: c.y,
                       draft: false, variant: v });
        }
        if (arr.length === 0) return;
        targetLines.lines = arr;
        targetLines.shown = true;
        confirmLineTimer.restart();
    }
    Timer {
        id: confirmLineTimer
        interval: 900
        repeat: false
        onTriggered: root.refreshTargetLines()   // 240ms 淡出后回到草稿态
    }

    // ---- 10.3.5 stage 牌面解析：查不到就显「?」牌背，绝不编造牌名（8.11.9）----
    function resolveStageCard(rawId) {
        var m = gameClient.handCards;
        if (!m) return null;
        for (var i = 0; i < m.count(); ++i) {
            var c = m.cardAt(i);
            if (String(c.cardId ? c.cardId : "") === String(rawId))
                return { nameCn: String(c.nameCn ? c.nameCn : ""),
                         code: String(c.code ? c.code : ""),
                         suit: Number(c.suit ? c.suit : 0),
                         rank: Number(c.rank ? c.rank : 0),
                         cardType: Number(c.type ? c.type : 0) };
        }
        return null;
    }

    // ---- 10.3.2 第 2 条：页面**不写事件分支**，只在唯一转交点把事件交给表现层 ----
    // ★这里不再出现 `if (code === …)`：
    //   · 21 类事件 → 表现：`fx/EventFxLayer`（FxRegistry 映射表驱动 + 串行队列）
    //   · 战报（10.2 方案 B）/ 音频（10.5）：同样在 fx 层，与动画同队列
    //   · 展示态（dying / round / stage / 技能 / AOE / 指示线 / Ask 收起）：
    //     由上面的 `Connections { target: fxLayer }` 回填，页面只持有属性
    //   · 中央处理区五态（10.3.5）：独立**纯展示**状态机 `fx/StageModel`，同步喂一份
    //   ★顺序无关：fx 层入队播放，StageModel 立即更新，两者互不依赖。
    function onGameEvent(em) {
        if (!em || !root.uiReady) return;
        stageScene.onEvent(em, root.resolveStageCard, fxHost.skillName);
        fxLayer.onEvent(em);
    }
    Timer {
        id: aoeHideTimer
        interval: 900
        repeat: false
        onTriggered: root.clearAoe()
    }
    // ---- 8.10.2 已发动标记（限定 / 觉醒技）：纯本地展示态，不上传 ----
    // ★只认服务端 EVT_SKILL_FIRE 命中的那一次；不预测、不清空、不推断后续能否再发。
    function markSkillUsed(seat, sid) {
        var s = Number(seat);
        if (s < 0 || String(sid).length === 0) return;
        var list = (s === gameClient.mySeat) ? root.mySkills
                                             : (root.seatSkills[String(s)] || []);
        var once = false;
        for (var i = 0; i < list.length; ++i) {
            if (String(list[i].id) !== String(sid)) continue;
            var k = String(list[i].kind ? list[i].kind : "");
            once = (k === "limited" || k === "awaken");
            break;
        }
        if (!once) return;
        // ★property var 的深改不会触发绑定刷新 → 整表重建后再赋值
        var outer = {};
        for (var a in root.usedSkills) outer[a] = root.usedSkills[a];
        var inner = {};
        var cur = outer[String(s)] || ({});
        for (var b in cur) inner[b] = cur[b];
        inner[String(sid)] = true;
        outer[String(s)] = inner;
        root.usedSkills = outer;
    }

    function clearAoe() {
        root.aoeActive = false;
        root.aoeTargets = [];
        root.aoeResponded = [];
        root.aoeHurt = [];
        // aoeCurrentSeat 是绑定（aoeActive ? pubDeciderSeat : -1），不再赋值
        root.aoeCardName = "";
    }

    // ---- 8.2.5 / V8-48 hover 详情：注入窗口坐标下的 stage 禁入矩形与中央区矩形 ----
    function showHeroDetail(info) {
        if (!info) return;
        var merged = {};
        for (var k in info) merged[k] = info[k];
        var p = stage.mapToItem(null, 0, 0);
        merged.stage = { x: p.x, y: p.y, w: stage.width, h: stage.height };
        // ★8.2.5 尺寸公式与越界判定都以 `centerW / centerH` 为基准（不是整窗），
        //   故注入中央区矩形；浮层因此也不会被夹到右侧聊天区上。
        var pc = centerArea.mapToItem(null, 0, 0);
        merged.bounds = { x: pc.x, y: pc.y,
                          w: centerArea.width, h: centerArea.height };
        AppUi.showHeroDetail(merged);
    }

    function openSeatInfo(seat) {
        var p = root.seatPlayers[String(seat)] || ({});
        if (!p || p.seat === undefined) return;
        gameClient.queryProfile(Number(p.playerId));
        AppUi.openInfoCard("PlayerInfoCard", {
            nickname: String(p.nickname ? p.nickname : ""),
            seat: seat,
            profile: ({}),
            loading: true
        });
    }

    // ======================= 纯展示工具函数 =======================
    // ★兼容旧入口：第 8 章起统一走 HandArea.cardClicked → onHandCardClicked，
    //   groupId>0 的转化组合整组选中、并同步刷新合法目标与草稿指示线。
    function toggleCard(idx) {
        root.onHandCardClicked(idx, "", 0);
    }

    // 8.8.1 / V8-16：弃牌阶段 min_choose 未选满时「确定」禁用
    // ★9.3 第 6 条：数量校验唯一实现是 ask_answer.js 的 canConfirm（面板不各写一套）
    function confirmEnabled() {
        if (!root.hasAsk || root.askTimedOut) return false;
        return askOverlay.canConfirm;
    }

    // 8.11.4：弃牌态（ASK_DISCARD / 弃牌阶段）才显「手牌上限 N · 需弃 M 张」
    function discardNeed() {
        return (root.hasAsk && root.ask && root.ask.min_choose !== undefined)
               ? Number(root.ask.min_choose) : 0;
    }
    function showDiscardStat() {
        if (!root.hasAsk || !root.ask) return false;
        return String(root.ask.prompt) === "discard_phase"
               || String(root.ask.prompt) === "discard"
               || Number(gameClient.phaseId) === 4;
    }

    function confirmAsk() {
        if (!root.confirmEnabled()) return;
        // ★9.3：payload 只由 ask_answer.js 的 buildAnswer() 生成（牌用 chosen_cards、
        //   目标用 target_seat、转化技原样回传、下标仅三处白名单）。
        gameClient.answerAsk(askOverlay.answerPayload());
    }

    // ★2026-11-22 主动技：玩家点击技能胶囊 / 提示条「发动」才回答 YES_NO(是)；
    //   「跳过」回答 NO。未点击则等服务端超时代答，不再自动弹模态框。
    function onSkillChipClicked(skillId) {
        if (root.skillAskDeferred && String(skillId) === root.activeSkillAskId) {
            root.answerActiveSkill(true);
        }
    }

    function answerActiveSkill(yes) {
        if (!root.skillAskDeferred || root.askTimedOut) return;
        gameClient.answerAsk({ indices: yes ? [0] : [] });
    }

    function skillNameOf(id) {
        var ms = root.mySkills || [];
        for (var i = 0; i < ms.length; ++i) {
            if (String(ms[i].id) === String(id)) return String(ms[i].name);
        }
        return String(id);
    }

    // ★8.8.2「取消」的语义：**只清空本地选择（牌 / 目标 / 选项），不发送应答**，
    //   面板留在原地等玩家重选，由服务端计时/超时收口。
    //   原实现直接 `answerAsk({indices: []})` —— 等于替玩家提交「不选/否」，
    //   与方案书正好相反（本轮复审的行为级缺陷）。嵌套 Ask 的「只关最上层」
    //   需要 `depth` 语义，随第 9 章 Ask 体系接逻辑（8.8.2 实施边界）。
    function clearAskSelection() {
        root.selCards = [];
        root.selCardIds = [];
        root.legalTargets = [];
        // 9.3：选项 / 牌 / 目标三类选中一起清（面板的 sel 也归零）
        if (root.uiReady) askOverlay.clearSelection();
        root.refreshTargetLines();
    }

    function sendChat(text, channel) {
        var t = String(text === undefined || text === null ? "" : text).replace(/^\s+|\s+$/g, "");
        if (t.length === 0) return;
        gameClient.sendChat(channel, t);
        chatField.text = "";
        root.playUiSfx("send");      // 10.5 B3 发送聊天消息
    }

    // ★10.5：页面侧的语义音效统一入口（id 只从 audio_map.js 出，本文件零音频 id 字面量）
    function playUiSfx(kind) {
        // ★12 章：回放默认静音，页面语义音效（AOE/超时等）也不播
        if (AppUi.replayMode) return;
        var a = AudioMap.uiSfx(kind);
        if (a) SgsAudio.play(a.id, a.group);
    }

    function chatChannel() {
        // ★权威频道串（5.5.3 / C-01）：room:<roomId> / __world__；PVE 无房间频道回落世界
        return (chatBox.chanIndex === 0 && chatBox.hasRoomChannel)
               ? chatBox.roomChannel : "__world__";
    }

    // 阶段 key（走 i18n.js，禁止裸英文 key 上界面）
    // ★阶段值是 0 基（总体方案书：PREPARE=0 … FINISH=5），原实现按 1..6 映射，
    //   整体错位一档：出牌阶段会显示「摸牌」的提示，默认档还会把裸 key "evt" 打到界面上。
    function phaseKey() {
        switch (Number(gameClient.phaseId)) {
        case 0: return "turn_start";
        case 1: return "judge_replace";
        case 2: return "draw";
        case 3: return "play_phase";
        case 4: return "discard";
        case 5: return "turn_end";
        default: return "evt";
        }
    }

    function phaseColor() {
        switch (Number(gameClient.phaseId)) {
        case 0: return SgsTheme.color.phasePrepare;
        case 1: return SgsTheme.color.phaseJudge;
        case 2: return SgsTheme.color.phaseDraw;
        case 3: return SgsTheme.color.phasePlay;
        case 4: return SgsTheme.color.phaseDiscard;
        case 5: return SgsTheme.color.phaseEnd;
        default: return SgsTheme.color.disabled;
        }
    }

    function promptLine() {
        // ★9.4：超时后面板收起，但必须明确告诉玩家「为什么点不动了」
        if (root.askTimedOut) return "已超时，系统代答";
        if (!root.hasAsk) return "等待其他玩家操作…";
        var head = String(I18n.text(root.phaseKey()));
        // ★D9-14：9/10 共用服务端 prompt key `dying_peach`，i18n 文案说的是「救回自己」。
        //   救队友时必须用映射表给出的整句（含被救者座位），否则下方操作条与浮层标题
        //   一个说救自己、一个说救队友。语义只认 ask_answer.js，本处不做 type 判断。
        var body = String(AskAnswer.respondCaption(root.ask));
        if (body.length === 0) body = String(I18n.askPrompt(root.ask));
        if (body.length === 0) return head;
        // ★去重：弃牌阶段的 prompt 常常就是一个「弃牌」key，拼起来会成「弃牌：弃牌」
        //   （本轮本地假数据全流程截图实测），语义重复且占宽。相同则只显一次。
        if (body === head) return body;
        // 模板自己已带阶段名（如 play_phase「出牌阶段：请选择…」）→ 不再叠加 head
        if (body.indexOf(head) === 0) return body;
        // ★8.11.7 / V8-19：响应类问句本身就是完整句（「是否 … ？」）→ 不加阶段前缀。
        //   否则主公技代打会被拼成「出牌阶段：请选择要使用的牌（或点击跳过）：是否响应
        //   3 号位（主公）的【激将】，代为使用一张【杀】？」—— 整句判据不成立。
        if (body.indexOf("是否") === 0 || body.charAt(body.length - 1) === "？") return body;
        return head + "：" + body;
    }

    // ★roleComposition() 已删除：身份构成条改按 identity_table.js 公开配比展开（5.5.1），
    //   不再统计已亮明身份（那是隐藏信息口径，与 5.5.1「公开配比、不泄露 role」不符）。

    // ★skillSummary() 已删除：技能按钮移入 PlayStrip 右缘 SkillRail（4.5.5），
    //   MyHeroFrame 不再列技能文本（8.2.2「不再放在 MyHeroFrame 内」）。

    // ---- 4.5.5 MenuBar「返回」：强制退出对局 = 逃跑，必须二次确认 ----
    function confirmExit() {
        var alive = !(root.self && root.self.alive === false);
        var pve = gameClient.sessionId > 0;
        root.playUiSfx("warning");        // 10.5 B7 逃跑二次确认弹出
        if (alive) {
            AppUi.openDialog("Confirm", {
                title: "退出对局",
                text: "退出对局将被判定为逃跑并扣分，且本局无法再加入。是否继续？",
                okText: "确认逃跑",
                danger: true,
                onOk: function() { root.doExit(pve); }
            });
        } else {
            AppUi.openDialog("Confirm", {
                title: "离开本局",
                text: "离开本局（阵亡离场，不判逃跑）",
                okText: "离开",
                danger: false,
                onOk: function() { root.doExit(pve); }
            });
        }
    }

    function doExit(pve) {
        root.playUiSfx("flee");           // 10.5 C24 逃跑 / 阵亡离场
        if (pve) {
            // ★#191（2026-11-16）：PVE 退出回大厅「人机对战」页签（与结算页
            //   「返回大厅」同口径）——不走 resetLocalState()（清 selectedModeId
            //   会把用户踢回首页）。房间残留态由 onPveLeaveRsp 清理后路由自动落大厅。
            AppUi.resetPveExitState();
            gameClient.leavePveSession();
        } else {
            AppUi.resetLocalState();
            gameClient.leaveRoom();
        }
    }

    // ======================= 2026-11-24 官方选将流程：对局页内浮层 =======================
    // ★匹配完成 → GameStartPush 先到（inGame=true，座位与主公身份已亮出）→ 选将 Ask(17)
    //   直接压在对局桌面上；route.js 已改为 inGame 优先于 heroPicking，不再单独切页面。
    // ★三个态（缺一不可）：
    //   ① 本人有选将 Ask → 选将对话框（HeroPickDialog，非主公双列 / 主公单列）；
    //   ② 无本人 Ask 但选将未完成 → 等待浮层（等主公 / 等其余玩家）；
    //   ③ GameStart 事件（heroPickDone）→ 两个浮层一起收口，正式开战。
    readonly property bool heroPickAskOpen: root.hasAsk && Number(root.ask.type) === 17
    readonly property bool heroPickWaiting: gameClient.inGame && !gameClient.heroPickDone
                                            && !root.heroPickAskOpen

    Item {
        id: heroPickLayer
        objectName: "sgs.heroPickLayer"
        anchors.fill: parent
        z: 45
        visible: root.heroPickAskOpen || root.heroPickWaiting

        // ★2026-11-25：**不再压暗桌面**。选将对话框直接浮在真实对局桌面上，
        //   背景必须是可见的对局页面（官方 UI 同口径），而不是一块黑底；
        //   等待态也不遮桌面，座位与主公身份全程可见。
        HeroPickDialog {
            id: heroPickDialog
            visible: root.heroPickAskOpen
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width - SgsTheme.size("gapLg") * 2)
            height: Math.min(implicitHeight, parent.height - SgsTheme.size("gapLg") * 2)
            ask: root.ask
            reduceMotion: SgsTheme.reduceMotion
        }

        // 等待浮层：不遮挡桌面，只给一条明确状态（选将完成后自动消失）
        GiltFrame {
            id: heroPickWaitFrame
            visible: root.heroPickWaiting
            anchors.centerIn: parent
            width: SgsTheme.dp(440)
            height: SgsTheme.dp(150)
            clipContent: true

            Column {
                anchors.centerIn: parent
                spacing: SgsTheme.size("gapMd")

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: {
                        var si = gameClient.selfSeatInfo || ({});
                        var lord = si && si.role !== undefined && Number(si.role) === 0;
                        if (!lord && !AppUi.heroPickSubmitted) return "主公正在选将…";
                        return "等待其他玩家选将…";
                    }
                    color: SgsTheme.color.goldBright
                    font.pixelSize: SgsTheme.font.title
                    font.bold: true
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "座位与身份已就绪，全员选将完成后自动开战"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
            }
        }
    }
}
