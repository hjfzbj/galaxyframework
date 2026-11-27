pragma Singleton
// qml/theme/SgsTheme.qml —— 设计系统唯一取色/取值入口（UI 方案书 3.1 / 3.8.1 / 3.8.5）
//
// ★三条铁律
//   ① QML 任何位置禁止写字面量颜色 / 字号 / 圆角 / 区域宽高（V3-3 / V3-8）；
//      一律 SgsTheme.color.* / font.* / radius.* / anim.* / size() / dp()。
//   ② 本文件**不内嵌任何色值**：所有值来自 SgsThemeStore（C++，读 theme JSON）。
//      文件里出现的少量数字字面量仅为"主题包彻底缺失时的最后兜底"，正常运行不可达。
//   ③ 令牌命名：JSON 用点分全名（"bg.panel"），QML 用扁平 camelCase（bgPanel）。
//      ★这是与方案书文本的唯一差异（QML 属性名不能含点），已在
//      S10_ch3_测试与验收.md「方案书同步记录」登记。
import QtQml 2.15
import Sgs.Core 1.0

QtObject {
    id: root

    // ---- 主题包状态（3.8.7 换肤：themeRevision 变化触发全页重绘）----
    readonly property int themeRevision: SgsThemeStore.revision
    readonly property string themeName: SgsThemeStore.themeName
    readonly property var availableThemes: SgsThemeStore.availableThemes

    // ---- 运行期开关 ----
    // 3.8.3 强制约束 ②：开启后所有时长归零、只保留状态变化（几何不变）
    property bool reduceMotion: false
    // 3.1 尺寸表驱动自适应：窗口缩放只改这一个因子（F-51）
    property real scaleFactor: 1.0
    // ★诊断：`--shot-hold-fx`（main.cpp 的只读自检开关）把**全部动效时长放大 8 倍**。
    //   存在的理由：3.8.3 的动效全在 240–600ms，`--shot-delay` 的采样几乎不可能与
    //   某一条动画精确对齐 —— 不慢放，第 10 章"这个事件到底画出来没有"的判据就只能
    //   靠运气截图。正常启动恒 1（对真实对局零影响）；`reduceMotion` 仍然优先（归零）。
    //   ★为什么由 main.qml 赋值、不在这里自己读 `sgsFxHold`：`pragma Singleton` 的
    //     对象**看不到根 context 属性**（`typeof sgsFxHold` 恒为 "undefined"，实测），
    //     而普通页面/组件看得到 —— 所以开关只能由一个真实加载的页面转写进来。
    property int holdScale: 1

    // =====================================================================
    // 取值原语：**每次都读 SgsThemeStore.tokens 这个 Q_PROPERTY**，
    // 从而建立 QML 绑定依赖 —— 换主题时全部引用自动重算（3.8.7「即时生效」）。
    // =====================================================================
    function _raw(key) {
        var m = SgsThemeStore.tokens;
        if (!m) return undefined;
        return m[key];
    }
    function _color(key, fallback) {
        var v = root._raw(key);
        if (v === undefined || v === null) return fallback;
        var s = String(v);
        return s.length > 0 ? s : fallback;
    }
    function _num(key, fallback) {
        var v = root._raw(key);
        if (v === undefined || v === null) return fallback;
        var n = Number(v);
        return isNaN(n) ? fallback : n;
    }
    function _int(key, fallback) { return Math.round(root._num(key, fallback)); }

    // =====================================================================
    // 3.1 尺寸表：所有控件尺寸从 size(name) 取，缩放只改 scaleFactor
    // =====================================================================
    function size(name) { return root._num("size." + name, 0) * root.scaleFactor; }
    // 3.1 逻辑像素换算：QML 禁止读 Screen.pixelDensity 自行算缩放
    function dp(x) { return x * root.scaleFactor; }
    // 动效时长：reduceMotion 时归零（3.8.3 ②）
    // ★函数名用 dur()，不能叫 anim() —— 与下方 `anim` 属性同名会自我递归
    function dur(name) {
        if (root.reduceMotion) return 0;
        return root._int("anim." + name, 0) * root.holdScale;
    }
    // 字号：走主题包，禁止页面写字面量
    function fontSize(name) { return root._int("font." + name, 12); }

    // =====================================================================
    // 3.8.1 颜色令牌（扁平映射；括号内为 JSON 点分全名）
    // =====================================================================
    readonly property QtObject color: QtObject {
        // 底色
        readonly property color bgBase: root._color("color.bg.base", "transparent")
        readonly property color bgBase2: root._color("color.bg.base2", "transparent")
        readonly property color bgTable: root._color("color.bg.table", "transparent")
        readonly property color bgPanel: root._color("color.bg.panel", "transparent")
        readonly property color bgControl: root._color("color.bg.control", "transparent")
        readonly property color bgUser: root._color("color.bg.user", "transparent")
        readonly property color cardPaper: root._color("color.card.paper", "transparent")
        // 文字 / 墨
        readonly property color textMain: root._color("color.text.main", "transparent")
        readonly property color textDim: root._color("color.text.dim", "transparent")
        // ★文字专用语义色（3.8.1 之外的补充，已在 S10_ch3 同步记录登记）：
        //   深色底上「错误红 / 金提示」若直接用 semantic.danger / gold.dim 作文字色，
        //   实测对比度只有 2.5 / 2.3（WCAG AA 需 4.5），远看糊成一片。
        //   色相沿用同一族，只提亮度 → 填色 / 描边继续用 semantic.danger、gold.dim。
        readonly property color textDanger: root._color("color.text.danger", "transparent")
        readonly property color textGold: root._color("color.text.gold", "transparent")
        readonly property color inkMain: root._color("color.ink.main", "transparent")
        readonly property color inkSilhouette: root._color("color.ink.silhouette", "transparent")
        // 金 / 朱砂 / 竹青
        readonly property color gold: root._color("color.gold", "transparent")
        readonly property color goldBright: root._color("color.gold.bright", "transparent")
        readonly property color goldDim: root._color("color.gold.dim", "transparent")
        readonly property color cinnabar: root._color("color.cinnabar", "transparent")
        readonly property color cinnabarLight: root._color("color.cinnabar.light", "transparent")
        readonly property color bamboo: root._color("color.bamboo", "transparent")
        // 主/次按钮
        readonly property color actionPrimaryFrom: root._color("color.action.primary.from", "transparent")
        readonly property color actionPrimaryTo: root._color("color.action.primary.to", "transparent")
        readonly property color actionSecondary: root._color("color.action.secondary", "transparent")
        // 势力（与 sgs::Kingdom 六值一一对应：0 蜀 / 1 吴 / 2 魏 / 3 群 / 4 晋 / 5 神）
        readonly property color kingdomShu: root._color("color.kingdom.shu", "transparent")
        readonly property color kingdomWu: root._color("color.kingdom.wu", "transparent")
        readonly property color kingdomWei: root._color("color.kingdom.wei", "transparent")
        readonly property color kingdomQun: root._color("color.kingdom.qun", "transparent")
        readonly property color kingdomJin: root._color("color.kingdom.jin", "transparent")
        readonly property color kingdomShen: root._color("color.kingdom.shen", "transparent")
        // 身份（sgs::RoleId：0 主 / 1 忠 / 2 反 / 3 内 / 255 未知）
        readonly property color roleLord: root._color("color.role.lord", "transparent")
        readonly property color roleLoyal: root._color("color.role.loyal", "transparent")
        readonly property color roleRebel: root._color("color.role.rebel", "transparent")
        readonly property color roleRenegade: root._color("color.role.renegade", "transparent")
        readonly property color roleUnknown: root._color("color.role.unknown", "transparent")
        // 排行榜前三名徽章（6.4「前三名金 / 银 / 铜徽」）：金复用 goldBright，
        // 银 / 铜各一枚专属令牌，避免借用身份色 / 势力色造成语义串色（3.8.1）。
        readonly property color rankSilver: root._color("color.rank.silver", "transparent")
        readonly property color rankBronze: root._color("color.rank.bronze", "transparent")
        // 卡牌类型（sgs::CardType 8 值归并为 4 组）
        readonly property color cardTypeBasic: root._color("color.cardType.basic", "transparent")
        readonly property color cardTypeTrick: root._color("color.cardType.trick", "transparent")
        readonly property color cardTypeDelay: root._color("color.cardType.delay", "transparent")
        readonly property color cardTypeEquip: root._color("color.cardType.equip", "transparent")
        // 花色
        readonly property color suitBlack: root._color("color.suit.black", "transparent")
        readonly property color suitRed: root._color("color.suit.red", "transparent")
        // 伤害属性（军争预留）
        readonly property color damageNormal: root._color("color.damage.normal", "transparent")
        readonly property color damageFire: root._color("color.damage.fire", "transparent")
        readonly property color damageThunder: root._color("color.damage.thunder", "transparent")
        // 勾玉血槽
        readonly property color hpFull: root._color("color.hp.full", "transparent")
        readonly property color hpEmpty: root._color("color.hp.empty", "transparent")
        // 阶段（sgs::Phase）
        readonly property color phasePrepare: root._color("color.phase.prepare", "transparent")
        readonly property color phaseJudge: root._color("color.phase.judge", "transparent")
        readonly property color phaseDraw: root._color("color.phase.draw", "transparent")
        readonly property color phasePlay: root._color("color.phase.play", "transparent")
        readonly property color phaseDiscard: root._color("color.phase.discard", "transparent")
        readonly property color phaseEnd: root._color("color.phase.end", "transparent")
        // 语义色（全名）
        readonly property color semanticSuccess: root._color("color.semantic.success", "transparent")
        readonly property color semanticOnline: root._color("color.semantic.online", "transparent")
        readonly property color semanticWarning: root._color("color.semantic.warning", "transparent")
        readonly property color semanticDanger: root._color("color.semantic.danger", "transparent")
        readonly property color semanticDisabled: root._color("color.semantic.disabled", "transparent")
        readonly property color semanticHighlight: root._color("color.semantic.highlight", "transparent")
        // 语义色短名别名（3.8.1 令牌命名约定：一个色值只有一处定义）
        readonly property color danger: root._color("color.semantic.danger", "transparent")
        readonly property color success: root._color("color.semantic.success", "transparent")
        readonly property color warning: root._color("color.semantic.warning", "transparent")
        readonly property color disabled: root._color("color.semantic.disabled", "transparent")
        readonly property color highlight: root._color("color.semantic.highlight", "transparent")
        // 叠层
        readonly property color overlayDark: root._color("color.overlay.dark", "transparent")
        readonly property color overlayMask: root._color("color.overlay.mask", "transparent")
    }

    // 3.8.1 势力色表：中文名 → 颜色令牌。新增势力**只在此表加一行**，
    //   座位环 / 本方武将框等所有显示势力处统一调用 kingdomColor()，不再各自 switch。
    readonly property var kingdomColorTable: ({
        "魏": root.color.kingdomWei,
        "蜀": root.color.kingdomShu,
        "吴": root.color.kingdomWu,
        "群": root.color.kingdomQun,
        "晋": root.color.kingdomJin,
        "神": root.color.kingdomShen
    })
    // 未登记势力统一回落灰底（「?」由调用方显示）
    function kingdomColor(name) {
        var c = root.kingdomColorTable[String(name)];
        return c !== undefined ? c : root.color.disabled;
    }

    // 3.8.1 叠层透明度（色与 alpha 分开存，换主题时两者可独立调）
    readonly property QtObject alpha: QtObject {
        readonly property real overlayDark: root._num("alpha.overlay.dark", 0.80)
        readonly property real overlayMask: root._num("alpha.overlay.mask", 0.55)
        readonly property real dead: root._num("alpha.dead", 0.55)
        readonly property real disabled: root._num("alpha.disabled", 0.55)
    }

    // 3.7 / 3.8.7 动画语义色（fx.*）
    readonly property QtObject fx: QtObject {
        readonly property color sha: root._color("fx.sha", "transparent")
        readonly property color shan: root._color("fx.shan", "transparent")
        readonly property color tao: root._color("fx.tao", "transparent")
        readonly property color jiu: root._color("fx.jiu", "transparent")
        readonly property color wuxie: root._color("fx.wuxie", "transparent")
        readonly property color gold: root._color("fx.gold", "transparent")
        readonly property color judge: root._color("fx.judge", "transparent")
        readonly property color dying: root._color("fx.dying", "transparent")
        readonly property color skill: root._color("fx.skill", "transparent")
        readonly property color dim: root._color("fx.dim", "transparent")
    }

    // 3.1 / 3.8.5 字号（sp）
    readonly property QtObject font: QtObject {
        readonly property int body: root._int("font.body", 15)
        readonly property int caption: root._int("font.caption", 13)
        readonly property int card: root._int("font.card", 17)
        readonly property int title: root._int("font.title", 24)
        readonly property int button: root._int("font.button", 15)
        readonly property int calligraphy: root._int("font.calligraphy", 28)
        readonly property int huge: root._int("font.huge", 56)
        readonly property int numeric: root._int("font.numeric", 17)
        // 3.8.1 字号红线：几何受限微型角标（装备槽 / 技能角标 / 牌面顶栏）专用，
        // 下限 11sp；背景装饰书法大字走 decor。二者都随主题包换肤，QML 零乘系数。
        readonly property int micro: root._int("font.micro", 11)
        readonly property int decor: root._int("font.decor", 180)
    }

    // 3.8.5 圆角
    readonly property QtObject radius: QtObject {
        readonly property int sm: root._int("radius.sm", 4)
        readonly property int md: root._int("radius.md", 8)
        readonly property int pill: root._int("radius.pill", 999)
        readonly property int none: root._int("radius.none", 0)
        readonly property int hair: root._int("radius.hair", 1)
        readonly property int tiny: root._int("radius.tiny", 2)
    }

    // 3.8.3 动效时长（统一来源；reduceMotion 时全部为 0）
    readonly property QtObject anim: QtObject {
        readonly property int cardSelect: root.dur("cardSelect")
        readonly property int turn: root.dur("turn")
        readonly property int damageFloat: root.dur("damageFloat")
        readonly property int judgeFlip: root.dur("judgeFlip")
        readonly property int drawFly: root.dur("drawFly")
        readonly property int playFly: root.dur("playFly")
        readonly property int toastIn: root.dur("toastIn")
        readonly property int toastOut: root.dur("toastOut")
        readonly property int impact: root.dur("impact")
        readonly property int breath: root.dur("breath")
        readonly property int fxTotal: root.dur("fxTotal")
        readonly property int fxStep: root.dur("fxStep")
        readonly property int switchAnim: root.dur("switch")
        readonly property int sceneFade: root.dur("sceneFade")
        // 4.5.5 MenuBar 公告横幅滚动速度（px/s）。
        // ★不是时长：reduceMotion 时**不清零**（清零会让横幅瞬间跳到末尾），
        //   而是由 MenuBar 自己按 reduceMotion 决定是否滚动（静态显示首条）。
        readonly property int marqueeSpeed: root._int("anim.marqueeSpeed", 40)
    }

    // 公告横幅有限通知参数（4.5.3 A / 2026-11-22）
    //   bannerRepeat  ：滚动 / 停留次数（到次即收起）
    //   bannerDwellMs ：正文装得下时每轮静态停留时长
    //   bannerMaxMs   ：整条横幅最长展示时长（兜底上限，到点必收）
    readonly property QtObject announce: QtObject {
        readonly property int bannerRepeat: Math.max(1, root._int("announce.bannerRepeat", 3))
        readonly property int bannerDwellMs: Math.max(300, root._int("announce.bannerDwellMs", 2200))
        readonly property int bannerMaxMs: Math.max(1000, root._int("announce.bannerMaxMs", 45000))
    }

    // 4.1 / 7.1.3 交互时序（非动效，reduceMotion 不影响）
    readonly property QtObject timing: QtObject {
        // 7.1.3 ②：MatchPage 最短展示时长，默认 900ms。
        // ★方案书「允许 600–1500，主题包可调」是**硬边界**，必须钳制：
        //   主题包写 5000 会让用户每次开局都干等 5 秒（匹配页不是加载页），
        //   写 0 则画面一闪而过（等于没做匹配表演）。越界一律收敛到区间端点。
        readonly property int matchMinShowMs:
            Math.max(600, Math.min(1500, root._int("timing.matchMinShowMs", 900)))
    }

    // 3.1 比例常量（全工程仅有的两个宽高比 + 两个裁剪焦点）
    readonly property QtObject ratio: QtObject {
        readonly property real hero: root._num("ratio.hero", 0.75)
        readonly property real card: root._num("ratio.card", 0.712643678)
        readonly property real focusHero: root._num("ratio.focusHero", 0.30)
        readonly property real focusCard: root._num("ratio.focusCard", 0.50)
    }

    // 3.8.8 InkScene 几何参数（笔触与回纹密度属几何令牌，不写死在页面里）
    readonly property QtObject ink: QtObject {
        readonly property int strokeCount: root._int("ink.strokeCount", 5)
        readonly property real strokeAlpha: root._num("ink.strokeAlpha", 0.18)
        readonly property real mountainAlpha: root._num("ink.mountainAlpha", 0.10)
        readonly property real vignetteAlpha: root._num("ink.vignetteAlpha", 0.35)
        readonly property int repeatDensity: root._int("ink.repeatDensity", 24)
        readonly property real repeatAlpha: root._num("ink.repeatAlpha", 0.06)
        readonly property real calligraphyAlpha: root._num("ink.calligraphyAlpha", 0.06)
    }

    // 3.8.7 换肤入口（设置页 11.3 下拉调用）
    function loadTheme(name) { return SgsThemeStore.loadTheme(name); }
}
