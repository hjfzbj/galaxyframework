// qml/pages/RegisterPage.qml —— 注册页（UI 方案书 4.5.2 B：基于当前服务器注册）
//
// ★字段只有：账号 / 密码 / 确认密码 / 昵称（可选）。
//   不做手机号 / 验证码 / 实名 / 第三方 / 找回密码（主框架无协议，4.5.2 明文）。
// ★链路：registerAccount() → 等 loggedInChanged(true) → 填了昵称就 createNickname()
//   （等连接与登录的顺序由 main.qml 统一串，页面只负责提交，不在点击事件里连写两个调用）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    property string errorText: ""

    InkScene {
        anchors.fill: parent
        seed: 11
        calligraphyText: "创建账号"
    }

    GiltFrame {
        anchors.centerIn: parent
        width: Layout.panelW(root.width)
        // ★C5-1 同口径：登录页已改「高度按内容自适应」，注册页仍写死 panelH，
        //   表单下方留一大片空白（M-16 同类页面，2026-11-14 第 5 章复审查出）。
        //   上限仍取 panelH；内容超高时维持原高度，不比旧实现更差。
        height: Math.min(Layout.panelH(root.width, root.height),
                         col.implicitHeight + 2 * (contentInset + SgsTheme.size("gapLg")))
        clipContent: true

        Column {
            id: col
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapLg")
            width: parent.width - SgsTheme.size("gapLg") * 2
            spacing: SgsTheme.size("gapSm")

            PlaqueTitle {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "创建账号"
            }
            Text {
                width: parent.width
                text: "注册于：" + (SgsServerConfig.currentName.length > 0
                                   ? SgsServerConfig.currentName : "—")
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }

            SgsTextField { id: fUser; width: parent.width; placeholder: "账号" }
            SgsTextField { id: fPwd;  width: parent.width; placeholder: "密码"; echoPassword: true }
            SgsTextField { id: fPwd2; width: parent.width; placeholder: "确认密码"; echoPassword: true }
            SgsTextField { id: fNick; width: parent.width; placeholder: "昵称（可选）"; maxLength: 24 }

            Text {
                width: parent.width
                visible: root.errorText.length > 0
                text: root.errorText
                color: SgsTheme.color.textDanger
                font.pixelSize: SgsTheme.font.caption
                wrapMode: Text.WordWrap
            }

            GiltButton {
                width: parent.width
                text: "注册并登录"
                enabled: fUser.text.length > 0 && fPwd.text.length > 0
                onClicked: submit()
            }
            GiltButton {
                width: parent.width
                text: "返回登录"
                primary: false
                onClicked: AppUi.registering = false
            }
        }
    }

    function submit() {
        if (fUser.text.length === 0) { root.errorText = "账号不能为空"; return; }
        if (fPwd.text.length === 0)  { root.errorText = "密码不能为空"; return; }
        if (fPwd.text !== fPwd2.text) { root.errorText = "两次输入的密码不一致"; return; }
        root.errorText = "";
        AppUi.pendingNickname = fNick.text;
        gameClient.registerAccount(fUser.text, fPwd.text);
    }
}
