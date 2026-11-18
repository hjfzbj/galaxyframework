// qml/controls/GiltButton.qml —— 立体主按钮（UI 方案书 3.8.5 / 3.8.8，零位图）
//
// ★主操作一律 action.primary（朱砂→古铜金渐变），semantic.success 绿**不得**用于主按钮。
// ★按下不缩图标、命中区恒定（8.8.2 / V8-34）：本组件不对 scale 做按下动画。
// ★禁用降饱和至 semantic.disabled，不给"点了没反应"的假入口。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import "../js/audio_map.js" as AudioMap

Item {
    id: root

    property string text: ""
    property bool primary: true
    property bool danger: false
    // ★不自定义 enabled：直接用 Item 自带的 enabled（避免同名属性遮蔽父类）
    property int pixelSize: SgsTheme.font.button
    property real horizontalPadding: SgsTheme.size("gapLg")

    // ★10.5 B1 / B6：任意按钮点击的统一音效点。语义键（click/confirm/cancel/end/…）
    //   由 audio_map.js 的 uiSfxMap 翻成音频 id；不填即 B1 的 sfx_ui_click。
    //   ★禁用态不发声（不给"点了没反应"再加一声响的错反馈）。
    property string sfxKind: "click"

    signal clicked()

    function playSfx() {
        if (!root.enabled) return;
        var a = AudioMap.uiSfx(root.sfxKind);
        if (a) SgsAudio.play(a.id, a.group);
    }

    implicitWidth: Math.max(SgsTheme.size("gapXl") * 3, label.implicitWidth + horizontalPadding * 2)
    implicitHeight: Math.max(SgsTheme.size("badgeSize") * 2, label.implicitHeight + SgsTheme.size("gapMd") * 1.5)
    opacity: enabled ? 1.0 : SgsTheme.alpha.disabled

    // ★2026-11-13：表单 Tab 焦点链（登录页 账号 → 密码 → 登录按钮 → 记住密码）。
    //   按钮本身可进 Tab 链，回车 / 空格等价于点击；焦点态给金虚线外框。
    activeFocusOnTab: true
    Keys.onReturnPressed: if (root.enabled) { root.playSfx(); root.clicked(); }
    Keys.onSpacePressed: if (root.enabled) { root.playSfx(); root.clicked(); }

    readonly property color _base: {
        if (root.danger) return SgsTheme.color.danger;
        if (root.primary) return SgsTheme.color.actionPrimaryFrom;
        return SgsTheme.color.actionSecondary;
    }
    // ★2026-11-13 用户实测：次按钮（primary:false，右下角「刷新 / 将池 / 快速加入」等）
    //   原来只有 10% 亮层，暗底上几乎看不出 hover。现在 hover 一并加亮描边，
    //   所有按钮（含次按钮 / 危险按钮）都有同一套可见的四态反馈。
    readonly property bool hovered: hover.containsMouse
    // ★2026-11-16 用户实测「按钮点击没有动感、不像按钮」：补**按下态**。
    //   V8-34 禁 scale 动画（命中区不得缩放），动感改走两条合规手段：
    //   ① 内容下沉 1dp（Translate 位移，命中区恒定）；② 按下瞬时压暗 12%。
    //   松手 80ms 回弹，是行业标准的"实体按压"反馈。
    readonly property bool pressed: hover.pressed && root.enabled
    readonly property color _edge: {
        if (!root.enabled) return SgsTheme.color.disabled;
        if (root.hovered) return SgsTheme.color.goldBright;
        if (root.danger) return SgsTheme.color.danger;
        if (root.primary) return SgsTheme.color.gold;
        return SgsTheme.color.goldDim;
    }

    Rectangle {
        id: body
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        border.width: Math.max(1, Math.round(root.hovered || root.activeFocus
                                             ? SgsTheme.size("borderThick")
                                             : SgsTheme.size("borderThin")))
        border.color: root._edge

        Behavior on border.color { ColorAnimation { duration: 120 } }

        gradient: Gradient {
            GradientStop { position: 0.0; color: root.primary && !root.danger ? SgsTheme.color.actionPrimaryFrom : root._base }
            GradientStop { position: 1.0; color: root.primary && !root.danger ? SgsTheme.color.actionPrimaryTo : root._base }
        }
    }

    // 顶部 1dp 高光（所有按钮都有，hover 加亮）
    Rectangle {
        anchors.left: body.left
        anchors.right: body.right
        anchors.top: body.top
        anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        height: 1
        color: SgsTheme.color.goldBright
        opacity: hover.hovered && root.enabled ? 0.60 : 0.28
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }

    // hover 明度 +16%（叠加半透明亮层，廉价且不改色值；次按钮也可见）
    Rectangle {
        anchors.fill: body
        radius: body.radius
        color: SgsTheme.color.goldBright
        opacity: (hover.hovered && root.enabled && !root.pressed) ? 0.16 : 0.0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }

    // 按下压暗（实体按压反馈；与 hover 亮层互斥，避免又亮又暗互相抵消）
    Rectangle {
        anchors.fill: body
        radius: body.radius
        color: SgsTheme.color.inkMain
        opacity: root.pressed ? 0.12 : 0.0
        Behavior on opacity { NumberAnimation { duration: 80 } }
    }

    // 底部内阴影（3.8.8「底部内阴影」）：单矩形 + 竖向渐变，不开 Glow/层
    Rectangle {
        anchors.left: body.left
        anchors.right: body.right
        anchors.bottom: body.bottom
        anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        height: Math.max(3, Math.round(body.height * 0.30))
        radius: body.radius
        color: "transparent"
        opacity: 0.22
        gradient: Gradient {
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 1.0; color: SgsTheme.color.inkMain }
        }
    }

    // 键盘焦点：外侧一圈金亮描边（与 3.8.6「选中行 2dp gold.bright」同口径）
    Rectangle {
        visible: root.activeFocus
        anchors.fill: parent
        anchors.margins: -SgsTheme.dp(3)
        radius: SgsTheme.radius.sm
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: root.text
        color: SgsTheme.color.textMain
        font.pixelSize: root.pixelSize
        font.bold: root.primary
        // 按下内容下沉 1dp（只动内容不动命中区，V8-34 合规）
        transform: Translate {
            y: root.pressed ? 1 : 0
            Behavior on y { NumberAnimation { duration: 80 } }
        }
    }

    MouseArea {
        id: hover
        anchors.fill: parent
        hoverEnabled: true
        enabled: root.enabled
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: { root.playSfx(); root.clicked(); }
    }
}
