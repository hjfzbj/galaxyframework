// qml/components/RoleBadge.qml —— 身份标记（UI 方案书 3.2 F-26，零位图）
// 圆角矩形 + 中文单字（主/忠/反/内/？）+ 身份底色；未亮身份显示"？"灰底。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    // sgs::RoleId { LORD=0, LOYAL=1, REBEL=2, SPY=3, UNKNOWN=255 }
    property int role: 255
    property bool revealed: role !== 255
    property real badgeSize: SgsTheme.size("badgeSize")

    implicitWidth: badgeSize
    implicitHeight: badgeSize

    readonly property var _roleColors: ({
        0: SgsTheme.color.roleLord,
        1: SgsTheme.color.roleLoyal,
        2: SgsTheme.color.roleRebel,
        3: SgsTheme.color.roleRenegade
    })
    // 未亮身份 / 未登记身份一律灰底（13.1「新增身份」：加一行表项即可，不写死四色）
    readonly property color _bg: revealed
                                 ? (_roleColors[role] !== undefined
                                    ? _roleColors[role] : SgsTheme.color.roleUnknown)
                                 : SgsTheme.color.roleUnknown

    // ★身份底色深浅差异很大（亮金 / 亮绿 / 朱红 / 蓝紫 / 灰），单用浅色字会在
    //   主忠两种亮底上糊掉。按底色亮度选字色：亮底用墨色、暗底用宣纸白。
    readonly property real _lum: 0.299 * _bg.r + 0.587 * _bg.g + 0.114 * _bg.b

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: root._bg
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.revealed ? SgsTheme.color.goldDim : SgsTheme.color.roleUnknown
    }

    Text {
        anchors.centerIn: parent
        text: SgsIcons.roleGlyph(root.revealed ? root.role : 255)
        color: root._lum > 0.55 ? SgsTheme.color.inkMain : SgsTheme.color.textMain
        font.pixelSize: Math.round(root.badgeSize * 0.62)
        font.bold: true
    }
}
