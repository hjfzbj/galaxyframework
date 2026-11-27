pragma Singleton
// qml/state/AppUi.qml —— 页面层 UI 本地态（UI 方案书 4.3 注）
//
// ★这六个态**不进协议、不写 GameClient、不加 Q_PROPERTY**（4.3 明文禁止）：
//   registering / selectedMode(Id) / heroPicking / matching / resultVisible / replayMode
//   ——它们是"界面此刻在显示什么"的本地状态，会话/对局状态由 gameClient 提供。
// ★为什么做成单例而不是 main.qml 的属性：15 个页面都要读同一份，
//   而 QML 的 id 不能跨文件引用；单例是 Qt 5.15 唯一无副作用的共享方式。
import QtQml 2.15

QtObject {
    id: root

    // ---- 4.3 路由用本地态 ----
    property bool   registering: false        // 注册页（保持当前连接，返回即回登录页）
    property string selectedModeId: ""        // 空串 = 首页（模式选择）
    property string lobbyCategory: ""         // ★信息架构修订：首页大按钮选中的大类（如"身份局"）
    property bool   heroPicking: false        // currentAsk.type === 17
    // ★2026-11-24 官方选将流程：本人已提交选将（等待其他人时据此显示不同等待文案）。
    property bool   heroPickSubmitted: false
    property bool   matching: false           // 人机对战 / 竞技场占位
    property string matchKind: "pve"          // pve / comingSoon（7.1 / 7.2）
    // 7.1.3 / 7.1.2：PVE 的创建参数（人数 / 单局时长 / 包类 / 禁将 / 点将）。
    // ★为什么放在 UI 本地态：结算页「再来一局」（F-45 PVE 分支）必须用**同一份**配置
    //   重新 createPveSessionWithConfig，而该请求不接受"上次配置"回读。
    // ★权威副本在用户态 pve.json（SgsPvePrefs），这里只是"本局生效值"的内存镜像；
    //   启动时由 ModeSelectPage 调 loadPveConfig() 灌入，保存时由 PveSetupDialog 覆盖。
    property int    pveSeatCount: 5
    property int    pvePlayTimeSec: 30
    property var    pveHeroPacks: []          // 选中的武将包 id
    property var    pveCardPacks: []          // 选中的卡牌包 id
    property var    pveBannedHeroes: []       // 禁将 id（上限 8）
    property string pvePreferredHero: ""      // 点将 id，空串 = 不指定
    property bool   pvePrefsLoaded: false     // 已从用户态读过一次
    property bool   resultVisible: false      // 收到 gameOver 且 !inGame
    property bool   replayMode: false         // 录像查看器模式
    // 4.5.3 右上功能组 / 个人中心打开的辅助页（排行 / 公告 / 设置 / 资料 / 录像）。
    // ★同样是 UI 本地态：这些页面不属于 4.3 的会话状态机，进入/退出不改连接与对局。
    property string subPage: ""
    // ★11.3：设置页「管理服务器列表」跳 ServerSelectPage 时记下来源子页，
    //   返回时回到设置页（否则关掉子页会直接落到大厅，用户丢失设置上下文）。
    property string subPageReturn: ""

    // ★2026-11-13 新增 UI 本地态（仍是「界面此刻在显示什么」，不进协议 / GameClient）：
    //   selectedReplay —— 录像列表选中的文件路径，ReplayPage 只读显示，不解码帧（4.5.7）。
    //   settingsTab    —— 设置页左侧 tab 当前项；资料页「账号安全」入口靠它跳到指定 tab。
    //   profileTab     —— 个人中心左侧 tab 当前项。
    property string selectedReplay: ""
    property string settingsTab: "connection"
    property string profileTab: "profile"

    // ★4.5.2 A / 流程 3：版本不匹配后**阻断登录与重连**（不提供"仍要继续"）。
    //   置位后 ServerSelectPage 不再发起连接、LoginPage 登录按钮禁用，直到换版本重启。
    property bool   versionBlocked: false

    // ---- 结算数据（gameOver 载荷，纯展示）----
    property var    lastResult: ({})
    property int    resultWinnerSide: -1

    // 4.5.2 B：注册页填了昵称 → 等 loggedIn 后再 createNickname（异步顺序红线）
    property string pendingNickname: ""

    // ---- 全局层：Toast / 对话框 / 资料浮层 ----
    property string toastText: ""
    property string dialogId: ""              // 空串 = 无模态
    property var    dialogArgs: ({})
    // ★4.5.5 层级表 z=25：HeroDetailCard / PlayerInfoCard 是**非模态资料浮层**，
    //   与 z=50 的模态对话框分开挂载（不压暗全屏、不拦其它座位 hover）。
    property string infoCardId: ""            // 空串 = 无资料浮层
    property var    infoCardArgs: ({})
    property string busyText: ""              // 非空 = 全局加载态文案

    // ---- 8.2.5 武将 hover 详情（纯 UI 本地态，不进协议 / 不写 GameClient / 不入录像）----
    // ★同一时刻恒 ≤1 个浮层（3.7.4）：新一次 hover 直接覆盖 heroDetail，不叠加实例。
    // ★8.2.1 身份推测标注：Map<seat, "主|忠|反|内|?">，只存在这里，
    //   不写 state_、不上传、不进录像、不作为任何合法性判断输入。
    property var    heroDetail: ({})
    property var    seatGuesses: ({})
    function showHeroDetail(info) { root.heroDetail = info || {}; }
    function closeHeroDetail() { root.heroDetail = {}; }
    function setSeatGuess(seat, value) {
        var m = {};
        for (var k in root.seatGuesses) m[k] = root.seatGuesses[k];
        m[String(seat)] = String(value);
        root.seatGuesses = m;
    }
    function seatGuess(seat) {
        var v = root.seatGuesses[String(seat)];
        return v === undefined ? "?" : String(v);
    }

    signal toastRequested(string text)
    signal dialogOpened(string id)
    signal dialogClosed()

    function toast(text) {
        root.toastText = String(text === undefined || text === null ? "" : text);
        root.toastRequested(root.toastText);
    }

    function openDialog(id, args) {
        root.dialogArgs = args || ({});
        root.dialogId = String(id);
        root.dialogOpened(root.dialogId);
    }

    function closeDialog() {
        if (root.dialogId === "") return;
        root.dialogId = "";
        root.dialogArgs = ({});
        root.dialogClosed();
    }

    // z=25 资料浮层（PlayerInfoCard / HeroDetailCard）：点卡外或 ESC 关闭
    function openInfoCard(id, args) {
        root.infoCardArgs = args || ({});
        root.infoCardId = String(id);
    }

    function closeInfoCard() {
        root.infoCardId = "";
        root.infoCardArgs = ({});
    }

    function openSubPage(file) {
        root.subPage = String(file === undefined || file === null ? "" : file);
    }

    function closeSubPage() {
        root.subPage = "";
    }

    // ---- 7.1.2：PVE 用户设置（内存镜像；权威副本在用户态 pve.json）----
    // 包名中文映射：只用于副标题展示，未知包原样显示（部署新包时不至于显示空白）
    function packLabel(id) {
        var m = { "standard": "标准包", "standard_ex": "EX 包" };
        return m[String(id)] !== undefined ? m[String(id)] : String(id);
    }

    // 把一份配置写进内存镜像。cfg 缺字段时保持原值（保存路径与载入路径共用）。
    function applyPveConfig(cfg) {
        if (!cfg) return;
        if (cfg.seatCount !== undefined)   root.pveSeatCount = Number(cfg.seatCount);
        if (cfg.playTimeSec !== undefined) root.pvePlayTimeSec = Number(cfg.playTimeSec);
        if (cfg.heroPacks !== undefined)   root.pveHeroPacks = cfg.heroPacks;
        if (cfg.cardPacks !== undefined)   root.pveCardPacks = cfg.cardPacks;
        if (cfg.bannedHeroes !== undefined) root.pveBannedHeroes = cfg.bannedHeroes;
        if (cfg.preferredHero !== undefined) root.pvePreferredHero = String(cfg.preferredHero);
    }

    // 本局创建请求用的配置对象（createPveSessionWithConfig 的唯一入参来源）
    function pveConfig() {
        return {
            seatCount: root.pveSeatCount,
            playTimeSec: root.pvePlayTimeSec,
            heroPacks: root.pveHeroPacks,
            cardPacks: root.pveCardPacks,
            bannedHeroes: root.pveBannedHeroes,
            preferredHero: root.pvePreferredHero
        };
    }

    // 模式卡副标题：「5 人 · 30s · 标准包」（口径见 7.1.2 表格末行）
    // ★不在这里查武将中文名：单例不依赖 gameClient 上下文属性，保证任何构建下都能取值。
    // ★**不放禁将数**：模式卡宽度约 200dp，caption(14px) 下一行只装得下约 13 个汉字宽，
    //   实测「6 人 · 30s · 标准包 · 禁 1」会被卡片 clipContent 从两端切掉；
    //   禁将数在 `PveSetupDialog` 里显式展示（「已禁 N / 8」），卡片上不重复。
    function pveConfigSummary() {
        // ★用紧凑分隔「·」（不带空格）：1024×640 下 cardW 收窄、caption 也跟着缩到 ~11px，
        //   带空格的「6 人 · 30s · 标准包」实测被 elide 掉包名，紧凑写法能完整显示。
        var parts = [String(root.pveSeatCount) + "人",
                     String(root.pvePlayTimeSec) + "s"];
        var hp = root.pveHeroPacks || [];
        if (hp.length === 1) {
            parts.push(root.packLabel(hp[0]));
        } else if (hp.length > 1) {
            // 多包时列名会超宽，按数量表述（逐包明细在对话框里看）
            parts.push(hp.length + "个包");
        }
        return parts.join("·");
    }

    // 4.3：退出登录只清本地态并回 LoginPage；切换服务器才断开连接
    function resetLocalState() {
        root.registering = false;
        root.selectedModeId = "";
        root.lobbyCategory = "";
        root.heroPicking = false;
        root.heroPickSubmitted = false;
        root.matching = false;
        root.matchKind = "pve";
        root.resultVisible = false;
        root.lastResult = ({});
        root.resultWinnerSide = -1;
        root.subPage = "";
        root.subPageReturn = "";
        root.selectedReplay = "";
        // ★第 12 章：回放模式属于本局本地态，退出/换号必须复位（否则下一局按回放渲染）
        root.replayMode = false;
        root.settingsTab = "connection";
        root.profileTab = "profile";
        root.pendingNickname = "";
        // ★第 8 章：hover 详情与身份推测标注都是本局本地态，离开对局必须清零，
        //   否则下一局会残留上一个座位的「? 推测」与一张悬空浮层（V8-42）。
        root.closeHeroDetail();
        root.seatGuesses = ({});
        root.closeDialog();
        root.closeInfoCard();
    }

    // ★#191（2026-11-16）：PVE 离场（结算页「返回大厅」/ 对局中退出）回大厅
    //   「人机对战」页签的本地态清理——清结算/对局残留但**保留 selectedModeId /
    //   lobbyCategory**（7.1.3：清了会把用户踢回首页）。与 resetLocalState 的
    //   区别只在 selectedModeId/lobbyCategory/subPage 等导航态；房间残留态
    //   （inRoom_ 等）由 GameClient.onPveLeaveRsp / onPveEventPush 统一清理。
    function resetPveExitState() {
        root.heroPicking = false;
        root.heroPickSubmitted = false;
        root.matching = false;
        root.matchKind = "pve";
        root.resultVisible = false;
        root.lastResult = ({});
        root.resultWinnerSide = -1;
        root.closeHeroDetail();
        root.seatGuesses = ({});
        root.closeDialog();
        root.closeInfoCard();
    }
}
