// qml/dialogs/PackPanelDialog.qml —— 只读将池/用牌包面板（UI 方案书 4.5.3 B「将池」/ 4.5.4 用将用牌）
//
// args = { heroPacks, cardPacks, sourceText }
// ★普通场由服务器统一分配（管理员在 sanguosha_rooms.json 设定），本面板只读，
//   不做点将 / 禁将 / 选包编辑（6.1.0 / 6.2）。字段缺席时显占位文案，不编造数量。
// ★sourceText：6.3.1「不得把本地值伪装成服务端下发的房间级配置」——
//   调用方必须交代来源；缺省按降级口径标注。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root
    property var args: ({})

    readonly property string sourceText: root.args.sourceText
        ? String(root.args.sourceText)
        : "本地规则基线，非服务端下发（S-12 前降级）"

    GiltFrame {
        anchors.centerIn: parent
        width: Layout.dialogW(parent.width)
        height: Math.min(col.implicitHeight + SgsTheme.size("gapXl") * 2, parent.height)

        Column {
            id: col
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapLg")
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: SgsTheme.size("gapSm")

            PlaqueTitle {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "用将 · 用牌（只读）"
            }
            Text {
                width: parent.width
                text: root.sourceText
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                text: "武将包：" + String(root.args.heroPacks ? root.args.heroPacks : "标准武将")
                color: SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.body
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                text: "牌包：" + String(root.args.cardPacks ? root.args.cardPacks : "标准牌 + 标准EX")
                color: SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.body
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                text: "普通场由服务器统一分配（管理员在 sanguosha_rooms.json 设定）；\n不做点将 / 禁将 / 选包编辑。"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }
            GiltButton {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "关闭"
                primary: false
                onClicked: AppUi.closeDialog()
            }
        }
    }
}
