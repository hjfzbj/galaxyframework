// qml/fx/FxFloatSlot.qml —— 通用"座位上方飘字"槽位（UI 方案书 3.7.1 / 10.3.4）
//
// ★为什么单独成文件：第 10 章有 5 类事件都要在座位上方飘字（伤害/回复/体力/标记/判定），
//   若每个组件各自内联一份 FontFx + 定位逻辑，会出现 5 份几何口径（实测最容易不一致）。
//   本组件只做「锚点 + FontFx.play()」，字效参数全部由调用方给。
// ★并发纪律（10.3.4 C）：调用方持有固定 4 个槽位轮转，本组件不自己建实例。
// ★零位图、零 Glow/Blur/ShaderEffect：全部落在 FontFx 的属性动画白名单内。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    // 锚点（父坐标系中心点）
    property real anchorX: 0
    property real anchorY: 0
    // 在锚点基础上的纵向偏移（默认上移一点，避免压住座位血条）
    property real liftY: SgsTheme.dp(10)

    property string text: ""
    property string colorScheme: "gold"
    property string mode: "floatUp"
    property string fontStyle: "title"
    property int duration: 420

    // ★根 Item 必须有**真实尺寸**：`FontFx` 的 implicitWidth/Height 不会撑开父项，
    //   若这里写死 1×1，子项只是「恰好没被裁切」才勉强可见 —— 上层一旦加 clip
    //   （或换成 Flickable/ListView 宿主）整组飘字会静默消失，且不报任何 QML 错误。
    //   实测教训：1×1 时锚点在屏幕内、日志全绿，画面却看不见。
    width: fx.implicitWidth
    height: fx.implicitHeight
    x: Math.round(anchorX - width / 2)
    y: Math.round(anchorY - liftY - height / 2)

    function play() {
        fx.text = root.text;
        fx.colorScheme = root.colorScheme;
        fx.mode = root.mode;
        fx.duration = root.duration;
        fx.fontStyle = root.fontStyle;
        fx.play();
    }

    function stop() { fx.stop(); }

    FontFx {
        id: fx
        anchors.centerIn: parent
        fontStyle: root.fontStyle
    }
}
