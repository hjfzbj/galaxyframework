// qml/controls/SgsMarqueeBar.qml —— 滚动公告横幅（UI 方案书 4.5.3 A / 6.1.1，2026-11-13 重做）
//
// ★用户实测修订：旧版在页面底部 + 右端一枚红色背景「公告」印章，既压状态栏又不符合
//   游戏行业观感。改为**顶部细长条**：左侧小喇叭图标 + 金色「公告」二字（无底色）
//   + 一道竖分隔线，右侧为滚动正文；0x1022 推送只用一个小朱砂圆点提示，不再做印章。
// ★首页（宽版）与大厅窄标题栏（紧凑版）共用本组件，保证两处口径一致。
// ★2026-11-13 第二轮用户实测：大厅里横幅**不该有外边框**（像一个输入框似的，破坏标题栏整体感）。
//   新增 `flat` 开关：为真时不画底板与外框，只留喇叭 + 「公告」+ 滚动正文，直接贴在标题栏上。
// ★2026-11-13 第二轮复核修正：正文动画改为「左端停留 1.2s → 向左滚出 → 循环」，
//   旧版首帧正文在可视区之外，进页面先看到一条空横幅（详见 marqueeAnim 注释）。
// ★零位图：喇叭用 Shape 自绘；几何全部走 SgsTheme.size / Layout 公式。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0
import "../js/layout.js" as Layout

Item {
    id: root

    property string text: ""
    property bool   unread: false
    property bool   compact: false
    // 无底板 / 无外框（大厅窄标题栏用，见上）
    property bool   flat: false
    property real   barHeight: Layout.marqueeH
    signal clicked()

    implicitHeight: root.barHeight
    implicitWidth: Layout.marqueeW(Layout.BASE_W)

    readonly property real labelW: SgsTheme.size("gapXl") * (root.compact ? 3.0 : 3.6)

    // 文案变化时纠偏：装得下 → 停动画、钉回左端（动画写过的 x 已经把绑定打断，
    // 不钉会出现「短公告停在上一条滚到的半空中」）；装不下 → 由 running 绑定自动起滚。
    function syncMarquee() {
        if (!scrollArea.needScroll) {
            marqueeAnim.stop();
            marqueeTxt.x = SgsTheme.size("gapSm");
        }
    }

    Rectangle {
        id: bg
        anchors.fill: parent
        visible: !root.flat
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        opacity: 0.82
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim
        clip: true
    }

    // 左侧标签区：喇叭 + 「公告」+ 竖分隔线（无红色底色）
    Item {
        id: tag
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: root.labelW

        Shape {
            anchors.left: parent.left
            anchors.leftMargin: SgsTheme.size("gapSm")
            anchors.verticalCenter: parent.verticalCenter
            width: SgsTheme.size("gapMd")
            height: SgsTheme.size("gapMd")
            ShapePath {
                strokeWidth: 0
                fillColor: SgsTheme.color.goldBright
                startX: 0; startY: SgsTheme.size("gapMd") * 0.36
                PathLine { x: SgsTheme.size("gapMd") * 0.30; y: SgsTheme.size("gapMd") * 0.36 }
                PathLine { x: SgsTheme.size("gapMd") * 0.62; y: SgsTheme.size("gapMd") * 0.14 }
                PathLine { x: SgsTheme.size("gapMd") * 0.62; y: SgsTheme.size("gapMd") * 0.86 }
                PathLine { x: SgsTheme.size("gapMd") * 0.30; y: SgsTheme.size("gapMd") * 0.64 }
                PathLine { x: 0; y: SgsTheme.size("gapMd") * 0.64 }
            }
            ShapePath {
                strokeWidth: Math.max(1, SgsTheme.dp(1))
                strokeColor: SgsTheme.color.goldBright
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                startX: SgsTheme.size("gapMd") * 0.76; startY: SgsTheme.size("gapMd") * 0.32
                PathAngleArc {
                    centerX: SgsTheme.size("gapMd") * 0.62
                    centerY: SgsTheme.size("gapMd") * 0.50
                    radiusX: SgsTheme.size("gapMd") * 0.16
                    radiusY: SgsTheme.size("gapMd") * 0.16
                    startAngle: -90
                    sweepAngle: 180
                }
            }
        }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: SgsTheme.size("gapMd") + SgsTheme.size("gapSm")
            anchors.verticalCenter: parent.verticalCenter
            text: "公告"
            color: SgsTheme.color.gold
            font.pixelSize: root.compact ? SgsTheme.font.caption : SgsTheme.font.body
        }

        // 0x1022 未读小红点（不是印章，不占布局）
        Rectangle {
            visible: root.unread
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: SgsTheme.size("gapXs")
            width: SgsTheme.size("gapSm")
            height: width
            radius: width * 0.5
            color: SgsTheme.color.semanticDanger
        }

        Rectangle {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            height: parent.height * 0.56
            color: SgsTheme.color.goldDim
        }
    }

    // 右侧滚动正文
    Item {
        id: scrollArea
        anchors.left: tag.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        clip: true

        // 可视宽度（两端各留 gapSm）：决定「装得下就静止、装不下才滚」
        readonly property real availW: width - SgsTheme.size("gapSm") * 2
        readonly property bool needScroll: marqueeTxt.implicitWidth > availW

        Text {
            id: marqueeTxt
            anchors.verticalCenter: parent.verticalCenter
            x: SgsTheme.size("gapSm")
            text: root.text.length > 0 ? root.text : "欢迎来到三国杀"
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.caption
            onTextChanged: root.syncMarquee()
            onImplicitWidthChanged: root.syncMarquee()
        }

        // ★2026-11-13 第二轮修正：旧版 `from: scrollArea.width` + 无限循环，导致**首帧正文
        //   完全在可视区右侧之外**——用户进首页 / 大厅时先看到一条只有「公告 |」的空条，
        //   要等文字滚进来才有内容（截图复核 17 张里两处横幅全是空的）。
        //   改为「先在左端停 1.2s → 再向左滚出 → 循环复位」，首帧就有正文。
        // ★同时补一条边界：**正文装得下就静止不滚**。否则「欢迎来到三国杀」这种短句
        //   2 秒后滚出左边，要空等一个完整周期才回来（1280 下 ≈30s 的空条）。
        SequentialAnimation {
            id: marqueeAnim
            running: !SgsTheme.reduceMotion && scrollArea.needScroll
            loops: Animation.Infinite

            PauseAnimation { duration: 1200 }
            NumberAnimation {
                target: marqueeTxt
                property: "x"
                from: SgsTheme.size("gapSm")
                to: -marqueeTxt.implicitWidth
                duration: Math.max(1000, (scrollArea.width + marqueeTxt.implicitWidth)
                                   / Math.max(1, SgsTheme.anim.marqueeSpeed) * 1000)
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
