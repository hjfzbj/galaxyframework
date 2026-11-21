// qml/pages/SettingsPage.qml —— 设置页（UI 方案书 4.5 / F-50，2026-11-13 按行业标准重做）
//
// ★用户评审：旧版是「一列分组卡纵向滚动」，完全不像专业游戏的设置界面。
//   行业标准（Steam / 各大网游）是**左侧一列 tab + 右侧内容区**：
//     音频 / 画面 / 录像 / 连接 / 账号安全
//   选中项唯一真源 = AppUi.settingsTab，资料页「账号安全」入口靠它跳到指定 tab。
// ★首页音量按钮已移除（用户定稿）：三组音量 + 静音统一收进本页「音频」tab。
// ★改密码由个人中心迁到本页「账号安全」tab（行业标准：改密属账号安全，不属玩家资料）。
//   F-06：改密成功服务端吊销 token → 必须重登；对局中禁止改密。
// ★★无心跳相关项（12.2 配置一致性红线）：心跳间隔 / 超时 / 重连次数不提供 UI 覆盖项。
// ★主题切换走 SgsTheme.loadTheme（3.8.7），换肤即时生效，不重启。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../panels"
import "../js/layout.js" as Layout

Item {
    id: root

    readonly property var themes: SgsTheme.availableThemes
    // ★11.3「连接默认值」：当前选中的服务器条目（host / port / transport）。
    //   读 version 建立 NOTIFY 依赖——reload() 后条目变化时文案跟着刷新。
    readonly property var connEntry: {
        var rev = SgsServerConfig.version;
        var id = String(SgsServerConfig.currentId);
        if (rev < 0 || id.length === 0) return ({});
        return SgsServerConfig.entry(id);
    }

    // 左侧分栏 tab：纯数据模型（禁止放函数成员，见 TopBar runAction 注释）
    readonly property var tabs: [
        { id: "audio",      label: "音频" },
        { id: "video",      label: "画面" },
        { id: "replay",     label: "录像" },
        { id: "connection", label: "连接" },
        { id: "account",    label: "账号安全" }
    ]

    property string statusText: ""
    property bool submitting: false
    // ★「账号安全」tab 专属：本人资料回执（只取 protocol 真有的 player_id 等字段，不编造）
    property var accountInfo: ({})

    // ★2026-11-13 用户实测：旧版标签宽 `gapXl * 2.6 ≈ 52dp`，装不下「确认密码」4 个字；
    //   Text 不省略就会画到右侧输入框上（用户看到「确认密码被编辑框覆盖一部分」）。
    //   这里按字号算标签列宽（4 字 + 余量），并给输入框一个上限宽度，
    //   使表单符合行业标准「标签列对齐、输入框等宽、两者留间距」。
    readonly property real formLabelW: Math.round(SgsTheme.font.body * 4.9)
    readonly property real formFieldW: Math.min(Math.round(paneCol.width * 0.62),
                                                Math.round(SgsTheme.size("gapXl") * 21))

    function loadAccountInfo() {
        // 0x1002：本页只用来显示账号 ID（昵称 / 积分走 gameClient 已有属性）
        gameClient.queryProfile(0);
    }

    function submitPassword() {
        root.statusText = "";
        if (gameClient.inGame) {
            root.statusText = "对局中禁止改密（F-06 UI 约束）";
            return;
        }
        if (fPwdOld.text.length === 0 || fPwdNew.text.length === 0) {
            root.statusText = "旧密码与新密码均不能为空";
            return;
        }
        if (fPwdNew.text !== fPwdNew2.text) {
            root.statusText = "两次输入的新密码不一致";
            return;
        }
        if (fPwdNew.text === fPwdOld.text) {
            root.statusText = "新密码不能与旧密码相同";
            return;
        }
        root.submitting = true;
        gameClient.changePassword(fPwdOld.text, fPwdNew.text);
    }

    Connections {
        target: gameClient
        function onProfileReceived(ok, code, p) {
            if (ok) root.accountInfo = p || ({});
        }
        // ★C-16：改密成功 = token 已吊销 → 引导重登（F-06），不在这里假装"已登录"
        function onPasswordChanged(ok, code, message) {
            root.submitting = false;
            if (ok) {
                AppUi.toast("密码已修改，即将退出登录");
                AppUi.closeSubPage();
                AppUi.resetLocalState();
                gameClient.logout();
            } else {
                root.statusText = "改密失败：" + (message.length > 0 ? message : ("code " + code));
            }
        }
    }

    // 进入「账号安全」tab 时拉一次本人资料（账号 ID 只在这里显示，不轮询）
    Connections {
        target: AppUi
        function onSettingsTabChanged() {
            if (AppUi.settingsTab === "account") root.loadAccountInfo();
        }
    }

    Component.onCompleted: {
        if (AppUi.settingsTab === "account") root.loadAccountInfo();
    }

    InkScene {
        anchors.fill: parent
        seed: 97
        calligraphyText: "设置"
    }

    // ---- 紧凑页头：小牌匾 + 右侧「返回」----
    Item {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Layout.subPageHeaderH(root.height)

        PlaqueTitle {
            anchors.left: parent.left
            anchors.leftMargin: Layout.padX
            anchors.verticalCenter: parent.verticalCenter
            text: "设置"
            titlePixelSize: SgsTheme.font.title
            plaquePadding: SgsTheme.size("gapMd")
        }

        GiltIconButton {
            anchors.right: parent.right
            anchors.rightMargin: Layout.padX
            anchors.verticalCenter: parent.verticalCenter
            size: Math.max(20, header.height - SgsTheme.size("gapXs") * 2)
            iconId: "back"
            text: "返回"
            onClicked: AppUi.closeSubPage()
        }
    }

    // ---- 主体：左 tab 列 + 右内容区 ----
    Row {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: status.top
        anchors.leftMargin: Layout.padX
        anchors.rightMargin: Layout.padX
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.bottomMargin: SgsTheme.size("gapSm")
        spacing: Layout.tabRailGap(root.width)

        // 左：分栏 tab（整列带一道竖分隔线，行业标准）
        Item {
            width: Layout.tabRailW(root.width)
            height: parent.height

            SgsTabRail {
                id: rail
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                items: root.tabs
                currentId: AppUi.settingsTab
                onActivated: AppUi.settingsTab = tabId
            }

            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                color: SgsTheme.color.goldDim
            }
        }

        // 右：内容区（只有本层有外框；tab 页内部不再套外框）
        GiltFrame {
            width: parent.width - Layout.tabRailW(root.width) - Layout.tabRailGap(root.width)
            height: parent.height
            clipContent: true

            Flickable {
                id: scroller
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.margins: SgsTheme.size("gapLg")
                clip: true
                contentWidth: width
                // ★内容列预留滚动条 gutter：否则自绘条会压在文字右端（用户实测「滚动条遮挡」）
                contentHeight: paneCol.implicitHeight
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds

                Column {
                    id: paneCol
                    width: scroller.width - SgsTheme.size("scrollBarW") - SgsTheme.size("gapSm")
                    spacing: SgsTheme.size("gapMd")

                    // ================= 音频（首页音量按钮已并入这里） =================
                    Column {
                        id: audioPane
                        visible: AppUi.settingsTab === "audio"
                        width: parent.width
                        spacing: SgsTheme.size("gapSm")

                        Text {
                            text: "音频"
                            color: SgsTheme.color.gold
                            font.pixelSize: SgsTheme.font.title
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "首页不再单独放音量按钮；三组音量与静音统一在本页设置。拖动滑块即时生效。"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }

                        Row {
                            spacing: SgsTheme.size("gapMd")
                            SgsSwitch {
                                checked: SgsAudio.muteAll
                                onToggled: SgsAudio.muteAll = checked
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: SgsAudio.muteAll ? "全部静音（背景音乐 / 音效 / 语音）" : "未静音"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                        }

                        Repeater {
                            model: [
                                { label: "背景音乐", key: "bgm", value: SgsAudio.volumeBgm },
                                { label: "音效", key: "sfx", value: SgsAudio.volumeSfx },
                                { label: "语音", key: "voice", value: SgsAudio.volumeVoice }
                            ]
                            delegate: Row {
                                spacing: SgsTheme.size("gapMd")
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: SgsTheme.size("gapXl") * 3
                                    text: String(modelData.label)
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    // ★宽度不依赖 Row 自身宽度：Row 宽度由子项撑开，
                                    //   写 parent.width - x 会与"子项决定父宽"形成绑定循环。
                                    width: Math.min(root.width * 0.34, SgsTheme.size("tooltipMaxWidth"))
                                    height: Math.max(2, Math.round(SgsTheme.size("barHeight") * 0.6))
                                    radius: height * 0.5
                                    color: SgsTheme.color.bgControl

                                    Rectangle {
                                        width: parent.width * Number(modelData.value)
                                        height: parent.height
                                        radius: parent.radius
                                        color: SgsTheme.color.gold
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            var v = Math.max(0.0, Math.min(1.0, mouse.x / width));
                                            if (modelData.key === "bgm") SgsAudio.volumeBgm = v;
                                            else if (modelData.key === "sfx") SgsAudio.volumeSfx = v;
                                            else SgsAudio.volumeVoice = v;
                                        }
                                    }
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Math.round(Number(modelData.value) * 100) + "%"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                            }
                        }

                        // ★11.3 语音字幕开关（控制 subtitles.json 是否显示）
                        Row {
                            spacing: SgsTheme.size("gapMd")
                            SgsSwitch {
                                checked: SgsAudio.subtitlesEnabled
                                onToggled: SgsAudio.subtitlesEnabled = checked
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: SgsAudio.subtitlesEnabled
                                      ? "语音字幕：开（显示 subtitles.json 台词）"
                                      : "语音字幕：关（只播语音、不显示台词）"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                        }

                        // ★11.3：没有任何 BGM 文件时必须显式提示「未提供背景音乐」，
                        //   而不是让用户以为音量条坏了。缺失时 BGM 静默（3.9.4）。
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            visible: !SgsAudio.bgmProvided
                            text: "未提供背景音乐：audio/bgm 下未找到任何 BGM 文件，"
                                  + "BGM 保持静默（音效 / 语音不受影响，放入 *.ogg 后重启生效）"
                            color: SgsTheme.color.semanticWarning
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }

                    // ================= 画面 =================
                    Column {
                        id: videoPane
                        visible: AppUi.settingsTab === "video"
                        width: parent.width
                        spacing: SgsTheme.size("gapSm")

                        Text {
                            text: "画面"
                            color: SgsTheme.color.gold
                            font.pixelSize: SgsTheme.font.title
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "当前主题：" + SgsTheme.themeName
                                  + "　可用：" + (root.themes && root.themes.length > 0
                                                ? root.themes.join(" / ") : "—")
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                        }

                        // ★11.3 配色预览卡：取 3.8.6 的 bg.base / gold / card.paper 三色
                        //   （不是八色大杂烩——预览卡只用于一眼确认"底色 / 主金 / 牌面"是否协调）
                        Row {
                            spacing: SgsTheme.size("gapLg")
                            Repeater {
                                model: [
                                    { swatch: SgsTheme.color.bgBase, label: "bg.base" },
                                    { swatch: SgsTheme.color.gold, label: "gold" },
                                    { swatch: SgsTheme.color.cardPaper, label: "card.paper" }
                                ]
                                delegate: Column {
                                    spacing: SgsTheme.size("gapXs")
                                    Rectangle {
                                        width: SgsTheme.size("badgeSize") * 2.2
                                        height: width
                                        radius: SgsTheme.radius.sm
                                        color: modelData.swatch
                                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                                        border.color: SgsTheme.color.goldDim
                                    }
                                    Text {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: modelData.label
                                        color: SgsTheme.color.textDim
                                        font.pixelSize: SgsTheme.font.caption
                                    }
                                }
                            }
                        }

                        SgsComboBox {
                            width: parent.width * 0.5
                            items: root.themes && root.themes.length > 0 ? root.themes : [SgsTheme.themeName]
                            currentIndex: Math.max(0, (root.themes ? root.themes.indexOf(SgsTheme.themeName) : 0))
                            onActivated: {
                                var t = root.themes && root.themes.length > 0
                                        ? root.themes[index] : SgsTheme.themeName;
                                if (SgsTheme.loadTheme(String(t))) AppUi.toast("已切换主题：" + t);
                                else AppUi.toast("主题切换失败：" + t);
                            }
                        }

                        Row {
                            spacing: SgsTheme.size("gapMd")
                            SgsSwitch {
                                checked: SgsTheme.reduceMotion
                                onToggled: SgsTheme.reduceMotion = checked
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "减少动效（所有时长归零，只保留状态变化，几何不变）"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                        }

                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "当前视口：" + Math.round(root.width) + " × " + Math.round(root.height)
                                  + "　缩放因子 s = " + SgsTheme.scaleFactor.toFixed(2)
                                  + "（设计基准 1280×800，最小 1024×640）"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "高 DPI 由启动时的 AA_EnableHighDpiScaling 决定；如需强制缩放，"
                                  + "启动前设置环境变量 QT_SCALE_FACTOR（1 / 1.25 / 1.5 / 2）"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "外部皮肤目录：设置环境变量 SGS_ART_DIR 指向含 theme/ images/ audio/ 的目录，"
                                  + "优先级高于安装目录 share/sanguosha/"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }

                    // ================= 录像 =================
                    Column {
                        id: replayPane
                        visible: AppUi.settingsTab === "replay"
                        width: parent.width
                        spacing: SgsTheme.size("gapSm")

                        Text {
                            text: "录像"
                            color: SgsTheme.color.gold
                            font.pixelSize: SgsTheme.font.title
                        }
                        Row {
                            spacing: SgsTheme.size("gapMd")
                            SgsSwitch {
                                checked: gameClient.recordEnabled
                                onToggled: gameClient.recordEnabled = checked
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: gameClient.recordEnabled ? "开局自动录制" : "不录制"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "录像落盘目录：" + gameClient.recordDir()
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "查看录像请走「录像」入口：先选文件，再进回放页播放。"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        GiltButton {
                            text: "打开录像列表"
                            pixelSize: SgsTheme.font.caption
                            onClicked: AppUi.openDialog("ReplaySelect", {})
                        }
                    }

                    // ================= 连接 =================
                    Column {
                        id: connPane
                        visible: AppUi.settingsTab === "connection"
                        width: parent.width
                        spacing: SgsTheme.size("gapSm")

                        Text {
                            text: "连接"
                            color: SgsTheme.color.gold
                            font.pixelSize: SgsTheme.font.title
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "当前服务器：" + (SgsServerConfig.currentName.length > 0
                                                  ? SgsServerConfig.currentName : "—")
                                  + "　·　" + (gameClient.connected ? "已连接" : "未连接")
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "连接默认值："
                                  + (root.connEntry && root.connEntry.host !== undefined
                                     ? (String(root.connEntry.host) + ":" + String(root.connEntry.port)
                                        + (String(root.connEntry.transport) === "ws"
                                           ? "　·　WebSocket" : "　·　TCP"))
                                     : "—（尚未选择服务器）")
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "用户态配置：" + SgsServerConfig.userPath
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "外部资源目录（SGS_ART_DIR/theme）："
                                  + (SgsThemeStore.externalDir.length > 0
                                     ? SgsThemeStore.externalDir
                                     : "未设置（回落安装目录 share/sanguosha/theme）")
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                            elide: Text.ElideMiddle
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "窗口 / 缩放：设计基准 1280×800，最小可用 1024×640；"
                                  + "当前 " + Math.round(root.width) + " × " + Math.round(root.height)
                                  + "，缩放因子 s = " + SgsTheme.scaleFactor.toFixed(2)
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "心跳间隔与超时由服务端配置决定，客户端不提供覆盖项（12.2 配置一致性红线）"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Row {
                            spacing: SgsTheme.size("gapSm")
                            // ★11.3 服务器列表入口：与 4.5.1 共用同一个 servers.json，
                            //   设置页不另存一份服务器条目（只借道 ServerSelectPage 的
                            //   添加 / 编辑 / 删除 / 重新读取配置）。
                            GiltButton {
                                text: "管理服务器列表"
                                primary: false
                                pixelSize: SgsTheme.font.caption
                                onClicked: {
                                    AppUi.subPageReturn = AppUi.subPage;
                                    AppUi.openSubPage("pages/ServerSelectPage.qml");
                                }
                            }
                            GiltButton {
                                text: "重新读取配置"
                                pixelSize: SgsTheme.font.caption
                                onClicked: {
                                    SgsServerConfig.reload();
                                    AppUi.toast("已重新读取服务器配置");
                                }
                            }
                            GiltButton {
                                text: "切换服务器"
                                primary: false
                                pixelSize: SgsTheme.font.caption
                                onClicked: {
                                    AppUi.openDialog("Confirm", {
                                        title: "切换服务器",
                                        text: "切换服务器将退出当前登录并断开连接，返回服务器选择页。是否继续？",
                                        okText: "退出并返回",
                                        danger: true,
                                        onOk: function() {
                                            AppUi.closeSubPage();
                                            AppUi.resetLocalState();
                                            // ★2026-11-16 用户红线：切换服务器
                                            //   **先执行退出登录**（0x0004 吊销服务端
                                            //   会话、清缓存凭据），再断开连接回服务器
                                            //   连接页。修复前只断连不退账号。
                                            //   顺序安全性：SDK logout 走
                                            //   sendGameMessage 同步写，紧接的
                                            //   disconnectFromHost 会先冲刷写缓冲。
                                            gameClient.logout();
                                            gameClient.disconnectFromServer();
                                        }
                                    });
                                }
                            }
                        }
                    }

                    // ================= 账号安全（账号与安全的**唯一**承载处） =================
                    // ★2026-11-13 第二轮用户定稿：账号相关只留这一处——
                    //   账号信息（昵称 / 积分 / 账号 ID / 服务器）+ 修改密码 + 退出登录。
                    //   ★2026-11-16 用户定稿：「切换服务器」移出本页（只留连接页一处，
                    //   且先退出登录再断连），本页不再出现切换服务器按钮。
                    //   玩家资料页不再保留任何账号内容；首页也不再放「退出登录」。
                    Column {
                        id: accountPane
                        visible: AppUi.settingsTab === "account"
                        width: parent.width
                        spacing: SgsTheme.size("gapMd")

                        Text {
                            text: "账号与安全"
                            color: SgsTheme.color.gold
                            font.pixelSize: SgsTheme.font.title
                        }

                        // ---- 账号信息（只显示协议真有的字段，不编造等级 / 称号）----
                        // ★行高按字号算（body × 1.55）+ gapSm 间隔：旧版 gapXs(2dp) 把四行压成一坨，
                        //   实测读起来像一段密集小字，不像窗体里的键值表。
                        Column {
                            spacing: SgsTheme.size("gapSm")
                            readonly property real infoRowH: Math.round(SgsTheme.font.body * 1.55)

                            Row {
                                width: accountPane.width
                                height: parent.infoRowH
                                spacing: SgsTheme.size("gapMd")
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: root.formLabelW
                                    text: "账号"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - root.formLabelW - parent.spacing
                                    elide: Text.ElideRight
                                    text: gameClient.myNickname.length > 0
                                          ? gameClient.myNickname : "未设置昵称"
                                    color: gameClient.myNickname.length > 0
                                           ? SgsTheme.color.goldBright : SgsTheme.color.semanticDanger
                                    font.pixelSize: SgsTheme.font.body
                                }
                            }
                            Row {
                                width: accountPane.width
                                height: parent.infoRowH
                                spacing: SgsTheme.size("gapMd")
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: root.formLabelW
                                    text: "积分"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String(gameClient.myScore)
                                    color: SgsTheme.color.gold
                                    font.pixelSize: SgsTheme.font.numeric
                                }
                            }
                            Row {
                                width: accountPane.width
                                height: parent.infoRowH
                                spacing: SgsTheme.size("gapMd")
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: root.formLabelW
                                    text: "账号 ID"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - root.formLabelW - parent.spacing
                                    elide: Text.ElideRight
                                    text: (root.accountInfo && root.accountInfo.player_id !== undefined)
                                          ? String(root.accountInfo.player_id) : "—"
                                    color: SgsTheme.color.textMain
                                    font.pixelSize: SgsTheme.font.body
                                }
                            }
                            Row {
                                width: accountPane.width
                                height: parent.infoRowH
                                spacing: SgsTheme.size("gapMd")
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: root.formLabelW
                                    text: "服务器"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - root.formLabelW - parent.spacing
                                    elide: Text.ElideRight
                                    text: SgsServerConfig.currentName.length > 0
                                          ? SgsServerConfig.currentName : "—"
                                    color: SgsTheme.color.textMain
                                    font.pixelSize: SgsTheme.font.body
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            color: SgsTheme.color.goldDim
                        }

                        // ---- 修改密码（行业标准窗体布局：标签列对齐 + 输入框等宽）----
                        Text {
                            text: "修改密码"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "改密成功后服务端会吊销登录凭证，必须重新登录（F-06）"
                                  + (gameClient.inGame ? "　★对局中不可改密" : "")
                            color: gameClient.inGame ? SgsTheme.color.semanticDanger
                                                     : SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }

                        Row {
                            spacing: SgsTheme.size("gapMd")
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: root.formLabelW
                                elide: Text.ElideRight
                                text: "旧密码"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                            SgsTextField {
                                id: fPwdOld
                                width: root.formFieldW
                                echoPassword: true
                                placeholder: "输入当前密码"
                                tabNext: fPwdNew.input
                            }
                        }
                        Row {
                            spacing: SgsTheme.size("gapMd")
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: root.formLabelW
                                elide: Text.ElideRight
                                text: "新密码"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                            SgsTextField {
                                id: fPwdNew
                                width: root.formFieldW
                                echoPassword: true
                                placeholder: "输入新密码"
                                tabNext: fPwdNew2.input
                            }
                        }
                        Row {
                            spacing: SgsTheme.size("gapMd")
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: root.formLabelW
                                elide: Text.ElideRight
                                text: "确认密码"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.body
                            }
                            SgsTextField {
                                id: fPwdNew2
                                width: root.formFieldW
                                echoPassword: true
                                placeholder: "再次输入新密码"
                                onAccepted: root.submitPassword()
                            }
                        }

                        Row {
                            spacing: SgsTheme.size("gapSm")
                            GiltButton {
                                text: root.submitting ? "提交中…" : "确认修改"
                                enabled: !root.submitting && !gameClient.inGame
                                onClicked: root.submitPassword()
                            }
                        }

                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            visible: root.statusText.length > 0
                            text: root.statusText
                            color: SgsTheme.color.textDanger
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "密码规则由服务端校验（10003–10007 等失败码会原样提示）；"
                                  + "客户端不做本地强度判断，避免出现两套规则"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }

                        Rectangle {
                            width: parent.width
                            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            color: SgsTheme.color.goldDim
                        }

                        // ---- 会话操作：退出登录（从首页与资料页收拢到此处）----
                        // ★2026-11-16：「切换服务器」不在本页（连接页唯一入口，
                        //   先退出登录再断连），此处只留退出登录。
                        Text {
                            text: "会话"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.WordWrap
                            text: "首页与玩家资料页不再放账号操作入口——退出登录只在本页一处；切换服务器在「连接」页。"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Row {
                            spacing: SgsTheme.size("gapSm")
                            GiltButton {
                                text: "退出登录"
                                primary: false
                                danger: true
                                pixelSize: SgsTheme.font.caption
                                onClicked: {
                                    AppUi.openDialog("Confirm", {
                                        title: "退出登录",
                                        text: "将退出当前账号并回到登录页，之后需要重新输入账号密码。是否继续？",
                                        okText: "退出登录",
                                        danger: true,
                                        onOk: function() {
                                            AppUi.closeSubPage();
                                            AppUi.resetLocalState();
                                            gameClient.logout();
                                        }
                                    });
                                }
                            }
                        }
                    }
                }
            }

            // 可视滚动条：只占预留 gutter，不压内容
            SgsScrollBar {
                flickable: scroller
                vertical: true
                anchors.right: scroller.right
                anchors.top: scroller.top
                anchors.bottom: scroller.bottom
            }
        }
    }

    StatusBar {
        id: status
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }
}
