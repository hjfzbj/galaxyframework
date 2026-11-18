// qml/components/SeatTimerBar.qml —— 他人座位倒计时条（UI 方案书 3.2 F-31 / 8.2.4，零位图）
//
// 轨道 bg.control；滑块 action.primary.from→to 线性渐变；
// 高 = clamp(round(0.035·hostHeight), 5, 7) dp；剩余 <25% 转 danger；
// ★达标态（askState 权威值可用）显示「N s」剩余秒数，临时降级态（只有参考计时）不显秒数。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    property int totalMs: 0
    property int remainingMs: 0
    // true = timeout_ms 来自服务端 askState（权威）；false = 用 askTimeMsDefault 参考计时
    property bool authoritative: false
    // ★8.2.4 C 表：非当前应答座位 / 断线重连窗口显「静态暗金轨道」，
    //   不收缩、不闪、不显秒数。dimmed=true 时 totalMs 一律按 0 处理（静态满条）。
    property bool dimmed: false
    property real hostHeight: 1080

    readonly property real barHeight: Math.max(5, Math.min(7, Math.round(0.035 * hostHeight)))
    // C-04 / C-06 都未补时时无总时长可言 → 静态满条（3.2「静态满条」），
    // 不能显示空条，否则会被误读成"时间已耗尽"。
    readonly property real ratio: totalMs > 0
                                   ? (dimmed ? 1.0
                                             : Math.max(0.0, Math.min(1.0, remainingMs / totalMs)))
                                   : 1.0
    readonly property int remainingSeconds: Math.max(0, Math.ceil(remainingMs / 1000.0))
    readonly property bool urgent: !dimmed && ratio < 0.25
    // ★达标态才显秒数。秒数由 SeatUnit 画在**阶段文字同一行**（0.025–0.09H）内，
    //   不再挂在本条下方：条区总高恒为 0.125H（0.025 呼吸 + 0.065 文字 + 0.035 条），
    //   在原条高之外再加一行字会把条顶出条区、压到底部信息带上（实测溢出 12dp）。
    readonly property bool showSeconds: authoritative && !dimmed

    implicitWidth: SgsTheme.size("seatW")
    implicitHeight: barHeight

    Rectangle {
        id: track
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: root.barHeight
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgControl
    }

    Rectangle {
        id: fill
        anchors.left: track.left
        anchors.top: track.top
        anchors.bottom: track.bottom
        width: Math.max(0, track.width * root.ratio)
        radius: track.radius
        visible: width > 0

        opacity: root.dimmed ? 0.35 : 1.0
        color: root.dimmed ? SgsTheme.color.goldDim : SgsTheme.color.bgControl

        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: root.urgent ? SgsTheme.color.danger : SgsTheme.color.actionPrimaryFrom }
            GradientStop { position: 1.0; color: root.urgent ? SgsTheme.color.cinnabarLight : SgsTheme.color.actionPrimaryTo }
        }
    }

    // ★8.2.4 ③「右端自绘三角游标」：原实现只有 track + fill 两条矩形，右端没有游标，
    //   「静态满条 + 三角游标在右端」这条降级态判据（V8-44 ③）无从成立。
    //   纯 Shape 三角，零位图、零 Glow。
    Shape {
        id: cursor
        width: Math.max(4, Math.round(root.barHeight * 0.9))
        height: root.barHeight + 2
        x: Math.max(0, fill.width - width * 0.5)
        y: -1
        visible: fill.width > 0
        ShapePath {
            fillColor: root.dimmed ? SgsTheme.color.goldDim
                                   : (root.urgent ? SgsTheme.color.cinnabarLight
                                                  : SgsTheme.color.actionPrimaryTo)
            strokeColor: SgsTheme.color.goldDim
            strokeWidth: 1
            startX: 0
            startY: 0
            PathLine { x: cursor.width; y: cursor.height * 0.5 }
            PathLine { x: 0; y: cursor.height }
            PathLine { x: 0; y: 0 }
        }
    }
}
