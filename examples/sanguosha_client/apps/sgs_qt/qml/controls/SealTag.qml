// qml/controls/SealTag.qml —— 朱砂印章标签（UI 方案书 3.8.5 / 3.8.8，零位图）
// 左侧竖排红印章「推荐 / 限时玩法」：cinnabar 实底 + 米黄竖排字 + 1dp gold 边。
// ★可点击筛选（4.5.3「左侧印章…点击筛选模式卡」）：active=true 金亮描边 + 上浮。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string text: ""
    property int pixelSize: SgsTheme.font.caption
    property real innerPadding: SgsTheme.size("gapXs")
    property bool active: false
    property bool clickable: true
    signal clicked()

    implicitWidth: Math.max(SgsTheme.size("badgeSize"), seal.implicitWidth + innerPadding * 2)
    implicitHeight: Math.max(SgsTheme.size("badgeSize") * 2, seal.implicitHeight + innerPadding * 2)

    // active：金亮 2dp 描边 + 上浮 2dp（120ms 纯属性动画）
    transform: Translate {
        y: root.active ? -SgsTheme.dp(2) : 0
        Behavior on y { NumberAnimation { duration: 120 } }
    }

    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.cinnabar
        radius: SgsTheme.radius.tiny
        opacity: root.active ? 1.0 : 0.88
        border.width: root.active
                      ? Math.max(2, Math.round(SgsTheme.size("borderThick")))
                      : Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.active ? SgsTheme.color.goldBright : SgsTheme.color.gold
    }

    Text {
        id: seal
        anchors.centerIn: parent
        // 竖排：逐字换行（中文均属 BMP，逐字符拆分安全）
        text: root.text.split("").join("\n")
        color: SgsTheme.color.textMain
        font.pixelSize: root.pixelSize
        horizontalAlignment: Text.AlignHCenter
        lineHeight: 1.0
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.clickable
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
