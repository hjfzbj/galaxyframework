// qml/fx/FontFx.qml —— 通用文字特效组件（UI 方案书 3.7.1 廉价手段白名单，零位图）
//
// ★输入 text / fontStyle / colorScheme / mode / duration，输出可复用的文字动画。
// ★全部只用属性动画（scale / opacity / x / y / rotation），零 Shader、零序列帧、
//   零 layer FBO；reduceMotion 开启时直接跳终态（3.7.3 强制约束 ②）。
// ★单帧并发特效 ≤3 组、单组 ≤600ms（3.7.4 C）；本组件自身即一组。
//
// ★为什么文字包在 holder 里、用 Transform 做位移：
//   3.7.1 要求「位移/斜切用 x/y + rotation 属性动画」，但如果 Text 直接
//   `anchors.centerIn: parent`，再对它的 x/y 做 NumberAnimation 会被 anchor 覆盖
//   （起始帧会跳到 0,0）——这是初版 `floatUp` 的真实缺陷。改为：
//   位置由 anchors 决定（恒定居中），位移由 Translate / Rotation 变换承担，
//   两者互不打架，且仍属属性动画白名单。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string text: ""
    property string fontStyle: "calligraphy"   // body / caption / card / title / button / calligraphy / huge
    property string colorScheme: "gold"        // fx 令牌名：sha/shan/tao/jiu/wuxie/gold/judge/dying/skill/dim
    // impact   冲击缩放（杀/技能/回合开始）
    // slide    斜掠冲入（闪）
    // floatUp  上浮飘字（伤害 −N / 回复 +N）
    // wave     逐字错位入场（丈八蛇矛 4 字横排，3.7.2）
    // flip     翻牌（判定 / 身份亮明，绕 Y 轴 180°）
    // glowBreath 呼吸高亮（2 层半透明矩形替代 Glow，3.7.1）
    // overlay  覆盖罩（单矩形 opacity 0→0.45→0，3.7.1 银/金/朱砂三档）
    property string mode: "impact"
    property int duration: SgsTheme.anim.fxTotal
    property bool showShockwave: mode === "impact"
    // 覆盖罩档位："" = 跟随 colorScheme；"silver" / "gold" / "cinnabar"
    property string veilScheme: ""
    // 字距（默认 2 保持既有观感；密集布局可调 0，如 7.1.3 匹配状态行）
    property real letterSpacing: 2

    readonly property color tint: {
        switch (colorScheme) {
            case "sha": return SgsTheme.fx.sha;
            case "shan": return SgsTheme.fx.shan;
            case "tao": return SgsTheme.fx.tao;
            case "jiu": return SgsTheme.fx.jiu;
            case "wuxie": return SgsTheme.fx.wuxie;
            case "judge": return SgsTheme.fx.judge;
            case "dying": return SgsTheme.fx.dying;
            case "skill": return SgsTheme.fx.skill;
            case "dim": return SgsTheme.fx.dim;
            default: return SgsTheme.fx.gold;
        }
    }
    readonly property color veilColor: {
        switch (veilScheme) {
            case "silver": return SgsTheme.fx.shan;
            case "gold": return SgsTheme.fx.gold;
            case "cinnabar": return SgsTheme.fx.sha;
            default: return root.tint;
        }
    }

    readonly property int _fontPx: SgsTheme.fontSize(fontStyle)
    readonly property real _staggerPx: SgsTheme.dp(10)

    // 逐字错位：≤4 段（3.7.1「≤4 个 Text Item，不逐字建树」）
    readonly property var _chunks: {
        var s = String(root.text);
        if (s.length === 0) return [];
        var n = Math.min(4, s.length);
        var size = Math.ceil(s.length / n);
        var out = [];
        for (var i = 0; i < s.length; i += size) out.push(s.substr(i, size));
        return out;
    }
    // wave 模式的唯一驱动量：一条 NumberAnimation 0→1，各段按相位算透明度
    property real waveProgress: 0

    implicitWidth: Math.max(label.implicitWidth, chunkRow.implicitWidth)
    implicitHeight: Math.max(label.implicitHeight, chunkRow.implicitHeight)

    // ---------------- 覆盖罩（单矩形，1 个 Item）----------------
    Rectangle {
        id: veil
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: root.veilColor
        opacity: 0.0
        visible: root.mode === "overlay"
    }

    // ---------------- 呼吸高亮：2 层半透明矩形（替代 Glow，无 FBO）----------------
    Rectangle {
        id: glowOuter
        anchors.fill: parent
        anchors.margins: -SgsTheme.size("gapXs")
        radius: SgsTheme.radius.sm
        color: root.tint
        opacity: 0.15
        visible: root.mode === "glowBreath"
    }
    Rectangle {
        id: glowInner
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: root.tint
        opacity: 0.15
        visible: root.mode === "glowBreath"
    }

    // ---------------- 冲击波：单个圆角矩形环（scale 0→2.2 + opacity 1→0）----------------
    Rectangle {
        id: shockwave
        anchors.centerIn: parent
        width: Math.max(holder.width, holder.height) * 0.9
        height: width
        radius: SgsTheme.radius.md
        color: "transparent"
        border.width: Math.max(2, Math.round(SgsTheme.size("borderThick")))
        border.color: root.tint
        opacity: 0.0
        scale: 0.0
        visible: root.showShockwave
    }

    Item {
        id: holder
        anchors.centerIn: parent
        width: root.implicitWidth
        height: root.implicitHeight

        // 单段文字（impact / slide / floatUp / flip / glowBreath / overlay）
        Text {
            id: label
            anchors.centerIn: parent
            text: root.text
            color: root.tint
            font.pixelSize: root._fontPx
            font.bold: true
            font.letterSpacing: root.letterSpacing
            style: Text.Outline
            styleColor: SgsTheme.color.inkMain
            opacity: 0.0
            scale: 1.0
            visible: root.mode !== "wave"

            transform: [
                Translate { id: shift },
                Rotation {
                    id: flipY
                    origin.x: label.width / 2
                    origin.y: label.height / 2
                    axis { x: 0; y: 1; z: 0 }
                    angle: 0
                }
            ]
        }

        // 逐字错位（wave）：≤4 段共用一条驱动动画
        Row {
            id: chunkRow
            anchors.centerIn: parent
            spacing: SgsTheme.size("gapXs")
            visible: root.mode === "wave"

            Repeater {
                model: root._chunks

                Text {
                    id: chunk
                    text: modelData
                    color: root.tint
                    font.pixelSize: root._fontPx
                    font.bold: true
                    font.letterSpacing: root.letterSpacing
                    style: Text.Outline
                    styleColor: SgsTheme.color.inkMain
                    opacity: Math.max(0.0, Math.min(1.0,
                                root.waveProgress * Math.max(1, root._chunks.length) - index))
                    transform: Translate { y: (1.0 - chunk.opacity) * root._staggerPx }
                }
            }
        }
    }

    // ================= 各 mode 的属性动画（全部落在允许白名单内）=================

    // 冲击缩放：scale 1.4→1.0 + opacity 0→1，Ease.OutBack，≤280ms
    ParallelAnimation {
        id: impactAnim
        NumberAnimation { target: label; property: "scale"; from: 1.4; to: 1.0; duration: Math.min(root.duration, SgsTheme.anim.impact); easing.type: Easing.OutBack }
        NumberAnimation { target: label; property: "opacity"; from: 0.0; to: 1.0; duration: Math.min(root.duration, SgsTheme.anim.impact); easing.type: Easing.OutQuad }
    }

    // 斜掠入场：x + rotation 两段线性（不用 PathAnimation）
    ParallelAnimation {
        id: slideAnim
        NumberAnimation { target: shift; property: "x"; from: Math.max(1.0, root.implicitWidth * 0.5); to: 0.0; duration: root.duration; easing.type: Easing.Linear }
        NumberAnimation { target: label; property: "rotation"; from: -12; to: 0; duration: root.duration; easing.type: Easing.Linear }
        NumberAnimation { target: label; property: "opacity"; from: 0.0; to: 1.0; duration: Math.max(1, root.duration * 0.4); easing.type: Easing.OutQuad }
    }

    // 上浮：y 偏移上移 + 淡出（用 Translate.y，绝不动 anchors 决定的位置）
    ParallelAnimation {
        id: floatUpAnim
        NumberAnimation { target: shift; property: "y"; from: 0.0; to: -SgsTheme.dp(28); duration: root.duration; easing.type: Easing.OutCubic }
        NumberAnimation { target: label; property: "opacity"; from: 1.0; to: 0.0; duration: root.duration; easing.type: Easing.InQuad }
    }

    // 逐字错位入场：一条动画驱动 waveProgress，各段透明度/偏移按相位错开
    NumberAnimation {
        id: waveAnim
        target: root
        property: "waveProgress"
        from: 0.0
        to: 1.0
        duration: root.duration
        easing.type: Easing.OutQuad
    }

    // 翻牌：绕 Y 轴 0→180°（Qt Quick 2 的 Item 没有 rotation.y，用 Rotation 变换等价实现）
    SequentialAnimation {
        id: flipAnim
        NumberAnimation { target: flipY; property: "angle"; from: 0; to: 180; duration: SgsTheme.anim.judgeFlip; easing.type: Easing.OutBack }
        NumberAnimation { target: label; property: "opacity"; from: 1.0; to: 0.0; duration: Math.max(1, root.duration / 3); easing.type: Easing.InQuad }
    }

    // 呼吸高亮：2 层矩形 opacity 0.15↔0.35，2 次后停（不常驻）
    SequentialAnimation {
        id: glowAnim
        loops: 2
        NumberAnimation { target: glowOuter; property: "opacity"; from: 0.15; to: 0.35; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        NumberAnimation { target: glowInner; property: "opacity"; from: 0.15; to: 0.35; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        NumberAnimation { target: glowOuter; property: "opacity"; from: 0.35; to: 0.15; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        NumberAnimation { target: glowInner; property: "opacity"; from: 0.35; to: 0.15; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
    }

    // 覆盖罩：opacity 0→0.45→0（银 / 金 / 朱砂）
    SequentialAnimation {
        id: veilAnim
        NumberAnimation { target: veil; property: "opacity"; from: 0.0; to: 0.45; duration: Math.max(1, root.duration / 2); easing.type: Easing.OutQuad }
        NumberAnimation { target: veil; property: "opacity"; from: 0.45; to: 0.0; duration: Math.max(1, root.duration / 2); easing.type: Easing.InQuad }
    }

    // 冲击波动画（单 Item，无 FBO）
    SequentialAnimation {
        id: waveShock
        ParallelAnimation {
            NumberAnimation { target: shockwave; property: "scale"; from: 0.0; to: 2.2; duration: root.duration; easing.type: Easing.OutQuad }
            NumberAnimation { target: shockwave; property: "opacity"; from: 0.9; to: 0.0; duration: root.duration; easing.type: Easing.OutQuad }
        }
    }

    function _reset() {
        label.opacity = 0.0;
        label.scale = 1.0;
        label.rotation = 0;
        shift.x = 0.0;
        shift.y = 0.0;
        flipY.angle = 0;
        veil.opacity = 0.0;
        glowOuter.opacity = 0.15;
        glowInner.opacity = 0.15;
        shockwave.opacity = 0.0;
        shockwave.scale = 0.0;
        waveProgress = 0.0;
    }

    function play() {
        if (SgsTheme.reduceMotion) {
            // 3.7.3 ②：直接跳终态，只保留文字与颜色
            _reset();
            label.opacity = 1.0;
            waveProgress = 1.0;
            return;
        }
        stop();
        _reset();

        switch (root.mode) {
            case "slide":
                slideAnim.restart();
                break;
            case "floatUp":
                label.opacity = 1.0;
                floatUpAnim.restart();
                break;
            case "wave":
                waveAnim.restart();
                break;
            case "flip":
                label.opacity = 1.0;
                flipAnim.restart();
                break;
            case "glowBreath":
                // 呼吸高亮是"持续可读"的强调，文字常态可见
                label.opacity = 1.0;
                glowAnim.restart();
                break;
            case "overlay":
                label.opacity = 1.0;
                veilAnim.restart();
                break;
            default:
                impactAnim.restart();
                break;
        }
        if (root.showShockwave) waveShock.restart();
    }

    function stop() {
        impactAnim.stop();
        slideAnim.stop();
        floatUpAnim.stop();
        waveAnim.stop();
        flipAnim.stop();
        glowAnim.stop();
        veilAnim.stop();
        waveShock.stop();
    }
}
