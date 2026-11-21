// qml/dialogs/CreateRoomDialog.qml —— 建立房间（UI 方案书 6.1.0 / 6.2，身份局普通场）
//
// ★普通场**仅此 6 类**用户控件：① 房间名 ② 人数 ③ 出牌时长 ④ 允许聊天
//   ⑤ 允许旁观 ⑥ 加密开关 + 密码。点将 / 禁将 / 武将包 / 卡牌包 / 等级 / 积分 /
//   准入 / 同 IP / VIP / AI 难度 / 身份配比**一律不出现（含禁用态）**，不做假入口。
// ★控件显隐一律 SgsModeUiPolicy.exposes(modeId, key)；人数 / 时长选项走
//   seatOptions() / timeOptions()，默认值走 policy.defaults —— 禁止硬编码区间。
// ★createRoom(cfg) 键名严格按客户端契约；label 拼 ";mode="；密码**只进 password 键**，
//   不进 label / metadata / 日志 / 房间列表文案。
// ★C-11：建房成功后 updateRoomConfig + queryRoom 由 C++ 侧补发，QML 不自行补发。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt

Item {
    id: root
    property var args: ({})

    property bool formReady: false

    function currentModeId() {
        return String(root.args && root.args.modeId ? root.args.modeId
                      : (AppUi.selectedModeId ? AppUi.selectedModeId : ""));
    }
    // 6.1.0：白名单机制唯一入口，禁止在 QML 里堆 mode_id 分支
    function exposes(key) { return SgsModeUiPolicy.exposes(root.currentModeId(), key); }

    // 人数 / 时长选项：由 modeInfo min/max 与配置驱动；策略回落时用 defaults 兜底
    function optList(arr, defaultKey) {
        if (arr && arr.length > 0) return arr;
        var pol = SgsModeUiPolicy.policy(root.currentModeId()) || ({});
        var d = pol.defaults || ({});
        var v = d[defaultKey] !== undefined ? Number(d[defaultKey]) : 0;
        return [v > 0 ? v : 1];
    }
    function indexIn(arr, val) {
        var v = Number(val);
        if (!arr || arr.length === 0) return 0;
        for (var i = 0; i < arr.length; ++i)
            if (Number(arr[i]) === v) return i;
        return 0;
    }
    // UTF-8 字节校验（JS 字符串是 UTF-16，中文 3 字节、代理对 4 字节）
    function utf8Bytes(s) {
        var n = 0;
        for (var i = 0; i < s.length; ++i) {
            var c = s.charCodeAt(i);
            if (c < 0x80) n += 1;
            else if (c < 0x800) n += 2;
            else if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.length) { n += 4; ++i; }
            else n += 3;
        }
        return n;
    }
    function defaultRoomName() {
        return gameClient.myNickname.length > 0
               ? (Fmt.ellipsis(gameClient.myNickname, 10) + " 的房间")
               : "我的房间";
    }

    // 表单初值：modeId / 白名单变化时重算（DialogLayer 复用同一实例，靠 args 变化驱动）
    function resetForm() {
        var mid = root.currentModeId();
        var pol = SgsModeUiPolicy.policy(mid) || ({});
        var d = pol.defaults || ({});
        nameField.text = root.defaultRoomName();
        cbSeat.items = root.optList(SgsModeUiPolicy.seatOptions(mid), "maxPlayers");
        cbTime.items = root.optList(SgsModeUiPolicy.timeOptions(mid), "playTimeSec");
        cbSeat.currentIndex = root.indexIn(cbSeat.items, d.maxPlayers);
        cbTime.currentIndex = root.indexIn(cbTime.items, d.playTimeSec);
        swChat.checked = (d.allowChat === true);      // ④ 默认取 policy.defaults.allowChat
        swSpectate.checked = false;                    // ⑤ 默认 false
        swEncrypt.checked = (d.encrypted === true);
        pwdField.text = String(d.password ? d.password : "");
    }

    readonly property bool pwdTooLong: swEncrypt.checked
                                       && root.utf8Bytes(String(pwdField.text)) > 32

    Component.onCompleted: { root.formReady = true; root.resetForm(); }
    onArgsChanged: if (root.formReady) root.resetForm()

    function submit() {
        var mid = root.currentModeId();
        // 第 13 章 EXP-08：C-08 的 category 由 mode_ui.json 声明（结构分支：
        //   未配置即无合法 tribe，禁止 QML 写死 "sanguosha_identity"）。
        var cat = SgsModeUiPolicy.roomCategoryOf(mid);
        if (cat.length === 0) { AppUi.toast("当前模式暂不支持建房"); return; }
        // 房名去掉用户误输入的 ";mode=" 子串后拼接口契约格式
        var name = Fmt.roomTitle(String(nameField.text)).replace(/^\s+|\s+$/g, "");
        if (name.length === 0) name = root.defaultRoomName();
        var seat = Number(cbSeat.items[Math.max(0, cbSeat.currentIndex)]);
        var secs = Number(cbTime.items[Math.max(0, cbTime.currentIndex)]);
        var enc = swEncrypt.checked;
        var pwd = String(pwdField.text);
        if (enc) {
            if (pwd.length === 0) { AppUi.toast("请输入房间密码"); return; }
            if (root.utf8Bytes(pwd) > 32) { AppUi.toast("房间密码过长（最多 32 字节）"); return; }
        } else {
            pwd = "";                                 // 未加密不携带密码
        }
        gameClient.createRoom({
            category: cat,
            maxPlayers: seat,
            mode_id: mid,
            label: name + ";mode=" + mid,
            play_time_sec: secs,
            allow_chat: swChat.checked,
            allow_spectate: swSpectate.checked,
            encrypted: enc,
            password: pwd
        });
        // ★C-11 的 updateRoomConfig / queryRoom 由 C++ 侧自动补发，QML 不补发
        AppUi.closeDialog();
    }

    GiltFrame {
        id: frame
        anchors.centerIn: parent
        width: Layout.dialogW(parent.width)
        // ★高度 = 标题 + 内容 + 底部按钮 + 金框内缩/间距；超过可用高时**只在内容区滚动**。
        //   旧写法把「确定 / 取消」塞进滚动 Column，且框高用 gapXl、内容高用 gapLg 两套
        //   不一致的内边距，导致内容明明放得下却恒多出 6px → 滚动条常显、按钮被裁
        //   （2026-11-12 实测：右侧滚动条压住三枚开关、640 视口下按钮滚出视野）。
        height: Math.min(title.implicitHeight + body.contentHeight + btnRow.implicitHeight
                         + frame.contentInset * 2 + SgsTheme.size("gapMd") * 4
                         + SgsTheme.size("gapSm") * 2,
                         parent.height * 0.94)
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapMd")
            text: "建立房间"
        }

        // ★底部确定 / 取消：恒锚在框底，内容再长也不滚出视野（与 PveSetupDialog 同构图）
        Row {
            id: btnRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapLg")
            GiltButton {
                text: "确定"
                enabled: !root.pwdTooLong
                onClicked: root.submit()
            }
            GiltButton { text: "取消"; primary: false; onClicked: AppUi.closeDialog() }
        }

        Flickable {
            id: body
            anchors.top: title.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: btnRow.top
            anchors.bottomMargin: SgsTheme.size("gapSm")
            contentWidth: width
            contentHeight: col.implicitHeight + SgsTheme.size("gapMd")
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick

            Column {
                id: col
                x: SgsTheme.size("gapLg")
                y: SgsTheme.size("gapSm")
                // ★右侧给滚动条留专用 gutter：旧写法 col 宽 = body 全宽，
                //   SgsScrollBar 直接压在输入框右端与三枚开关上（2026-11-12 实测遮挡缺陷）。
                width: body.width - SgsTheme.size("gapLg") * 2
                       - SgsTheme.size("scrollBarW")
                // ★字号调大后 gapSm(4) 会让相邻开关行贴在一起（实测「允许旁观 / 加密房间」
                //   两行只有 4dp 间距，读成一坨），组间改 gapLg
                spacing: SgsTheme.size("gapLg")

                // ① 房间名（默认「XXX 的房间」，提交时自动补 ;mode=）
                Column {
                    width: parent.width
                    spacing: SgsTheme.size("gapXs")
                    visible: root.exposes("roomName")
                    Text {
                        width: parent.width
                        text: "房间名"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    SgsTextField {
                        id: nameField
                        width: parent.width
                        placeholder: "输入房间名"
                        maxLength: 64
                    }
                }

                // ② 人数（选项由 SgsModeUiPolicy.seatOptions(modeId) 驱动）
                Column {
                    width: parent.width
                    spacing: SgsTheme.size("gapXs")
                    visible: root.exposes("maxPlayers")
                    Text {
                        width: parent.width
                        text: "人数"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    SgsComboBox {
                        id: cbSeat
                        width: parent.width
                    }
                }

                // ③ 出牌时长（15–90 秒档，timeOptions 驱动）
                Column {
                    width: parent.width
                    spacing: SgsTheme.size("gapXs")
                    visible: root.exposes("playTimeSec")
                    Text {
                        width: parent.width
                        text: "出牌时长（秒）· 进房后生效"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    SgsComboBox {
                        id: cbTime
                        width: parent.width
                    }
                }

                // ④ 允许聊天
                Column {
                    width: parent.width
                    spacing: SgsTheme.size("gapXs")
                    visible: root.exposes("allowChat")
                    Row {
                        width: parent.width
                        spacing: SgsTheme.size("gapMd")
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - swChat.width - SgsTheme.size("gapMd")
                            text: "允许聊天 · 进房后生效"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                            elide: Text.ElideRight
                        }
                        SgsSwitch { id: swChat; anchors.verticalCenter: parent.verticalCenter }
                    }
                }

                // ⑤ 允许旁观（默认 false；仅改配置，旁观入口待服务端补齐）
                Column {
                    width: parent.width
                    spacing: SgsTheme.size("gapXs")
                    visible: root.exposes("allowSpectate")
                    Row {
                        width: parent.width
                        spacing: SgsTheme.size("gapMd")
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - swSpectate.width - SgsTheme.size("gapMd")
                            text: "允许旁观 · 进房后生效"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                            elide: Text.ElideRight
                        }
                        SgsSwitch { id: swSpectate; anchors.verticalCenter: parent.verticalCenter }
                    }
                    Text {
                        width: parent.width
                        text: "仅改配置，旁观入口待服务端补齐（S-11）"
                        color: SgsTheme.color.textGold
                        font.pixelSize: SgsTheme.font.caption
                        wrapMode: Text.WordWrap
                    }
                }

                // ⑥ 加密开关 + 密码（echoPassword、≤32 字节、非空校验）
                Column {
                    width: parent.width
                    spacing: SgsTheme.size("gapXs")
                    visible: root.exposes("encrypted")
                    Row {
                        width: parent.width
                        spacing: SgsTheme.size("gapMd")
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - swEncrypt.width - SgsTheme.size("gapMd")
                            // ★6.2 / C-07：加密与密码是**建房即时生效**（随
                            //   CreateRoomRequest{3,4} 一起上送），只有出牌时长 / 允许聊天 /
                            //   允许旁观三项才需要 C-11 进房后补发。旧标签把加密也写成
                            //   「进房后生效」，与实际行为相反，会让人以为密码没传上去。
                            text: "加密房间 · 建房即时生效"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                            elide: Text.ElideRight
                        }
                        SgsSwitch { id: swEncrypt; anchors.verticalCenter: parent.verticalCenter }
                    }
                    SgsTextField {
                        id: pwdField
                        width: parent.width
                        visible: root.exposes("password") && swEncrypt.checked
                        echoPassword: true
                        maxLength: 32
                        placeholder: "密码 ≤32 字节"
                        onAccepted: root.submit()
                    }
                    Text {
                        width: parent.width
                        visible: root.pwdTooLong
                        text: "密码超过 32 字节，请缩短"
                        color: SgsTheme.color.textDanger
                        font.pixelSize: SgsTheme.font.caption
                    }
                }

                // ★「进房后生效」改为逐项标在对应控件标签里（V6-2j 要求三项分别标注），
                //   底部不再重复一条整句说明；确定 / 取消已改锚在面板底部（见 btnRow）。
            }
        }

        // ★滚动指示：只在内容真的超出时显示，且**只占右侧 gutter**，不压任何控件。
        //   槽位由 col.width 里减掉的 scrollBarW 预留（负 margin 会被 GiltFrame.clipContent 裁掉）。
        SgsScrollBar {
            flickable: body
            vertical: true
            anchors.right: body.right
            anchors.top: body.top
            anchors.bottom: body.bottom
            anchors.rightMargin: SgsTheme.size("gapXs")
        }
    }
}
