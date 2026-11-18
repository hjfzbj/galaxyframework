// qml/controls/SgsSideAction.qml —— 首页右侧竖排「玉牌」功能按钮（UI 方案书 6.1.1，2026-11-13 新）
//
// ★用户定稿：取消顶部横排标题栏，所有功能按钮竖排贴右；大类入口（身份局）移到画面中央。
//   本组件是那一列按钮的唯一实现：暗棕玉牌 + 左侧朱砂竖签 + 自绘图标徽 + 文字 +
//   hover 时右缘金线流光。零位图、零写死像素，几何走 Layout.sideAction* 公式。
// ★只用状态/绑定改外观，不做 Behavior-on-binding 的几何动画（窗口 resize 会重放残影，
//   2026-11-12 SgsDrawer 实测教训）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/layout.js" as Layout

Item {
    id: root

    property string iconId: ""
    property string label: ""
    property string hint: ""
    signal clicked()

    // 由页面显式灌入视口尺寸：父 Column 的高由子项决定，不能反推（绑定环）。
    property real viewportW: Layout.BASE_W
    property real viewportH: Layout.BASE_H

    width: Layout.sideActionW(root.viewportW)
    height: Layout.sideActionH(root.viewportH)

    readonly property bool hovered: hit.containsMouse
    activeFocusOnTab: true
    Keys.onReturnPressed: root.clicked()
    Keys.onSpacePressed: root.clicked()
    Accessible.role: Accessible.Button
    Accessible.name: root.label

    Rectangle {
        id: plate
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.hovered || root.activeFocus ? SgsTheme.color.goldBright : SgsTheme.color.goldDim
    }

    // 左侧朱砂竖签：hover 时加宽（即时绑定，不做几何动画）
    Rectangle {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        width: root.hovered ? SgsTheme.size("gapSm") : SgsTheme.size("gapXs")
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.cinnabar
        opacity: root.hovered ? 1.0 : 0.72
    }

    // 右缘金色流光线（hover 显现）
    Rectangle {
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.rightMargin: SgsTheme.size("gapXs")
        width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        height: parent.height * 0.56
        color: SgsTheme.color.goldBright
        opacity: root.hovered ? 0.9 : 0.0
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: SgsTheme.size("gapMd")
        anchors.right: parent.right
        // 右内边距保持 gapSm：改成 gapMd 会把 1024 下的「最新活动与更新」也挤进省略号
        anchors.rightMargin: SgsTheme.size("gapSm")
        anchors.verticalCenter: parent.verticalCenter
        spacing: SgsTheme.size("gapSm")

        GiltIconButton {
            id: badge
            size: Math.round(parent.height * 0.72)
            iconId: root.iconId
            text: ""                 // tooltip 交给本组件的文字，避免遮住下一枚按钮
            // 只作图标展示：root 顶层 MouseArea 会吃掉全部点击与 hover，
            // 因此这里保持 enabled=true（否则图标会被降饱和变灰）。
        }

        Column {
            id: textCol
            anchors.verticalCenter: parent.verticalCenter
            spacing: 0
            // ★2026-11-13 第二轮复核修正：1024×640 实测「回放已保存的对局」「画面 / 音频 / 账号」
            //   被玉牌右缘切掉半个字。根因是 Column 不设宽 → 子 Text 按 implicitWidth 撑开，
            //   elide 永远不触发。这里把文字列宽钉死在「玉牌内宽 − 图标徽 − 间距」，
            //   两个 Text 再给同一宽度，短文案完整、长文案省略号收尾。
            width: Math.max(SgsTheme.size("gapXl"),
                            parent.width - badge.width - parent.spacing)
            Text {
                width: textCol.width
                elide: Text.ElideRight
                text: root.label
                color: root.hovered ? SgsTheme.color.goldBright : SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.body
            }
            Text {
                width: textCol.width
                visible: root.hint.length > 0
                text: root.hint
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                elide: Text.ElideRight
            }
        }
    }

    // 键盘焦点外框
    Rectangle {
        visible: root.activeFocus
        anchors.fill: parent
        anchors.margins: -SgsTheme.dp(2)
        radius: SgsTheme.radius.sm
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
    }

    MouseArea {
        id: hit
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
