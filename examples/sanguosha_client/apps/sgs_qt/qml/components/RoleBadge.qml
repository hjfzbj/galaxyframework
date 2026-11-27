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

    // ★10.3.4 B / 10.1 第 9 行「身份徽章翻转亮明」：revealed 由 false→true 时翻一次
    //   （90ms 收 + 90ms 放），翻到中点才换字面，避免"翻出来还是旧字"。
    //   reduceMotion 直接落终态；首次构建/revealed 变回 false 都即时同步，不演动画。
    readonly property bool reduceMotion: SgsTheme.reduceMotion
    property int _shownRole: role
    property bool _shownRevealed: revealed
    property real _flipScaleX: 1.0

    onRoleChanged: if (!revealFlip.running) { _shownRole = role; _shownRevealed = revealed }
    onRevealedChanged: {
        if (revealed && !_shownRevealed && !reduceMotion) {
            revealFlip.restart();
        } else if (!revealFlip.running) {
            _shownRole = role;
            _shownRevealed = revealed;
        }
    }
    Component.onCompleted: { _shownRole = role; _shownRevealed = revealed }

    SequentialAnimation {
        id: revealFlip
        NumberAnimation {
            target: root
            property: "_flipScaleX"
            to: 0.0
            duration: 90
            easing.type: Easing.InQuad
        }
        ScriptAction {
            script: { root._shownRole = root.role; root._shownRevealed = true }
        }
        NumberAnimation {
            target: root
            property: "_flipScaleX"
            to: 1.0
            duration: 90
            easing.type: Easing.OutQuad
        }
    }

    transform: Scale {
        origin.x: root.width / 2
        origin.y: root.height / 2
        xScale: root._flipScaleX
    }

    readonly property var _roleColors: ({
        0: SgsTheme.color.roleLord,
        1: SgsTheme.color.roleLoyal,
        2: SgsTheme.color.roleRebel,
        3: SgsTheme.color.roleRenegade
    })
    // 未亮身份 / 未登记身份一律灰底（13.1「新增身份」：加一行表项即可，不写死四色）
    readonly property color _bg: _shownRevealed
                                 ? (_roleColors[_shownRole] !== undefined
                                    ? _roleColors[_shownRole] : SgsTheme.color.roleUnknown)
                                 : SgsTheme.color.roleUnknown

    // ★身份底色深浅差异很大（亮金 / 亮绿 / 朱红 / 蓝紫 / 灰），单用浅色字会在
    //   主忠两种亮底上糊掉。按底色亮度选字色：亮底用墨色、暗底用宣纸白。
    readonly property real _lum: 0.299 * _bg.r + 0.587 * _bg.g + 0.114 * _bg.b

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: root._bg
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root._shownRevealed ? SgsTheme.color.goldDim : SgsTheme.color.roleUnknown
    }

    Text {
        anchors.centerIn: parent
        text: SgsIcons.roleGlyph(root._shownRevealed ? root._shownRole : 255)
        color: root._lum > 0.55 ? SgsTheme.color.inkMain : SgsTheme.color.textMain
        font.pixelSize: Math.round(root.badgeSize * 0.62)
        font.bold: true
    }
}
