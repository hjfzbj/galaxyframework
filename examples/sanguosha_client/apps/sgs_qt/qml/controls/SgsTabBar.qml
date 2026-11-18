// qml/controls/SgsTabBar.qml —— 自绘 Tab 页（UI 方案书 3.8.5，零位图）
// 选中下方 2dp gold 下划线；未读红点 danger；不显示原生 TabBar 样式。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import "../js/audio_map.js" as AudioMap

Item {
    id: root

    property var tabs: []
    property int currentIndex: 0
    property var unread: []      // 与 tabs 等长的 bool 数组
    property int pixelSize: SgsTheme.font.body

    signal activated(int index)

    implicitWidth: row.width
    implicitHeight: row.height

    Row {
        id: row
        spacing: SgsTheme.size("gapLg")

        Repeater {
            model: root.tabs

            Item {
                id: cell
                width: textItem.implicitWidth + SgsTheme.size("gapMd") * 2
                height: textItem.implicitHeight + SgsTheme.size("gapSm") * 3

                readonly property bool selected: index === root.currentIndex
                readonly property bool hasUnread:
                    index < root.unread.length && root.unread[index] === true

                Text {
                    id: textItem
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: SgsTheme.size("gapSm")
                    text: String(modelData)
                    color: cell.selected ? SgsTheme.color.textMain : SgsTheme.color.textDim
                    font.pixelSize: root.pixelSize
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Math.max(1, Math.round(SgsTheme.size("borderThick")))
                    color: SgsTheme.color.gold
                    visible: cell.selected
                }

                // 未读红点
                Rectangle {
                    visible: cell.hasUnread
                    anchors.top: parent.top
                    anchors.right: parent.right
                    width: SgsTheme.size("gapSm")
                    height: width
                    radius: SgsTheme.radius.pill
                    color: SgsTheme.color.danger
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.currentIndex = index;
                        // ★10.5 B2：Tab 切换音（房间/世界、设置分组、回放控制共用这一处）
                        var a = AudioMap.uiSfx("tab");
                        if (a) SgsAudio.play(a.id, a.group);
                        root.activated(index);
                    }
                }
            }
        }
    }
}
