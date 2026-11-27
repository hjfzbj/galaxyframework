// qml/panels/RoomTitleBar.qml —— 房间等待页窄标题栏（与大厅 SgsTitleBar 同构，2026-11-16 定稿）
//
// ★2026-11-16 用户定稿（推翻 2026-11-15 的「房名信息条 + 唯一离开按钮」形态）：
//   ① 左侧改回**公告滚动横幅**（与身份局大厅同款 SgsMarqueeBar，flat 无边框）：
//      房间信息全部落在右栏只读信息卡，标题栏不再承载房名/房号/房主/状态。
//   ② 右侧 = 「设置」图标 + 「返回」按钮，整条与大厅标题栏**同构、同功能**：
//      设置 = 打开设置子页（与大厅同一落点 AppUi.openSubPage(settings)，
//      是真实导航动作，不再是旧版"齿轮闪配置卡"假入口）。
//   ③ ★与大厅返回按钮的功能区分（用户点名要求消除歧义）：
//        · 大厅 `SgsTitleBar` 的返回 = **home 图标**，语义是绝对的「回首页」；
//        · 本页的返回 = **back 图标**（★#190 第五轮：菜单栏纯图标，凌驾红线②
//          「破坏性动作必须可见文字」在菜单栏的形态），语义是相对的「回前一页面」
//          （房间页的前一页面恒为模式大厅，离房后由 route.js 的 inRoom 退位自然
//          回落，不在这里硬跳页）；hover 文字提示「返回（离开房间）」承担说明。
//      房间页**不出现 home 图标**（home 全客户端唯一语义 = 回首页，2026-11-15
//      红线①）。
//   ④ 「返回」是本页**唯一**离房入口（红线④），底部条不设第二处；实现走
//      requestLeave()（等待房直接离房，对局中二次确认判逃跑）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    property real viewportH: Layout.BASE_H
    property string marqueeText: ""
    property bool   marqueeUnread: false
    // 横幅通知参数（服务端 0x1023 推送可覆盖；0 = 用主题缺省）
    property int    marqueeSeq: 0
    property int    marqueeRepeat: 0
    property int    marqueeSpeed: 0

    signal settingsClicked()
    signal backRequested()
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

    // ---- 右侧：设置图标 + 返回图标（★#190 菜单栏纯图标 + hover 文字提示）----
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
        // ★「返回」= 回前一页面（模式大厅）；与大厅 home 图标（回首页）语义区分
        //   （红线①）。★#190 第五轮定稿：菜单栏纯图标，语义由 hover 文字提示
        //   「返回（离开房间）」传达；离房是本页唯一入口（红线④）。
        GiltIconButton {
            size: root.btnSize
            iconId: "back"
            text: "返回（离开房间）"
            onClicked: root.backRequested()
        }
    }

    // ---- 左侧：滚动横幅（无边框，右界贴按钮组左侧；与大厅 SgsTitleBar 同款）----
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
