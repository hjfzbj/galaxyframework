// qml/panels/SgsTitleBar.qml —— 大厅窄标题栏（UI 方案书 4.5.3 B，2026-11-13 新）
//
// ★用户定稿：大厅顶部不必与首页共用 TopBar；改为**很窄很小的一条**：
//   左侧滚动公告横幅，右侧「设置」+「返回首页」（注意是回首页，不是退出登录）。
// ★2026-11-13 第二轮用户实测修订（三条）：
//   ① 高度还要再矮一点 → Layout.titleBarH 由 0.05H 收到 0.042H（26–34dp）；
//   ② 横幅太窄、右端空太多 → 横幅右界改为贴着按钮组左侧、只留 gapMd，
//      不再用 0.56·W 的比例上限；
//   ③ 横幅不画外边框（SgsMarqueeBar.flat = true），直接贴在标题栏上；
//      右侧两枚按钮**不用文字**，改自绘图标（settings / home），保留可访问性名称。
// ★与 TopBar 的区别：不含个人中心卡、不含功能图标组、不含页面大标题。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    property string marqueeText: ""
    property bool   marqueeUnread: false
    // 横幅通知参数（服务端 0x1023 推送可覆盖；0 = 用主题缺省）
    property int    marqueeSeq: 0
    property int    marqueeRepeat: 0
    property int    marqueeSpeed: 0
    property real   viewportH: Layout.BASE_H
    signal settingsClicked()
    signal homeClicked()
    signal marqueeClicked()

    height: Layout.titleBarH(root.viewportH)

    // ★全站菜单栏图标按钮统一尺寸（2026-11-22）
    readonly property real btnSize: SgsTheme.size("iconBtn")

    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.bgBase2
        opacity: 0.90
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        color: SgsTheme.color.goldDim
    }

    // ---- 右侧：两枚图标按钮（设置 / 返回首页）----
    Row {
        id: btnRow
        anchors.right: parent.right
        anchors.rightMargin: Layout.padX
        anchors.verticalCenter: parent.verticalCenter
        spacing: SgsTheme.size("gapSm")

        GiltIconButton {
            size: root.btnSize
            iconId: "settings"
            text: "设置"
            onClicked: root.settingsClicked()
        }
        GiltIconButton {
            size: root.btnSize
            iconId: "home"
            text: "返回首页"
            onClicked: root.homeClicked()
        }
    }

    // ---- 左侧：滚动横幅（无边框，右界贴按钮组左侧）----
    SgsMarqueeBar {
        id: marquee
        anchors.left: parent.left
        anchors.leftMargin: Layout.padX
        anchors.right: btnRow.left
        anchors.rightMargin: SgsTheme.size("gapMd")
        anchors.verticalCenter: parent.verticalCenter
        height: Math.min(Layout.marqueeH, root.height - SgsTheme.size("gapXs") * 2)
        compact: true
        flat: true
        text: root.marqueeText
        seq: root.marqueeSeq
        repeatCount: root.marqueeRepeat > 0 ? root.marqueeRepeat : SgsTheme.announce.bannerRepeat
        speedPxS: root.marqueeSpeed > 0 ? root.marqueeSpeed : SgsTheme.anim.marqueeSpeed
        unread: root.marqueeUnread
        onClicked: root.marqueeClicked()
    }
}
