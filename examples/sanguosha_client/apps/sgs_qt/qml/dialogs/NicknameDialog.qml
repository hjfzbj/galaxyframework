// qml/dialogs/NicknameDialog.qml —— 首次创建昵称 / 修改昵称（UI 方案书 4.5.2 流程 1 / 5.3）
//
// args = { mode: "create"|"change", current, forced }
// ★流程 1（强制引导）：forced=true 时不显示「取消」，**不可跳过**；
//   未完成创建前建房 / 入房 / 匹配入口一律被页面门禁拦住（ModeSelectPage / ModeLobbyPage）。
// ★流程 2（五类失败码）：10003 违规（**不回显原词**）/ 10004 占用 / 10005 冷却（显剩余秒）/
//   10006 已有昵称 / 10007 尚无昵称 —— 由 I18n.nickErrorText 逐条中文，**在表单内红字**
//   呈现且**保持对话框打开**（失败即关窗会让人无从知道错在哪，也破"不可跳过"）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout
import "../js/i18n.js" as I18n

Item {
    id: root
    property var args: ({})
    readonly property bool forced: root.args.forced === true

    Connections {
        target: gameClient
        function onNicknameCreated(ok, code, msg) {
            if (root.args.mode === "change") return;
            if (ok) { root.errText = ""; AppUi.closeDialog(); return; }
            root.errText = I18n.nickErrorText(code, msg);
        }
        function onNicknameChanged(ok, code, msg) {
            if (root.args.mode !== "change") return;
            if (ok) { root.errText = ""; AppUi.closeDialog(); return; }
            root.errText = I18n.nickErrorText(code, msg);
        }
    }

    property string errText: ""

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
                text: root.args.mode === "change" ? "修改昵称" : "创建昵称"
            }

            Text {
                width: parent.width
                text: root.args.mode === "change"
                      ? "昵称由服务端校验；改名后当前对话不受影响。"
                      : (root.forced
                         ? "首次登录必须先创建昵称（2–4 个纯中文字），完成后才能建房 / 入房 / 匹配。"
                         : "昵称由服务端校验（2–4 个纯中文字）。")
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                wrapMode: Text.WordWrap
            }

            SgsTextField {
                id: field
                width: parent.width
                placeholder: "2–4 个纯中文字"
                maxLength: 24
                onAccepted: submit()
            }

            // 五类失败码逐条红字（流程 2）
            Text {
                width: parent.width
                visible: root.errText.length > 0
                text: root.errText
                color: SgsTheme.color.textDanger
                font.pixelSize: SgsTheme.font.caption
                wrapMode: Text.WordWrap
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: SgsTheme.size("gapLg")

                GiltButton {
                    text: root.args.mode === "change" ? "修改" : "创建"
                    enabled: field.text.length > 0
                    onClicked: submit()
                }
                GiltButton {
                    text: "取消"
                    primary: false
                    // ★forced（流程 1 强制引导）不可跳过
                    visible: !root.forced
                    onClicked: AppUi.closeDialog()
                }
            }
        }
    }

    function submit() {
        var n = String(field.text);
        if (!n || n.length === 0) return;
        root.errText = "";
        // ★不在这里关窗：等 nicknameCreated / nicknameChanged 回执
        //   成功才关，失败留在窗内显红字（流程 2）
        if (root.args.mode === "change") gameClient.changeNickname(n);
        else gameClient.createNickname(n);
    }

    Component.onCompleted: field.text = root.args.current ? String(root.args.current) : ""
}
