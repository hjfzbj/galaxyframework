// qml/controls/SgsDrawer.qml —— 侧滑抽屉（UI 方案书 3.8.5，零位图）
// 展开 240ms（取 SgsTheme.anim.turn），暗化遮罩不覆盖房间列表浮层（z 分层由调用方给）。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    default property alias content: holder.data

    property bool opened: false
    property real drawerWidth: SgsTheme.size("gapXl") * 12

    implicitWidth: parent ? parent.width : 0
    implicitHeight: parent ? parent.height : 0
    // 关闭后 slide.x = -slide.width，此时必须不可见（否则整页留着一层全屏 Item）
    visible: root.opened || slide.x > -slide.width

    // 暗化遮罩：不覆盖兄弟浮层（z 由调用方控制），点击关闭
    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.overlayDark
        opacity: root.opened ? SgsTheme.alpha.overlayMask : 0.0
        enabled: root.opened

        Behavior on opacity {
            NumberAnimation { duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: root.opened = false
        }
    }

    Rectangle {
        id: slide
        width: root.drawerWidth
        height: parent.height
        // ★基准态 = 关闭（x = -width）。开合动画走 states/transitions，**不用 Behavior-on-binding**：
        //   Behavior 会把「窗口改尺寸 / sideW 重算触发的 x 重绑定」也当开合动画播一遍，
        //   关闭的抽屉随任何 resize 滑出 240ms 残影（2026-11-12 实测：--shot-size 改窗宽后
        //   立刻抓图抓到关闭位残留面板盖住内容）。transitions 只在状态切换时跑，
        //   改尺寸只重算基准值、不播动画；V3-20d 的 visible 纪律不变。
        x: -width
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldDim

        states: State {
            when: root.opened
            PropertyChanges { target: slide; x: 0 }
        }
        transitions: Transition {
            NumberAnimation { property: "x"; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        }

        Item {
            id: holder
            anchors.fill: parent
            anchors.margins: SgsTheme.size("gapMd")
        }
    }
}
