// qml/dialogs/PasswordDialog.qml —— 加密房加入（UI 方案书 4.5.3「加密房加入」）
//
// args = { roomId, title }
// ★密码只存在于本次请求与内存：不进 label / metadata / qrc / 日志 / 列表文案。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root
    property var args: ({})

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
            spacing: SgsTheme.size("gapMd")

            PlaqueTitle {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "输入房间密码"
            }
            SgsTextField {
                id: field
                width: parent.width
                echoPassword: true
                maxLength: 32
                placeholder: "密码 ≤32 字节"
                onAccepted: submit()
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: SgsTheme.size("gapLg")
                GiltButton {
                    text: "加入"
                    enabled: field.text.length > 0
                    onClicked: submit()
                }
                GiltButton { text: "取消"; primary: false; onClicked: AppUi.closeDialog() }
            }
        }
    }

    function submit() {
        if (field.text.length === 0) return;
        gameClient.joinRoom(root.args.roomId ? root.args.roomId : 0, String(field.text));
        AppUi.closeDialog();
    }
}
