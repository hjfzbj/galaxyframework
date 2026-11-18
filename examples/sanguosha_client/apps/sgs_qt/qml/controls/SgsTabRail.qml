// qml/controls/SgsTabRail.qml —— 左侧竖排分栏 tab（UI 方案书 4.5.2 A / 4.5.3，2026-11-13 新）
//
// ★用户评审：设置页原为「一列分组卡纵向滚动」，不符合行业标准。行业标准是
//   **左侧一列 tab + 右侧内容区**（Steam / 各大网游设置面板一致）；个人中心同理。
//   本组件就是那列 tab，只负责"显示与命中"，不持有任何业务状态——
//   选中项由调用方用 currentId 绑定（设置页绑 AppUi.settingsTab，资料页绑 AppUi.profileTab），
//   保证"跳到指定 tab"（如资料页 → 设置·账号安全）只有一个真源。
// ★为什么信号只传 id 不传 index：id 是稳定标识，模型顺序调整不会让外部跳转错位。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    // [{ id: "audio", label: "音频", hint: "可省略" }, ...]
    property var items: []
    property string currentId: ""

    signal activated(string tabId)

    implicitWidth: SgsTheme.size("gapXl") * 11

    Column {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: SgsTheme.size("gapXs")

        Repeater {
            model: root.items

            delegate: Item {
                id: cell
                width: root.width
                height: SgsTheme.font.body * 2.6

                readonly property bool isCurrent: String(modelData.id) === root.currentId

                Rectangle {
                    anchors.fill: parent
                    radius: SgsTheme.radius.sm
                    color: cell.isCurrent ? SgsTheme.color.bgPanel : "transparent"
                    opacity: cell.isCurrent ? 0.95 : 1.0
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: cell.isCurrent ? SgsTheme.color.gold : "transparent"
                }

                // 选中态左侧金色竖条（行业标准：当前分栏有一道视觉锚）
                Rectangle {
                    visible: cell.isCurrent
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    width: SgsTheme.size("gapXs")
                    radius: width * 0.5
                    color: SgsTheme.color.goldBright
                }

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapMd")
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    text: String(modelData.label)
                    color: cell.isCurrent ? SgsTheme.color.goldBright : SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                    elide: Text.ElideRight
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.activated(String(modelData.id))
                }
            }
        }
    }
}
