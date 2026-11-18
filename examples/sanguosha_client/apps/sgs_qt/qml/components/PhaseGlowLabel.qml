// qml/components/PhaseGlowLabel.qml —— 他人座位阶段文字（UI 方案书 3.2 F-30 / 3.7.4 B，零位图）
//
// ★合规实现：Text.style: Outline 双层描边 + 2 层半透明金矩形 opacity 呼吸 +
//   阶段切换时一次 240ms 冲击缩放。**不常驻循环**（3.7.4 B 末条）：
//   呼吸只在 stageId 变化的 600ms 内播 2 次，之后停止，省性能。
// ★零 Glow / DropShadow / Blur / ShaderEffect；语义色全部 SgsTheme.fx.*。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string text: ""
    property int stageId: -1          // 阶段值变化即触发一次入场
    property bool myTurn: false
    property int pixelSize: SgsTheme.font.calligraphy

    implicitWidth: label.implicitWidth + SgsTheme.size("gapMd") * 2
    implicitHeight: label.implicitHeight + SgsTheme.size("gapSm") * 2

    // 2 层半透明金矩形（替代 Glow；不建 FBO）
    Rectangle {
        id: glowTop
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.fx.gold
        opacity: 0.15
    }
    Rectangle {
        anchors.fill: parent
        anchors.margins: -SgsTheme.size("gapXs")
        radius: SgsTheme.radius.sm
        color: SgsTheme.fx.gold
        opacity: 0.15
    }

    // 双层描边（3.2「fx.gold 外 / 暗棕内」）：
    //   外层 = 字号大 2px 的 Text，填充透明、只留 fx.gold 的 Outline → 形成金色外圈；
    //   内层 = 正常字号、暗棕 Outline。两层都只是 Text.Outline，零 Glow/Shader。
    Text {
        anchors.centerIn: parent
        text: root.text
        color: "transparent"
        font.pixelSize: root.pixelSize + 2
        font.bold: true
        font.letterSpacing: 1
        style: Text.Outline
        styleColor: SgsTheme.fx.gold
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: root.text
        // ★8.2.4C：非当前应答座位是**暗态** —— 文字转 `text.dim`（原来只停了呼吸，
        //   字仍是 goldBright，8 个座位的阶段文字一样亮，看不出「轮到谁」）。
        color: root.myTurn ? SgsTheme.fx.gold : SgsTheme.color.textDim
        font.pixelSize: root.pixelSize
        font.bold: true
        font.letterSpacing: 1
        style: Text.Outline
        styleColor: SgsTheme.color.inkMain
    }

    // 阶段切换入场：一次 240ms 冲击缩放（不常驻）
    SequentialAnimation {
        id: enterAnim
        running: false
        NumberAnimation { target: root; property: "scale"; from: 1.0; to: 1.06; duration: SgsTheme.anim.turn / 2; easing.type: Easing.OutQuad }
        NumberAnimation { target: root; property: "scale"; from: 1.06; to: 1.0; duration: SgsTheme.anim.turn / 2; easing.type: Easing.InOutQuad }
    }

    // 呼吸 2 次后停止（★有限次数，不用 Animation.Infinite）
    SequentialAnimation {
        id: breathAnim
        running: false
        loops: 2
        NumberAnimation {
            target: glowTop
            property: "opacity"
            from: 0.15
            to: 0.35
            duration: SgsTheme.anim.turn
            easing.type: Easing.InOutQuad
        }
        NumberAnimation {
            target: glowTop
            property: "opacity"
            from: 0.35
            to: 0.15
            duration: SgsTheme.anim.turn
            easing.type: Easing.InOutQuad
        }
    }

    onStageIdChanged: {
        if (SgsTheme.reduceMotion) {
            scale = 1.0;
            glowTop.opacity = 0.15;
            return;
        }
        enterAnim.restart();
        if (root.myTurn) breathAnim.restart();
    }
}
