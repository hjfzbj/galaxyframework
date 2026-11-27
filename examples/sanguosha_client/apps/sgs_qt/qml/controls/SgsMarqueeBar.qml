// qml/controls/SgsMarqueeBar.qml —— 顶部公告横幅（UI 方案书 4.5.3 A / 6.1.1）
//
// ★2026-11-23 第三次行为重做（用户实测修订）：
//   ① **从右向左进入**：每轮正文先放在可视区右缘之外，再匀速向左走完全程
//      （行程 = 可视宽 + 正文宽 + 一个小间距），不会"一上来全部显示再移动"；
//   ② 有横幅就滚：正文长短只影响单轮时长（按速度算），不影响是否滚动；
//   ③ 滚满 `repeatCount` 轮后整条收起（`visible=false`、高度归零），版面回到
//      「没有公告栏」的状态；另设 `maxShowMs` 总时长上限兜底；
//   ④ `text` 为空不显示、不占位、不兜底；
//   ⑤ `seq` 为服务端推送序号：同一段文字重复下发时也要重新开始一轮通知。
//   ★横幅内容只来自**服务端主动推送**（0x1023）；首页「公告」按钮/公告页仍是
//     客户端主动拉取（0x1020），两者不是同一机制，不得互相替代。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0
import "../js/layout.js" as Layout

Item {
    id: root

    property string text: ""
    property bool   unread: false
    property bool   compact: false
    // 无底板 / 无外框（大厅窄标题栏用）
    property bool   flat: false
    property real   barHeight: Layout.marqueeH
    // 推送序号：变化即视为一次新通知（即使文本相同）
    property int    seq: 0
    // 有限通知配置：滚动轮数 / 速度 / 总时长上限（服务端推送可覆盖）
    property int    repeatCount: SgsTheme.announce.bannerRepeat
    property int    speedPxS: SgsTheme.anim.marqueeSpeed
    property int    maxShowMs: SgsTheme.announce.bannerMaxMs

    signal clicked()
    signal finished()

    implicitHeight: root.dismissed || root.text.length === 0 ? 0 : root.barHeight
    implicitWidth: Layout.marqueeW(Layout.BASE_W)
    visible: !root.dismissed && root.text.length > 0
    clip: true

    // 本轮通知是否已结束（结束后整条横幅消失，不占视觉空间）
    property bool dismissed: false
    property bool _ready: false
    property int  _passes: 0

    readonly property real labelW: SgsTheme.size("gapXl") * (root.compact ? 3.0 : 3.6)

    // 正文变化 / 新推送序号 = 新公告：重置计数并重新开始通知
    //   ★构造期 text 首次赋值时子项尚未创建，必须等 Component.onCompleted 再启动
    onTextChanged: if (root._ready) root.restart()
    onSeqChanged: if (root._ready) root.restart()
    Component.onCompleted: { root._ready = true; root.restart() }

    function restart() {
        _passes = 0;
        dismissed = false;
        scrollAnim.stop();
        retryTimer.stop();
        dwellTimer.stop();
        maxTimer.stop();
        marqueeTxt.x = scrollArea.width;
        if (root.text.length === 0) return;
        if (root.maxShowMs > 0) maxTimer.start();
        beginPass();
    }

    function beginPass() {
        if (root.dismissed || root.text.length === 0) return;
        // ★构造/首帧几何为 0（甚至负）时不能起跑：否则动画时长被最短值截断，
        //   一次轮次被瞬间消耗（实测横幅提前消失）。此处等待布局就绪且**不消耗**轮次。
        if (scrollArea.width <= 0) {
            retryTimer.start();
            return;
        }
        if (SgsTheme.reduceMotion) {
            // 无障碍：不位移，静止显示 `dwellMs` 后按轮次推进
            marqueeTxt.x = SgsTheme.size("gapSm");
            dwellTimer.start();
            return;
        }
        // ★从右缘之外进入：起始 x = 可视宽（整段文字都在右侧看不见），
        //   终点 = 完整移出左缘。行程 = 可视宽 + 正文宽 + 入口间距。
        marqueeTxt.x = scrollArea.width;
        scrollAnim.from = scrollArea.width;
        scrollAnim.to = -(marqueeTxt.implicitWidth + SgsTheme.size("gapSm"));
        scrollAnim.duration = Math.max(
            1200,
            (scrollArea.width + marqueeTxt.implicitWidth + SgsTheme.size("gapSm"))
            / Math.max(1, root.speedPxS) * 1000);
        scrollAnim.restart();
    }

    // 一轮结束：计数 +1，未达次数则再起一轮，否则收起
    function endPass() {
        _passes += 1;
        if (_passes >= Math.max(1, root.repeatCount)) {
            dismiss();
            return;
        }
        beginPass();
    }

    function dismiss() {
        if (root.dismissed) return;
        scrollAnim.stop();
        retryTimer.stop();
        dwellTimer.stop();
        maxTimer.stop();
        root.dismissed = true;
        root.finished();
    }

    Timer {
        id: maxTimer
        interval: Math.max(1000, root.maxShowMs)
        repeat: false
        onTriggered: root.dismiss()
    }

    // 布局未就绪（宽度 ≤ 0）时的重试：反复探测但不消耗轮次
    Timer {
        id: retryTimer
        interval: 60
        repeat: false
        onTriggered: root.beginPass()
    }

    // reduceMotion 时的每轮停留（不位移）
    Timer {
        id: dwellTimer
        interval: Math.max(300, SgsTheme.announce.bannerDwellMs)
        repeat: false
        onTriggered: root.endPass()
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

    // 右侧正文区
    Item {
        id: scrollArea
        anchors.left: tag.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        clip: true

        Text {
            id: marqueeTxt
            anchors.verticalCenter: parent.verticalCenter
            // 首帧必须落在可视区之外（右侧），避免"一上来全部显示"
            x: scrollArea.width
            text: root.text
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.caption
            onImplicitWidthChanged: {
                // 首帧正文宽度尚未算好时重起一轮；滚动中途不再打断
                if (root._ready && root.text.length > 0
                        && root._passes === 0 && !scrollAnim.running)
                    root.restart();
            }
        }

        // 每轮：从右缘外进入 → 完整移出左缘；结束后由 endPass() 决定再来一轮还是收起
        NumberAnimation {
            id: scrollAnim
            target: marqueeTxt
            property: "x"
            from: scrollArea.width
            to: -(marqueeTxt.implicitWidth + SgsTheme.size("gapSm"))
            duration: Math.max(1200, (scrollArea.width + marqueeTxt.implicitWidth
                                      + SgsTheme.size("gapSm"))
                               / Math.max(1, root.speedPxS) * 1000)
            onFinished: root.endPass()
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
