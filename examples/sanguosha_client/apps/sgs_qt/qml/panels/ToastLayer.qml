// qml/panels/ToastLayer.qml —— 全局 Toast 层（UI 方案书 4.5：挂 main.qml 根部，页面切换不销毁）
//
// ★层级：z=40（4.5.5 层级表）。★不铺满全屏 MouseArea —— 空区域不得吃掉点击，
//   否则页面上的按钮会被一层透明 Toast 挡住（这是 S9 起就踩过的坑）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import Sgs.Core 1.0
import "../controls"
import "../js/audio_map.js" as AudioMap

Item {
    id: layer

    property int holdMs: 2200
    // ★显示位（唯一状态源）：原实现只把 y 绑成 -height 且从未改回，Toast 永远停在
    //   窗口上方之外——除了一闪而过的 opacity，用户根本看不到任何错误提示。
    property bool shown: false

    // 顶部悬浮：y 从 -h 落到 margin，纯属性动画（3.7.4 性能红线，零位图）
    GiltFrame {
        id: box

        anchors.horizontalCenter: parent.horizontalCenter
        y: layer.shown ? SgsTheme.size("gapLg") : -height - SgsTheme.size("gapSm")
        width: Math.min(layer.width * 0.6, SgsTheme.size("tooltipMaxWidth") * 1.6)
        height: label.implicitHeight + SgsTheme.size("gapLg") * 2
        opacity: layer.shown ? 1.0 : 0.0
        fillColor: SgsTheme.color.bgPanel
        clipContent: true

        Behavior on y {
            enabled: !SgsTheme.reduceMotion
            NumberAnimation { duration: SgsTheme.anim.toastIn; easing.type: Easing.OutQuad }
        }
        Behavior on opacity {
            enabled: !SgsTheme.reduceMotion
            NumberAnimation { duration: SgsTheme.anim.toastIn }
        }

        Text {
            id: label
            anchors.centerIn: parent
            width: parent.width - SgsTheme.size("gapXl")
            text: AppUi.toastText
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.body
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }
    }

    Timer {
        id: hideTimer
        interval: layer.holdMs
        onTriggered: layer.shown = false
    }

    Connections {
        target: AppUi
        function onToastRequested(text) {
            if (!text) return;
            layer.shown = true;
            hideTimer.restart();
            // ★10.5 B10：Toast / 系统告警音（audio_map.js 唯一出处，本文件零 id 字面量）
            var a = AudioMap.uiSfx("warning");
            if (a) SgsAudio.play(a.id, a.group);
        }
    }
}
