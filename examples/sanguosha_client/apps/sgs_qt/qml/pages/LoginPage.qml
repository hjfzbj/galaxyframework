// qml/pages/LoginPage.qml —— 登录页（UI 方案书 4.5.2 A；2026-11-13 按行业标准重做）
//
// ★本轮 8 项修订（用户实测反馈）：
//   ① 去掉右上「设置」——设置仅登录后可用；右上只保留「切换服务器」。
//   ② 服务器 / 连接 / 版本校验状态合并成**界面右下角单行**，用「·」分隔，不再左上两行。
//   ③ 标题小云纹/圆弧角由 PlaqueTitle 统一改成「双金线 + 回纹角花」（全站同源）。
//   ④ 账号 / 密码改「标签 + 输入框」表单，行间与按钮前留呼吸间距。
//   ⑤ 删除「账号不存在时自动注册」复选框（C++ 的 loginOrRegister/autoRegister_ 契约保留，
//      只是不再从登录页暴露——注册走「注册新账号」独立页）。
//   ⑥ Tab 焦点链：账号 → 密码 → 登录 → 记住密码 → 注册新账号 → 回到账号。
//   ⑦ 「记住密码」居左 / 「注册新账号」居右，同一行。
//   ⑧ 「记住密码」真正生效：SgsLoginPrefs 用户态持久化，进页面预填、提交时更新。
//      ★只回填表单，不自动登录、不进 SDK 凭据缓存（5.1/5.3 退出登录红线不变）。
// ★异步顺序红线（12.4.1）不变：本页只在 connected 为真时出现，登录成功由 4.3 状态机跳首页。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    property bool remember: true
    property bool loggingIn: false

    // 5.2 两层版本校验三态文案（V5-2d：三个字符串必须都在本文件里）
    readonly property string verStateText: {
        if (AppUi.versionBlocked) return "版本不匹配（登录已阻断，请升级客户端）";
        if (gameClient.versionOk) return "版本校验通过";
        return "版本校验中…";
    }
    // 右下角单行状态：三类信息用「·」分隔，不换行、不占面板空间
    readonly property string statusLine: {
        var name = SgsServerConfig.currentName.length > 0 ? SgsServerConfig.currentName : "未选择服务器";
        var link = gameClient.connected ? "已连接" : "未连接";
        return name + " · " + link + " · " + root.verStateText;
    }

    readonly property real labelW: SgsTheme.size("gapXl") * 2.4

    Connections {
        target: gameClient
        function onLoggedInChanged(v) {
            if (!v) AppUi.registering = false;
            if (v) { root.loggingIn = false; root.persist(); }
        }
        function onVersionMismatch() { root.loggingIn = false; }
        function onErrorOccurred(code, msg) { root.loggingIn = false; }
    }

    // ★从第 3 方视角看这就是「记住密码生效」的落点：进页面立刻回填。
    Component.onCompleted: {
        var p = SgsLoginPrefs.load();
        root.remember = p.remember === true;
        if (root.remember) {
            fUser.text = String(p.account || "");
            fPwd.text = String(p.password || "");
        }
    }

    function persist() {
        if (!root.remember) { SgsLoginPrefs.clear(); return; }
        SgsLoginPrefs.save({
            remember: true,
            account: String(fUser.text),
            password: String(fPwd.text)
        });
    }

    InkScene {
        anchors.fill: parent
        seed: 7
        calligraphyText: "三国杀"
    }

    // ---- 右上：只保留「切换服务器」（设置必须登录后才能进）----
    GiltButton {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Layout.margin(root.width) * 0.5
        text: "切换服务器"
        primary: false
        pixelSize: SgsTheme.font.caption
        onClicked: {
            // 4.3：切换服务器**断开连接**回 ServerSelectPage
            AppUi.resetLocalState();
            gameClient.disconnectFromServer();
        }
    }

    // ---- 右下角：单行状态信息（不同类别用「·」分隔）----
    // ★4.5.2 A「单行、不挤占卡片」+ §6.3 承诺的 elide 兜底：旧实现既无 width
    //   也无 elide，versionBlocked 时拼出的「…版本不匹配（登录已阻断，请升级客户端）」
    //   会一路向左伸出窗口、压到居中卡片。ElideLeft 保住末尾最重要的版本状态。
    Text {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Layout.padY
        width: Math.min(implicitWidth, parent.width * 0.60)
        elide: Text.ElideLeft
        text: root.statusLine
        color: AppUi.versionBlocked ? SgsTheme.color.textDanger : SgsTheme.color.textDim
        font.pixelSize: SgsTheme.font.caption
        horizontalAlignment: Text.AlignRight
    }

    // ---- 居中表单卡 ----
    GiltFrame {
        id: card
        anchors.centerIn: parent
        width: Layout.panelW(root.width)
        // ★高度按内容自适应（不再固定 0.72H）：固定高会在表单下方留一大片空白，
        //   与「标签 + 输入框」的紧凑表单气质不符。上限仍取 Layout.panelH（4.5 面板约束）。
        height: Math.min(Layout.panelH(root.width, root.height),
                         col.implicitHeight + 2 * (contentInset + SgsTheme.size("gapLg")))
        clipContent: true

        Column {
            id: col
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapLg")
            width: parent.width - SgsTheme.size("gapLg") * 2
            spacing: SgsTheme.size("gapMd")

            PlaqueTitle {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "三国杀"
            }
            Text {
                width: parent.width
                text: "账号归属当前服务器：" + (SgsServerConfig.currentName.length > 0
                                               ? SgsServerConfig.currentName : "—")
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
            }

            // 账号：标签 + 输入框
            Row {
                width: parent.width
                spacing: SgsTheme.size("gapSm")
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: root.labelW
                    text: "账号"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                }
                SgsTextField {
                    id: fUser
                    width: parent.width - root.labelW - parent.spacing
                    placeholder: "请输入账号"
                    tabNext: fPwd.input
                }
            }

            // 密码：标签 + 输入框
            Row {
                width: parent.width
                spacing: SgsTheme.size("gapSm")
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: root.labelW
                    text: "密码"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                }
                SgsTextField {
                    id: fPwd
                    width: parent.width - root.labelW - parent.spacing
                    placeholder: "请输入密码"
                    echoPassword: true
                    tabNext: loginBtn
                    onAccepted: submit()
                }
            }

            // 呼吸间距：表单与登录按钮之间
            Item { width: 1; height: SgsTheme.size("gapSm") }

            GiltButton {
                id: loginBtn
                width: parent.width
                text: root.loggingIn ? "校验中…" : "登录"
                enabled: fUser.text.length > 0 && fPwd.text.length > 0
                         && !root.loggingIn && !AppUi.versionBlocked
                         && gameClient.versionOk     // 5.2：校验未完成时登录按钮禁用
                KeyNavigation.tab: rememberBox
                onClicked: submit()
            }

            // 同一行：记住密码居左，注册新账号居右
            Item {
                width: parent.width
                height: Math.max(rememberBox.implicitHeight, registerLink.implicitHeight)

                SgsCheckBox {
                    id: rememberBox
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: "记住密码"
                    checked: root.remember
                    KeyNavigation.tab: registerLink
                    onToggled: {
                        root.remember = checked;
                        if (!checked) SgsLoginPrefs.clear();
                    }
                }

                Text {
                    id: registerLink
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: "注册新账号 ›"
                    color: SgsTheme.color.textGold
                    font.pixelSize: SgsTheme.font.body
                    activeFocusOnTab: true
                    KeyNavigation.tab: fUser.input
                    Keys.onReturnPressed: AppUi.registering = true
                    Keys.onSpacePressed: AppUi.registering = true
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: AppUi.registering = true
                    }
                    Rectangle {
                        visible: registerLink.activeFocus
                        anchors.fill: parent
                        anchors.margins: -SgsTheme.dp(2)
                        color: "transparent"
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        border.color: SgsTheme.color.goldBright
                    }
                }
            }
        }
    }

    function submit() {
        if (fUser.text.length === 0 || fPwd.text.length === 0) return;
        if (AppUi.versionBlocked) return;
        root.loggingIn = true;      // → 版本校验（5.2）→ login，期间按钮禁用
        // ★点击即落盘：即使随后路由切走，凭据也已写入用户态（下一次进登录页即可回填）。
        root.persist();
        gameClient.login(fUser.text, fPwd.text);
    }
}
