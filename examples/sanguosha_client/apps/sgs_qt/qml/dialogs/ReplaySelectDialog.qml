// qml/dialogs/ReplaySelectDialog.qml —— 录像列表 / 选择录像（UI 方案书 4.5.7，2026-11-13 新）
//
// ★用户实测评审：点「录像」直接进对局页不符合行业标准。正确链路是
//   「录像列表 → 选中一条 → 进 ReplayPage 播放」。本对话框就是那个列表。
// ★范围纪律：只列目录里的 *.sgsr 与文件元信息，**不解码录像帧**（12.1 范畴，
//   不属第 1~7 章）。选中的路径写进 AppUi.selectedReplay 供回放页显示。
// ★目录由 SgsReplayCatalog（C++ 只读扫描）提供，QML 不碰 QDir / 文件系统。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout
import "../js/route.js" as Route

Item {
    id: root

    property var args: ({})
    property var rows: []

    Component.onCompleted: root.refresh()

    function refresh() {
        var d = gameClient.recordDir();
        if (d.length > 0) SgsReplayCatalog.setReplayDir(d);
        root.rows = SgsReplayCatalog.entries();
    }

    function play(path) {
        AppUi.selectedReplay = String(path);
        AppUi.closeDialog();
        AppUi.openSubPage(Route.PAGES.replay);
    }

    GiltFrame {
        id: frame
        anchors.centerIn: parent
        width: Math.min(Layout.lobbyW(root.width) * 0.86, root.width * 0.92)
        height: Math.min(root.height * 0.82, Layout.lobbyH(root.height))
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapSm")
            text: "对局录像"
        }

        Row {
            id: toolRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: title.bottom
            anchors.margins: SgsTheme.size("gapLg")
            spacing: SgsTheme.size("gapSm")

            GiltButton {
                text: "刷新"
                primary: false
                pixelSize: SgsTheme.font.caption
                onClicked: root.refresh()
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width * 0.66
                elide: Text.ElideRight
                text: "目录：" + SgsReplayCatalog.replayDir()
                      + "　·　共 " + String(root.rows.length) + " 条"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }

        Text {
            visible: root.rows.length === 0
            anchors.top: toolRow.bottom
            anchors.bottom: btnRow.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: SgsTheme.size("gapLg")
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: "暂无录像文件。\n对局中开启「开局自动录制」后，录像会保存到 replays/ 目录；\n也可以把已有的 *.sgsr 放进该目录再点「刷新」。"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.body
            lineHeight: 1.5
        }

        ListView {
            id: list
            visible: root.rows.length > 0
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: toolRow.bottom
            anchors.bottom: btnRow.top
            anchors.margins: SgsTheme.size("gapLg")
            clip: true
            spacing: SgsTheme.size("gapXs")
            model: root.rows

            delegate: Rectangle {
                width: ListView.view.width
                height: SgsTheme.font.body * 2.8
                radius: SgsTheme.radius.sm
                color: SgsTheme.color.bgPanel
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.goldDim

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: SgsTheme.size("gapMd")
                    anchors.rightMargin: SgsTheme.size("gapMd")
                    spacing: SgsTheme.size("gapMd")

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.16
                        elide: Text.ElideRight
                        text: String(modelData.mode)
                        color: SgsTheme.color.gold
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.40
                        elide: Text.ElideMiddle
                        text: String(modelData.name)
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.body
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width * 0.24
                        elide: Text.ElideRight
                        text: String(modelData.modified)
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: (Number(modelData.size) / 1024).toFixed(1) + " KB"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Item { width: parent.width * 0.02; height: 1 }
                    GiltButton {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "播放"
                        pixelSize: SgsTheme.font.caption
                        onClicked: root.play(String(modelData.path))
                    }
                }
            }
        }

        Row {
            id: btnRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.size("gapMd")
            GiltButton {
                text: "关闭"
                primary: false
                pixelSize: SgsTheme.font.caption
                onClicked: AppUi.closeDialog()
            }
        }
    }
}
