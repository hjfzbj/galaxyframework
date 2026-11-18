// qml/dialogs/PlayerInfoCard.qml —— 玩家资料浮层（UI 方案书 4.5.4 玩家信息 / 8.2.5 同源）
//
// args = { nickname, seat, profile:{}, loading }
// ★只展示服务端**实际返回**的字段，不编造等级 / 称号 / 胜率 / 文功武勋（4.5.4 明文）。
// ★挂载在 InfoCardLayer（z=25 非模态）：点卡外或 ESC 关闭；查询中显加载态，
//   失败显昵称 + 「资料暂不可用」Toast，不弹空白框。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root
    property var args: ({})

    readonly property var prof: root.args.profile ? root.args.profile : ({})
    readonly property int statCount: prof.stats && typeof prof.stats === "object"
                                     ? Object.keys(prof.stats).length : 0
    property bool loading: root.args.loading === true

    // 回执统一收口：成功填 profile、失败留昵称 + Toast（不弹空白框）
    Connections {
        target: gameClient
        function onProfileReceived(ok, code, profile) {
            root.loading = false;
            if (ok) {
                root.args = {
                    nickname: profile && profile.nickname ? String(profile.nickname)
                                                         : root.args.nickname,
                    seat: root.args.seat,
                    profile: profile ? profile : ({})
                };
            } else {
                AppUi.toast("资料暂不可用");
            }
        }
    }

    GiltFrame {
        anchors.centerIn: parent
        width: Layout.dialogW(parent.width)
        height: Math.min(col.implicitHeight + SgsTheme.size("gapXl") * 2, parent.height * 0.8)

        Column {
            id: col
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapLg")
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: SgsTheme.size("gapSm")

            Text {
                width: parent.width
                text: root.args.nickname ? String(root.args.nickname) : "资料暂不可用"
                color: SgsTheme.color.goldBright
                font.pixelSize: SgsTheme.font.title
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
            }
            Text {
                width: parent.width
                visible: root.loading
                text: "查询中…"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
            }
            Text {
                width: parent.width
                visible: !root.loading
                text: "号位 " + String((root.args.seat !== undefined ? root.args.seat : 0) + 1)
                      + "　积分 " + String(root.prof.score !== undefined ? root.prof.score : "—")
                color: SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.body
                horizontalAlignment: Text.AlignHCenter
            }
            Text {
                width: parent.width
                visible: !root.loading && root.statCount === 0
                text: "服务端未返回战绩字段"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
            }
            Repeater {
                model: root.loading ? 0 : root.statCount
                delegate: Text {
                    width: col.width
                    readonly property var keys: Object.keys(root.prof.stats)
                    text: String(keys[index]) + "：" + String(root.prof.stats[keys[index]])
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                    horizontalAlignment: Text.AlignHCenter
                }
            }
            GiltButton {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "关闭"
                primary: false
                onClicked: AppUi.closeInfoCard()
            }
        }
    }
}
