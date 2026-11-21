// qml/panels/AskOverlay.qml —— Ask 浮层宿主（方案书 8.1.1 + 第 9 章 Ask 体系）
//
// ★本文件在第 9 章从「选项网格」升级为**宿主**：几何 / 遮罩 / 选中态 / 应答构造都在这，
//   具体长什么样由 ask/AskPanelFactory.qml 按 type 分派（9.2），面板本身只渲染 options。
// ★★仍然**不承载**提示文字、倒计时条与确定/取消/结束按钮：
//   三者统一在用户区 PromptStrip（4.5.5 / 8.8.2），否则同一个 Ask 会出现两条倒计时、
//   两组按钮（一处禁用一处可用），违反 8.1.1。
// ★★规则红线（1.3 约束① / 9.1）：只把服务端下发的 options 渲染出来、把玩家的选中
//   按 9.3 的语义回传，**不做任何合法性判断**；数量校验也只是 min/max（9.3 第 6 条）。
//   应答 payload 的唯一构造入口是 ask/ask_answer.js 的 buildAnswer()。
// ★几何（8.1.1）：中心 (0.5·W, 0.72·H)，w = clamp(0.62·W, 420, 680)，
//   h = clamp(0.34·H, 160, 220)；只覆盖中央区，绝不覆盖用户区 / 聊天区。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../ask"
import "../ask/ask_answer.js" as AskAnswer

Item {
    id: root
    objectName: "sgs.askOverlay"

    property var ask: ({})
    // 选牌类 Ask 的牌源与选中下标（由 HandArea 维护，8.5.1）
    property var handModel: null
    property var handSel: []
    // 9.4：收到 EVT_ASK_ANSWERED（事件 19）后本层立即收起
    property bool answered: false
    property bool timedOut: false

    // ★!! 收敛 undefined：currentAsk 无效时 QML 拿到 undefined，
    //   `undefined && x` 仍返回 undefined，绑 bool 会告警。
    readonly property bool active: !!ask && ask.type !== undefined
    readonly property int askType: active ? Number(ask.type) : -1
    readonly property var options: active && ask.options ? ask.options : []
    readonly property var panelInfo: AskAnswer.panelFor(root.askType)
    // 9.2：选将（17）由整页 HeroPickPage 承载，对局页浮层不得重复弹出
    readonly property bool pageHosted: AskAnswer.pageHosted(root.askType)
    // 需要在中央浮层画内容的类型才创建面板（其余靠手牌区 / 座位环 + PromptStrip）
    readonly property bool hasContent: root.active && !root.pageHosted && root.panelInfo.center
    // 保留给 8.1.1 判据的可读派生值：本层渲染的一切都来自 options
    readonly property bool hasOptions: root.options.length > 0

    // 选中集合：{indices, cards, targets, skill}；★每次整体换新对象（QML var 数组原地改不刷新）
    property var sel: AskAnswer.emptySelection()

    readonly property bool canConfirm: AskAnswer.canConfirm(root.ask, root.sel,
                                                           root.handSel, root.handModel)

    readonly property real panelW: Math.max(420, Math.min(680, Math.round(root.width * 0.62)))
    readonly property real panelH: Math.max(160, Math.min(220, Math.round(root.height * 0.34)))

    visible: root.active && root.hasContent && !root.answered

    // ---- 9.3 应答构造：唯一出口 ----
    function answerPayload() {
        return AskAnswer.buildAnswer(root.ask, root.sel, root.handSel, root.handModel);
    }

    // 第 13 章 EXP-05：诊断开关 `--ask-auto-submit` 通过 objectName 找到本层后调用。
    //   走与玩家点「确定」**完全相同**的路径（canConfirm → answerPayload → answerAsk），
    //   不绕过数量校验；调用方需先用 toggleIndex/toggleCard 选好选项。
    function submit() {
        if (!root.active || root.timedOut) return;
        if (!root.canConfirm) return;
        gameClient.answerAsk(root.answerPayload());
    }

    // 9.3 第 1 条：合法目标集合（服务端 options 优先，其次 C++ queryLegalTargets 结果）。
    //   座位环点击由 GamePage 调本函数判定「是否把它当目标选中」。
    function targetCandidates(legalFallback) {
        return AskAnswer.targetSeats(root.ask, legalFallback);
    }

    // 单击即应答（是/否、多选项、响应类「不响应」）：语义已在面板侧定好
    function submitNow(ans) {
        if (!root.active || root.timedOut) return;
        gameClient.answerAsk(ans);
    }

    function clearSelection() {
        root.sel = AskAnswer.emptySelection();
    }

    function toggleIndex(i) {
        var idx = root.sel.indices ? root.sel.indices.slice(0) : [];
        var at = idx.indexOf(Number(i));
        if (at >= 0) {
            idx.splice(at, 1);
        } else {
            var mx = AskAnswer.maxChoose(root.ask);
            if (mx > 0 && idx.length >= mx) idx = idx.slice(idx.length - mx + 1);
            idx.push(Number(i));
        }
        root.sel = { indices: idx,
                     cards: root.sel.cards ? root.sel.cards.slice(0) : [],
                     targets: root.sel.targets ? root.sel.targets.slice(0) : [],
                     skill: root.sel.skill ? root.sel.skill : "" };
    }

    function toggleCard(optIndex) {
        var opts = (root.ask && root.ask.options) ? root.ask.options : [];
        var o = opts[Number(optIndex)];
        if (!o || !o.card || o.card.id === undefined) return;
        var id = Number(o.card.id);
        var arr = root.sel.cards ? root.sel.cards.slice(0) : [];
        var at = -1;
        for (var i = 0; i < arr.length; ++i)
            if (arr[i] && Number(arr[i].id) === id) { at = i; break; }
        if (at >= 0) {
            arr.splice(at, 1);
        } else {
            // 9.3 第 6 条：超过 max_choose 不再接受（不是替换 —— 替换会静默改掉玩家已选的牌）
            var mx = AskAnswer.maxChoose(root.ask);
            if (mx > 0 && arr.length >= mx) return;
            arr.push(o.card);
        }
        root.sel = { indices: root.sel.indices ? root.sel.indices.slice(0) : [],
                     cards: arr,
                     targets: root.sel.targets ? root.sel.targets.slice(0) : [],
                     skill: root.sel.skill ? root.sel.skill : "" };
    }

    function toggleTarget(seat) {
        var s = Number(seat);
        var arr = root.sel.targets ? root.sel.targets.slice(0) : [];
        var at = arr.indexOf(s);
        if (at >= 0) {
            arr.splice(at, 1);
        } else {
            // 9.5 V9-8：target_max=1 时选第二个目标**被拒绝**（不替换、不静默改选）
            var mx = AskAnswer.maxTarget(root.ask);
            if (mx > 0 && arr.length >= mx) return;
            arr.push(s);
        }
        root.sel = { indices: root.sel.indices ? root.sel.indices.slice(0) : [],
                     cards: root.sel.cards ? root.sel.cards.slice(0) : [],
                     targets: arr,
                     skill: root.sel.skill ? root.sel.skill : "" };
    }

    // 新的 Ask 到来 → 清空上一轮的选中（9.4：面板状态一律以服务端下一条 Ask 为准）
    onAskChanged: root.clearSelection()

    // 中央区压暗遮罩（3.7.4：不用 Blur，只用半透明矩形；无 MouseArea，不吃点击）
    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.overlayDark
        opacity: SgsTheme.alpha.overlayMask * 0.45
    }

    GiltFrame {
        // 中心 (0.5·W, 0.72·H)（8.1.1）
        x: Math.round((parent.width - width) / 2)
        y: Math.round(parent.height * 0.72 - height / 2)
        width: root.panelW
        height: root.panelH
        clipContent: true

        AskPanelFactory {
            anchors.fill: parent
            anchors.margins: SgsTheme.size("gapXs")
            ask: root.ask
            sel: root.sel
            handSel: root.handSel
            handModel: root.handModel
            timedOut: root.timedOut
            onSubmit: root.submitNow(answer)
            onToggleIndex: root.toggleIndex(index)
            onToggleCard: root.toggleCard(optionIndex)
            onToggleTarget: root.toggleTarget(seat)
            onRefuse: root.submitNow({ indices: [] })
        }
    }
}
