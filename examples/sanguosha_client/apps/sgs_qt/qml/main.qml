// qml/main.qml —— 应用根：路由壳 + 全局层（UI 方案书 4.3 / 4.4 交付物 1）
//
// ★页面切换**状态驱动**，不靠按钮硬跳（4.3）：唯一的路由判据是 js/route.js::resolve()，
//   输入是一个"会话 + UI 本地态"快照，输出页面 qrc 路径。本文件不写任何 if/else 路由分支。
// ★UI 本地态（registering / selectedModeId / heroPicking / matching / resultVisible / subPage）
//   由 state/AppUi.qml 持有：不进协议、不写 GameClient、不加 Q_PROPERTY（4.3 注）。
// ★异步顺序红线（12.4.1 第 4 条）：connectToServer() 后等 connectedChanged(true) 再 login；
//   login() 后等 loggedInChanged(true) 再建房/入房/匹配。本文件是这条纪律的唯一执行点。
// ★Toast 层（z=40）与 Dialog 层（z=50）挂在这里，不属于任何页面，页面切换不销毁（4.5 ③）。
import QtQuick 2.15
import QtQuick.Window 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
// ★10.5：SgsAudio 是唯一播放入口（3.9.1），路由驱动 BGM 需要本模块
import Sgs.Core 1.0
import "panels"
import "js/layout.js" as Layout
import "js/route.js" as Route
import "js/i18n.js" as I18n
// ★10.5 A 表：场景 BGM 的 id 只从映射表出（本文件不写死任何 bgm_* 字面量）
import "js/audio_map.js" as AudioMap
// ★9.2：选将 Ask 是否由整页承载，只问映射表（AskAnswer.pageHosted），
//   不在路由壳里写 `ask.type === 17` 的数值判断。
import "ask/ask_answer.js" as AskAnswer

// ★用 Window 而不是 QuickControls2 的 ApplicationWindow：本工程全部控件自绘
//   （3.8.5「无原生 Qt 默认样式外露」），窗口只需要一个可承载 Item 的顶层容器，
//   不引入 Controls 的 style 插件链。
Window {
    id: win

    visible: true
    // 3.1 窗口尺寸口径：W/H 取内容区（不含系统标题栏）
    width: 1280
    height: 800
    minimumWidth: Layout.MIN_W
    minimumHeight: Layout.MIN_H
    title: qsTr("三国杀")
    color: SgsTheme.color.bgBase

    // ★11.4「窗口可最大化 / 全屏」：F11 / Alt+Enter 切换全屏（桌面游戏通行快捷键）。
    //   最大化仍走系统标题栏；全屏只是同一套几何公式换一个视口，不做全屏专用布局（11.4.1）。
    Shortcut {
        sequences: ["F11", "Alt+Return", "Alt+Enter"]
        onActivated: win.visibility = (win.visibility === Window.FullScreen)
                                      ? Window.Windowed : Window.FullScreen
    }

    // ---- 3.1 尺寸表驱动自适应：窗口缩放只改这一个因子（F-51）----
    function applyScale() {
        SgsTheme.scaleFactor = Layout.scaleFactor(width, height);
    }
    Component.onCompleted: {
        applyScale();
        // ★诊断：`--shot-hold-fx` 把全部动效时长放大 8 倍（慢放，便于截图/肉眼核对）。
        //   ★必须在这里转写：`SgsTheme` 是 pragma Singleton，**看不到**根 context 的
        //     `sgsFxHold`（实测 typeof 恒 undefined），而窗口/页面看得到。正常启动为 false。
        if (typeof sgsFxHold !== "undefined" && sgsFxHold === true) {
            SgsTheme.holdScale = 8;
            // 运行期证据（L2 断言）：慢放确实起来了，且放大倍数与开关一致
            console.log("theme.holdScale=" + SgsTheme.holdScale);
        }
        // ★诊断：`--reduce-motion` 启动即开「减少动效」（10.3.2 第 5 条）。
        //   设置页开关只能人手点，无头取证没有入口 → 这条红线长期只有"代码里有"自证。
        //   ★同样必须在这里转写（pragma Singleton 看不到 context 属性）。
        if (typeof sgsReduceMotion !== "undefined" && sgsReduceMotion === true) {
            SgsTheme.reduceMotion = true;
            // 运行期证据：L2 断言"开关真的生效"，而不是"参数被解析了但没人用"
            console.log("theme.reduceMotion=" + (SgsTheme.reduceMotion ? 1 : 0));
        }
        // ★10.5 A1：启动即按当前路由起 BGM（Loader 首帧 source 就绪后再算一次，
        //   与 onSourceChanged 同一函数，靠 bgmCurrent 去重，不会重播）。
        Qt.callLater(function() { win.applyBgm(String(pageLoader.source)); });
        // ★7.1.2：把用户态 PVE 设置灌进内存镜像，**在启动时读一次**。
        //   放在这里而不是 ModeSelectPage：内存镜像描述的是"用户配置"，与先落到哪一页无关；
        //   否则直开 MatchPage（--page 诊断）会拿到默认 5 人，量不到 3/8 人的自适应布局。
        if (!AppUi.pvePrefsLoaded) {
            AppUi.applyPveConfig(SgsPvePrefs.load());
            AppUi.pvePrefsLoaded = true;
        }
        // ★诊断开关 `--result-demo <normal|pve>`（11.1 / F-44 画面取证）：
        //   注入一份**只读展示用**的结算数据（5 座位、积分、逃跑标记），让结算面板
        //   在不打完真实对局的前提下也能被截图核对。它不写 GameClient、不发协议、
        //   不改真实结算路径；真实数据链路仍由 gameOver(result) 分支承载（见下方 ⑤）。
        if (typeof startupResultDemo !== "undefined"
                && String(startupResultDemo).length > 0) {
            AppUi.lastResult = ({
                winner_side: 0,
                results: [
                    { seat: 0, role: 0, score_delta: 12,  fled: false },
                    { seat: 1, role: 1, score_delta: 8,   fled: false },
                    { seat: 2, role: 2, score_delta: -9,  fled: false },
                    { seat: 3, role: 3, score_delta: -5,  fled: true  },
                    { seat: 4, role: 2, score_delta: -7,  fled: false }
                ]
            });
            AppUi.resultWinnerSide = 0;
            AppUi.resultVisible = true;
        }
        // ★诊断开关 `--dialog <Name>`（只影响"先弹哪一个"）：取「模态是否完整落在窗口内」
        //   的画面证据用。默认空串 = 不自动弹任何对话框，完全按业务事件驱动。
        if (String(startupDialog).length > 0) {
            var dlgId = String(startupDialog).replace(/\*$/, "");
            AppUi.openDialog(dlgId, dlgId === "ServerEdit" ? ({ mode: "add" }) : ({}));
        }
        // ★诊断开关 `--info-card <Id>`（默认空串）：启动后立刻打开 z=25 资料浮层。
        //   与 --dialog 同一性质：只改"先看哪一态"，不写业务状态、不发协议之外的请求。
        //   PlayerInfoCard 的资料由 queryProfile 回执填充（Mock 即时回包；
        //   正式版查询失败显"资料暂不可用"，不弹空白框——与业务路径同一条收口）。
        if (String(startupInfoCard).length > 0) {
            AppUi.openInfoCard(String(startupInfoCard), ({ nickname: "我", seat: 0 }));
            if (String(startupInfoCard) === "PlayerInfoCard")
                gameClient.queryProfile(0);
        }
        // ★诊断开关 `--match-kind <pve|comingSoon>`（默认空串）：把 MatchPage 钉到某一态。
        //   7.2 的 comingSoon 态在正式构建里没有可见入口（刻意不做假入口），
        //   不钉住就取不到画面证据；它不触发任何协议（0x1082 只在 ModeSelectPage 里发）。
        if (String(startupMatchKind).length > 0)
            AppUi.matchKind = String(startupMatchKind);
        // ★诊断：--lobby-category 把大厅页签钉到指定大类（需配合 --page 使用）
        if (String(startupLobbyCategory).length > 0) {
            AppUi.lobbyCategory = String(startupLobbyCategory);
            var ids = SgsModeUiPolicy.modesOfCategory(AppUi.lobbyCategory);
            if (ids.length > 0) AppUi.selectedModeId = String(ids[0]);
        }
        // ★诊断：--lobby-mode 把大厅页签钉到指定场次（覆盖 --lobby-category 的首场次默认；
        //   identity_arena 等非首场次页签的 V7-9 构图证据必须能钉进去，不发协议）
        if (String(startupLobbyMode).length > 0)
            AppUi.selectedModeId = String(startupLobbyMode);
        // ★诊断：--settings-tab 把设置页左栏钉到指定 tab（账号安全等没有手点就无法取证的栏）
        if (String(startupSettingsTab).length > 0)
            AppUi.settingsTab = String(startupSettingsTab);
    }
    onWidthChanged: applyScale()
    onHeightChanged: applyScale()

    // ---- 路由快照（任何一项变化都会整体重算，Loader 只在页面字符串变化时重载）----
    readonly property var snapshot: ({
        subPage: AppUi.subPage,
        replay: AppUi.replayMode,
        connected: gameClient.connected,
        loggedIn: gameClient.loggedIn,
        registering: AppUi.registering,
        matching: AppUi.matching,
        inMatch: gameClient.inMatch,
        heroPicking: AppUi.heroPicking,
        inGame: gameClient.inGame,
        resultVisible: AppUi.resultVisible,
        inRoom: gameClient.inRoom,
        selectedMode: AppUi.selectedModeId !== ""
    })

    // ======================= 页面宿主 =======================
    Loader {
        id: pageLoader
        anchors.fill: parent
        // ★唯一路由判据：4.3 状态表 + 三处优先级全部在 route.js 内实现。
        // ★startupPage 是 `--page <页面>` 诊断开关（默认空串）：只用于"先看哪一页"，
        //   不参与任何业务判断；留空时完全按状态机路由（V4-8 / V4-10 / V4-14 取证据用）。
        source: startupPage.length > 0 ? startupPage : Route.resolve(win.snapshot)

        // 页面切换的运行期证据（V4-5 / V4-21：抓 stdout/stderr 即可核对路由序列）
        onSourceChanged: {
            console.log("route.page=" + Route.name(String(source)));
            // ★10.5 A 表：BGM 由**路由**驱动（页面是唯一触发点，页面自己不放 BGM 逻辑）。
            win.applyBgm(String(source));
        }
    }

    // ======================= 10.5 A 表：场景 BGM（单路循环，路由驱动）=======================
    // ★A1–A9 的 id 全部来自 js/audio_map.js::bgmForRoute，本文件零 bgm_* 字面量。
    // ★同一 id 不重启（A1 注：登录/注册沿用 bgm_connect；A2 注：大厅不交叉淡入）。
    // ★A9 回放页默认静音 = `stop("BGM")`；`muteAll` 由 SgsAudio 内部处理，这里不判。
    property string bgmCurrent: ""
    function applyBgm(page) {
        var req = AudioMap.bgmForRoute(page, {
            pve: Number(gameClient.sessionId) > 0,
            heroBgm: "",                     // A6 预留：暂无产生点（武将专属 BGM）
            result: AppUi.lastResult,
            mySeat: Number(gameClient.mySeat)
        });
        var id = req ? String(req.id) : "";
        if (id === win.bgmCurrent) return;
        win.bgmCurrent = id;
        if (id.length === 0) SgsAudio.stop("BGM");
        else SgsAudio.play(id, "BGM");
    }

    // ======================= 全局层 =======================
    ToastLayer {
        anchors.fill: parent
        z: 40
    }
    // ★4.5.5 层级表 z=25：资料浮层（PlayerInfoCard / HeroDetailCard，非模态）
    InfoCardLayer {
        anchors.fill: parent
        z: 25
    }
    DialogLayer {
        anchors.fill: parent
        z: 50
    }

    // ======================= 3.9.4 / 11.3 语音字幕 =======================
    // ★字幕只在 VOICE 播放且 subtitles.json 命中时出现；「设置 → 音频 → 语音字幕」
    //   关闭后 SgsAudio.subtitle 恒为空串，本层自动隐藏（开关的唯一真源在 C++）。
    property bool subtitleShowing: false
    Timer {
        id: subtitleTimer
        interval: 3200
        repeat: false
        onTriggered: win.subtitleShowing = false
    }
    Connections {
        target: SgsAudio
        function onSubtitleChanged() {
            if (SgsAudio.subtitlesEnabled && String(SgsAudio.subtitle).length > 0) {
                win.subtitleShowing = true;
                subtitleTimer.restart();
            } else {
                win.subtitleShowing = false;
                subtitleTimer.stop();
            }
        }
    }
    Item {
        id: subtitleLayer
        objectName: "sgs.subtitle"
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        // 抬到操作区上方，避免压住手牌 / 底部按钮
        anchors.bottomMargin: Math.round(parent.height * 0.20)
        width: Math.min(parent.width * 0.72, SgsTheme.size("tooltipMaxWidth") * 2.4)
        height: subtitleText.implicitHeight + SgsTheme.size("gapSm") * 2
        visible: win.subtitleShowing && SgsAudio.subtitlesEnabled
                 && String(SgsAudio.subtitle).length > 0
        z: 30

        Rectangle {
            anchors.fill: parent
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.overlayDark
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim
        }
        Text {
            id: subtitleText
            // 只锚左右 + 垂直居中，宽度显式给定：避免「height ← implicitHeight ← 宽度 ←
            // anchors.fill ← height」的绑定环（文本换行时 Qt 会报 binding loop）。
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: SgsTheme.size("gapSm")
            anchors.rightMargin: SgsTheme.size("gapSm")
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: SgsAudio.subtitlesEnabled ? String(SgsAudio.subtitle) : ""
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.body
        }
    }

    // ======================= 11.4 最小可用尺寸提示 =======================
    // ★窗口本身已用 minimumWidth/Height 钳制到 1024×640；本提示覆盖"平台/小屏
    //   强制给出更小内容区"的兜底场景（正常桌面上不会出现）。
    Rectangle {
        objectName: "sgs.minSizeHint"
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: SgsTheme.size("gapMd")
        width: minSizeText.implicitWidth + SgsTheme.size("gapLg")
        height: minSizeText.implicitHeight + SgsTheme.size("gapSm")
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.overlayDark
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.semanticWarning
        // 窗口被钳制在最小值时本条不可达；小屏（物理分辨率不足）才需要提示
        visible: win.width < Layout.MIN_W || win.height < Layout.MIN_H
                 || Screen.width < Layout.MIN_W || Screen.height < Layout.MIN_H
        z: 38

        Text {
            id: minSizeText
            anchors.centerIn: parent
            text: "窗口小于最小可用尺寸 1024×640，部分内容可能被截断"
            color: SgsTheme.color.semanticWarning
            font.pixelSize: SgsTheme.font.caption
        }
    }

    // ======================= 状态机（4.3 生命周期） =======================
    Connections {
        target: gameClient

        // ① 断线：一律清本地态并回 ServerSelectPage（route.js 的 !connected 分支）
        function onConnectedChanged(v) {
            if (!v) AppUi.resetLocalState();
        }

        // ② 登录成功：注册页填了昵称则**先**建昵称（4.5.2 B 异步顺序红线）
        function onLoggedInChanged(v) {
            if (!v) { AppUi.resetLocalState(); return; }
            if (AppUi.pendingNickname.length > 0) {
                var nick = AppUi.pendingNickname;
                AppUi.pendingNickname = "";
                gameClient.createNickname(nick);
            }
        }

        // ③ Ask：type===17 即选将期 → 置 heroPicking（4.3「heroPicking 必须优先于 inRoom/inGame」）
        // ★置位/清位规则（2026-11-24 官方选将流程修订）：
        //   type===17 → 置位；非选将的新 Ask → 清位；
        //   **空 ask（应答后 GameClient 广播）不清位** —— 选将浮层要留到全员选完；
        //   收口改由 `heroPickDone`（GameStart 事件）负责，而不是 GameStartPush
        //   （后者现在提前到选将开始前下发，用于先亮座位与身份）。
        function onAskReceived(ask) {
            var t = (ask && ask.type !== undefined) ? Number(ask.type) : -1;
            if (AskAnswer.pageHosted(t)) {
                AppUi.heroPicking = true;
                AppUi.heroPickSubmitted = false;
            } else if (t >= 0) {
                AppUi.heroPicking = false;
            }
            // t < 0（ask 被消费/清空）：heroPicking 保持，由 heroPickDone 收口
        }

        // ③c 全员选将完成（GameStart 事件）：选将浮层/等待条收口（官方流程）
        function onHeroPickDoneChanged() {
            if (gameClient.heroPickDone) {
                AppUi.heroPicking = false;
                AppUi.heroPickSubmitted = false;
            }
        }

        // ③b Ask 超时（G-03 系统代答）：选将期就此结束，清位（4.3 清位分支：超时/开局/结算/离房）
        //   ★同时置 heroPickSubmitted：本人已由系统代答，等待浮层应显示「等待其他玩家选将…」
        //   而不是「主公正在选将…」。
        function onAskTimedOut() {
            AppUi.heroPicking = false;
            AppUi.heroPickSubmitted = true;
        }

        // ④ 进入对局：applyStart() 之后 inGame=true → 清 resultVisible / matching
        // ★2026-11-24：**不再在此清 heroPicking** —— GameStartPush 已提前到选将前，
        //   此时选将可能刚开始；heroPicking 由 Ask(17) 置位、由 heroPickDone 收口。
        function onGameStateChanged() {
            if (gameClient.inGame) {
                AppUi.resultVisible = false;
                // ★2026-11-25：**不再在此清 matching** —— GameStartPush 已提前到选将前，
                //   若这里立即退出匹配页，AI 逐个加入的匹配动画会一闪而过（用户实测退化）。
                //   匹配动画由 MatchPage 自己的最短展示时长收口（届时 inGame 已为 true，
                //   路由自然落到对局页面）。
            }
        }

        // ⑤ 结算：收到 gameOver 且 !inGame（此时 inRoom 可能仍为 true，路由靠优先级解决）
        function onGameOver(result) {
            AppUi.lastResult = result ? result : ({});
            AppUi.resultWinnerSide = (result && result.winner_side !== undefined)
                                     ? Number(result.winner_side) : -1;
            AppUi.resultVisible = true;
            AppUi.heroPicking = false;
            AppUi.matching = false;
            // ★10.5 D3：己方获胜播本人武将胜利台词（A7/A8 的 BGM 由结果页路由触发，
            //   这里只补台词；平局/失败不出胜利语音，兜底静默不报错）。
            if (AudioMap.selfWon(result, Number(gameClient.mySeat)) === 1) {
                var si = gameClient.selfSeatInfo || ({});
                var vid = AudioMap.voiceId("win", String(si.heroId ? si.heroId : ""), "");
                if (vid.length > 0) SgsAudio.play(vid, "VOICE");
            }
        }

        // ⑥ 撤离房间：清房间相关的 UI 本地态（选将态随之失效）
        function onRoomStateChanged() {
            if (!gameClient.inRoom && !gameClient.inGame) {
                AppUi.heroPicking = false;
                // ★2026-11-16 用户实测"被踢出后对话框不自动关闭"：离房/被踢/
                //   解散收口时随手关掉残留模态（如离开确认）。版本升级模态由
                //   versionBlocked 守护，不误关。
                if (!AppUi.versionBlocked) AppUi.closeDialog();
            }
        }

        // ⑥a ★S-16（7.1.2 / V7-6）：服务端回显「实际生效」的 PVE 配置 → 校正内存镜像。
        //   ★只覆盖回显里真的带了的字段；旧服务端不带 6–9 时 echoed=false，什么都不做，
        //     避免把用户的本地设置刷成空。
        function onPveConfigEchoed() {
            var e = gameClient.pveEcho;
            if (!e || e.echoed !== true) return;
            var next = {
                heroPacks: (e.heroPacks !== undefined) ? e.heroPacks : AppUi.pveHeroPacks,
                cardPacks: (e.cardPacks !== undefined) ? e.cardPacks : AppUi.pveCardPacks,
                bannedHeroes: (e.bannedHeroes !== undefined) ? e.bannedHeroes : AppUi.pveBannedHeroes,
                preferredHero: (e.preferredHero !== undefined) ? e.preferredHero : AppUi.pvePreferredHero
            };
            AppUi.applyPveConfig(next);
        }

        // ⑥b ★第 6 章 6.3 / V6-5：RoomDismiss(0x1048 evt=10) → GameClient 已
        //   resetRoomState() 并 emit roomStateChanged，路由按 4.3 自动回 ModeLobbyPage
        //   （selectedModeId 未清），这里只补中文 Toast 与 UI 本地态，不硬跳页。
        //   两种到达路径：①框架 dissolve() 时房间内尚有人 → 全体广播；
        //   ②最后一人主动离房 → 插件 onPlayerLeaveRoom 点对点补发（广播列表
        //   里已无离房者）——1 人房离开稳定看到「房间已解散」（2026-11-16）。
        //   插件不得、也没有主动 dismissRoom（S-19）。
        function onRoomDismissed() {
            AppUi.heroPicking = false;
            AppUi.toast("房间已解散");
        }

        // ⑦ 统一错误提示（5.2）：任何错误码给中文可读文案、不显示裸码；
        //   调试模式（SGS_DEBUG=1）可附加码值。★10003 不回显原词由 GameClient 侧保证。
        //   ★code=4 VersionRejected = L1 版本门禁被拒 → 与 L2 同口径弹升级模态阻断
        //     （5.2「状态条版本不匹配 + 模态升级框 + 登录按钮禁用 + 阻断重连」）。
        function onErrorOccurred(code, msg) {
            var c = Number(code);
            if (c === 4) {
                AppUi.versionBlocked = true;
                win.showUpgradeModal("客户端版本过低，已被服务器拒绝（L1 版本门禁）。",
                                     msg && String(msg).length > 0 ? String(msg) : "");
            }
            AppUi.toast(I18n.errorText(c, msg, sgsDebug === true));
        }

        // ⑧ 版本不一致 → **模态升级框阻断登录与重连**（4.5.2 A「不提供仍要继续」）
        function onVersionMismatch(coreVer, protoVer, clientVerMin) {
            AppUi.versionBlocked = true;
            win.showUpgradeModal(
                "客户端与服务器协议版本不一致，已阻断登录与重连。\n"
                + "core " + coreVer + " / proto " + protoVer
                + "\n客户端最低要求 " + clientVerMin, "");
        }

        // ⑨ ★10.4 / F-43 软告警：**仅日志 + 调试模式提示**，不阻断对局（12.6 B2）。
        //   两条都来自 GameClient 的自检（不在对局流程里抛错、不改状态、不发协议）。
        function onAskConsistencyWarning(detail) {
            win.softWarn("ask", String(detail === undefined || detail === null ? "" : detail));
        }
        function onSnapshotFpMismatched(localFp, remoteFp) {
            win.softWarn("fp", "本地 " + String(localFp) + " / 远端 " + String(remoteFp));
        }
    }

    // ★10.4：软告警的唯一落点。语义：**不阻断**——不弹模态、不清状态、不停对局。
    //   非调试模式只进日志（qDebug 之外不惊扰玩家）；调试模式给一行 Toast 便于取证。
    function softWarn(kind, detail) {
        console.log("softwarn." + String(kind) + "=" + String(detail));
        if (sgsDebug === true)
            AppUi.toast("一致性软告警（不影响对局）：" + String(detail));
    }

    // ★两层版本校验共用的升级模态（5.2）：不提供「仍要继续」，唯一出口是退出。
    function showUpgradeModal(detail, extra) {
        AppUi.openDialog("Confirm", {
            title: "版本不匹配",
            text: detail + (extra && extra.length > 0 ? ("\n" + extra) : "")
                  + "\n请升级客户端后重试。",
            okText: "退出",
            danger: true,
            cancelVisible: false,
            onOk: function() {
                AppUi.resetLocalState();
                gameClient.disconnectFromServer();
            }
        });
    }
}
