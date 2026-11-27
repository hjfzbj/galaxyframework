// qml/pages/ServerSelectPage.qml —— 服务器选择页（UI 方案书 4.5.1）
//
// ★交互主规则：**单击服务器显示名（整行）即发起连接**，不需要二次「进入游戏」确认。
// ★行数据来自 SgsServerConfig（出厂基线 = 安装根 config/servers.json，
//   用户增改删只写用户态文件；页面只显示服务器显示名，不暴露 host/port）。
// ★列表按 lastUsed 倒序（SgsServerConfig.toVariantList 稳定排序）；
//   行尾两枚自绘图标按钮「编辑」「删除」；builtin 删除禁用并显提示；
//   连接中整行转圈且禁用点击、其余行置灰。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt

Item {
    id: root

    property string connectingId: ""
    property bool addOpen: false          // 底部折叠区「添加服务器」
    // ★11.3：从设置页「管理服务器列表」进入时作为子页复用本页（同一份 servers.json、
    //   同一套添加 / 编辑 / 删除 / 重新读取配置），此时禁止"单击整行即连接"——
    //   设置页里的入口只用于管理条目，不能在用户不知情时切掉当前对局连接。
    readonly property bool asSubPage: AppUi.subPage.length > 0

    function leaveManage() {
        if (AppUi.subPageReturn.length > 0) {
            var back = AppUi.subPageReturn;
            AppUi.subPageReturn = "";
            AppUi.openSubPage(back);
        } else {
            AppUi.closeSubPage();
        }
    }

    // ★1.4：解析失败 / 非法条目必须给可见 Toast（SgsServerConfig.reload() 返回中文提示）。
    //   旧实现只把 qWarning 写进控制台，用户看到的是「列表莫名少了几条」。
    Component.onCompleted: {
        var issue = SgsServerConfig.reload();
        if (issue && issue.length > 0) AppUi.toast(issue);
    }

    function connectTo(id) {
        // ★5.2「两层版本校验不通过均阻断重连」：模态框被关掉后也不能再点服务器名重连，
        //   versionBlocked 只在换版本重启后复位（AppUi.qml:47-49）。
        if (AppUi.versionBlocked) return;
        var e = SgsServerConfig.entry(id);
        if (!e || !e.host) return;
        root.connectingId = id;
        SgsServerConfig.markUsed(id);
        gameClient.connectToServer(String(e.host), Number(e.port),
                                   e.wsHost ? String(e.wsHost) : "",
                                   Number(e.wsPort ? e.wsPort : 0),
                                   String(e.transport ? e.transport : "tcp"));
    }

    // lastUsed ISO 串 → 短时间展示
    function shortTime(iso) {
        var s = String(iso ? iso : "");
        if (s.length === 0) return "";
        return s.replace("T", " ").substring(0, 16);
    }

    Connections {
        target: gameClient
        function onConnectedChanged(v) {
            if (!v) return;
            // ★4.5.1 / 1.4：reachable 是「上次连接结果」，成功必须写 true。
            //   旧实现只在失败分支写 false，markReachable(true) 全仓零调用——
            //   在线绿点恒灰，连过的服务器也永远不亮，等于这个控件从未生效。
            if (root.connectingId !== "")
                SgsServerConfig.markReachable(root.connectingId, true);
            root.connectingId = "";
        }
        function onErrorOccurred(code, msg) {
            if (root.connectingId !== "") SgsServerConfig.markReachable(root.connectingId, false);
            root.connectingId = "";
            AppUi.toast(msg);
        }
    }

    InkScene {
        anchors.fill: parent
        seed: 3
        calligraphyText: "选择服务器"
    }

    GiltFrame {
        id: panel
        anchors.centerIn: parent
        width: Layout.panelW(root.width)
        height: Layout.panelH(root.width, root.height)
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            text: "选择服务器"
        }

        Text {
            id: hint
            anchors.top: title.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: SgsTheme.size("gapSm")
            // ★面板内边距：此前漏写，说明文字与金框左右边直接贴边（实测贴框）
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            text: root.asSubPage
                  ? "服务器条目与登录页共用（servers.json）；此处可添加 / 编辑 / 删除 / 重新读取配置，不会自动连接"
                  : "单击服务器名即可连接（账号归属该服务器，不同服务器不互通）"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
            wrapMode: Text.WordWrap
        }

        Text {
            id: cfgPath
            anchors.top: hint.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            // ★4.5.1「当前配置路径」= 四级读取**实际命中**的文件，不是写回目标：
            //   设了 SGS_CONFIG_DIR 但该目录缺文件时，旧文案会指向一个不存在的路径。
            text: "配置：" + (SgsServerConfig.activePath.length > 0
                             ? SgsServerConfig.activePath : SgsServerConfig.userPath)
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
            elide: Text.ElideMiddle
        }

        Row {
            id: toolRow
            anchors.top: cfgPath.bottom
            anchors.left: parent.left
            anchors.topMargin: SgsTheme.size("gapMd")
            anchors.leftMargin: SgsTheme.size("gapLg")
            spacing: SgsTheme.size("gapSm")

            // 「重新读取配置」文字按钮（外部改 JSON 后点此生效，不重启）
            Text {
                id: reloadBtn
                anchors.verticalCenter: parent.verticalCenter
                text: "重新读取配置"
                color: reloadMouse.containsMouse ? SgsTheme.color.goldBright : SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
                font.underline: reloadMouse.containsMouse
                MouseArea {
                    id: reloadMouse
                    anchors.fill: parent
                    anchors.margins: -4
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        var issue = SgsServerConfig.reload();
                        AppUi.toast(issue && issue.length > 0
                                    ? issue : "已重新读取服务器配置");
                    }
                }
            }
        }

        ListView {
            id: list
            anchors.top: toolRow.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: addArea.top
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.bottomMargin: SgsTheme.size("gapSm")
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            clip: true
            spacing: SgsTheme.size("gapXs")
            model: SgsServerConfig.servers

            delegate: Rectangle {
                id: rowItem
                readonly property var e: model.item
                readonly property bool selected: SgsServerConfig.currentId === String(e.id)
                readonly property bool connecting: root.connectingId === String(e.id)
                readonly property bool othersConnecting: root.connectingId !== "" && !connecting
                width: list.width
                height: SgsTheme.font.body * 3.6
                radius: SgsTheme.radius.sm
                color: SgsTheme.color.bgControl
                // 连接中：其余行置灰（4.5.1 状态）
                opacity: othersConnecting ? 0.45 : 1.0
                Behavior on opacity { NumberAnimation { duration: 120 } }
                border.width: (rowMouse.containsMouse || selected)
                              ? Math.max(1, Math.round(SgsTheme.size("borderThick")))
                              : Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: (rowMouse.containsMouse || selected)
                              ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                // ★整行点击必须**先声明**（在编辑 / 删除按钮之下），否则会盖住按钮
                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: root.connectingId === "" && !AppUi.versionBlocked && !root.asSubPage
                    cursorShape: root.asSubPage ? Qt.ArrowCursor : Qt.PointingHandCursor
                    onClicked: root.connectTo(String(rowItem.e.id))
                }

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapMd")
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: SgsTheme.size("gapSm")

                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        Text {
                            text: String(rowItem.e.name)
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                        }
                        Text {
                            visible: String(rowItem.e.alias ? rowItem.e.alias : "").length > 0
                                     || String(rowItem.e.lastUsed ? rowItem.e.lastUsed : "").length > 0
                            text: (String(rowItem.e.alias ? rowItem.e.alias : "")
                                   + (String(rowItem.e.lastUsed ? rowItem.e.lastUsed : "").length > 0
                                      ? (String(rowItem.e.alias ? rowItem.e.alias : "").length > 0 ? " · " : "")
                                        + "上次 " + root.shortTime(rowItem.e.lastUsed) : ""))
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }
                }

                Row {
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.size("gapSm")
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: SgsTheme.size("gapXs")

                    SgsBusyIndicator {
                        visible: rowItem.connecting
                        diameter: SgsTheme.size("badgeSize")
                    }

                    // ★右侧在线绿点（4.5.1：右侧绿点取 reachable）
                    Rectangle {
                        width: Math.round(SgsTheme.size("gapSm") * 1.6)
                        height: width
                        radius: width * 0.5
                        anchors.verticalCenter: parent.verticalCenter
                        color: rowItem.e.reachable ? SgsTheme.color.semanticOnline
                                                   : SgsTheme.color.semanticDisabled
                    }

                    // 行尾自绘图标按钮：编辑 / 删除（命中区 ≥24dp）
                    Rectangle {
                        id: editBtn
                        width: SgsTheme.dp(26)
                        height: width
                        radius: SgsTheme.radius.sm
                        color: editMouse.containsMouse ? SgsTheme.color.goldDim : "transparent"
                        border.width: 1
                        border.color: SgsTheme.color.goldDim
                        Text {
                            anchors.centerIn: parent
                            text: "✎"          // 自绘字形，零位图
                            color: SgsTheme.color.textGold
                            font.pixelSize: SgsTheme.font.caption
                        }
                        MouseArea {
                            id: editMouse
                            anchors.fill: parent
                            anchors.margins: -Math.max(0, (SgsTheme.dp(24) - editBtn.width) / 2)
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: AppUi.openDialog("ServerEdit", {
                                mode: "edit",
                                id: String(rowItem.e.id),
                                name: String(rowItem.e.name),
                                alias: String(rowItem.e.alias ? rowItem.e.alias : ""),
                                host: String(rowItem.e.host),
                                port: Number(rowItem.e.port),
                                wsHost: String(rowItem.e.wsHost ? rowItem.e.wsHost : ""),
                                wsPort: Number(rowItem.e.wsPort ? rowItem.e.wsPort : 0),
                                transport: String(rowItem.e.transport)
                            })
                        }
                    }
                    Rectangle {
                        id: delBtn
                        width: SgsTheme.dp(26)
                        height: width
                        radius: SgsTheme.radius.sm
                        color: rowItem.e.builtin ? "transparent"
                             : (delMouse.containsMouse ? SgsTheme.color.cinnabar : "transparent")
                        opacity: rowItem.e.builtin ? 0.4 : 1.0
                        border.width: 1
                        border.color: SgsTheme.color.semanticDanger
                        Text {
                            anchors.centerIn: parent
                            text: "✕"
                            color: SgsTheme.color.textDanger
                            font.pixelSize: SgsTheme.font.caption
                        }
                        MouseArea {
                            id: delMouse
                            anchors.fill: parent
                            anchors.margins: -Math.max(0, (SgsTheme.dp(24) - delBtn.width) / 2)
                            hoverEnabled: true
                            cursorShape: rowItem.e.builtin ? Qt.ForbiddenCursor
                                                           : Qt.PointingHandCursor
                            onClicked: {
                                // builtin 删除被拒（4.5.1 / V4-25）
                                if (rowItem.e.builtin) {
                                    AppUi.toast("出厂内置服务器不可删除");
                                    return;
                                }
                                var err = SgsServerConfig.removeServer(String(rowItem.e.id));
                                AppUi.toast(err.length > 0 ? err : "已删除（用户态文件）");
                            }
                        }
                    }
                    Text {
                        visible: delMouse.containsMouse && rowItem.e.builtin === true
                        text: "内置不可删"
                        color: SgsTheme.color.textDanger
                        font.pixelSize: SgsTheme.font.caption
                    }
                }
            }

            // 空列表引导见 panel 层（不放进 ListView，避免随内容滚动）
        }

        // 空列表引导（4.5.1 要点：显示引导文案并自动展开「添加服务器」）
        Text {
            visible: SgsServerConfig.servers && SgsServerConfig.servers.count() === 0
            anchors.centerIn: list
            width: list.width * 0.8
            text: "还没有任何服务器条目\n点击下方「添加服务器」创建第一条"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            Component.onCompleted: if (visible) root.addOpen = true
        }

        // ---- 底部折叠区：添加服务器 + 进入上次使用的服务器 ----
        Item {
            id: addArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: addBtn.height + (root.addOpen ? SgsTheme.dp(4) : 0)

            GiltButton {
                id: addBtn
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.leftMargin: SgsTheme.size("gapLg")
                text: root.addOpen ? "添加服务器（表单已展开）" : "添加服务器"
                primary: false
                pixelSize: SgsTheme.font.caption
                // 折叠区「添加服务器」→ ServerEditDialog（4.5.1 底部）
                onClicked: {
                    root.addOpen = true;
                    AppUi.openDialog("ServerEdit", { mode: "add" });
                }
            }
            GiltButton {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.rightMargin: SgsTheme.size("gapLg")
                visible: !root.asSubPage
                text: "进入上次使用的服务器"
                primary: false
                pixelSize: SgsTheme.font.caption
                enabled: SgsServerConfig.lastUsedId().length > 0
                onClicked: root.connectTo(SgsServerConfig.lastUsedId())
            }
        }
    }

    // ★11.3：作为子页（设置 → 管理服务器列表）打开时提供返回；本页原本是路由根页，
    //   没有返回按钮，不给出口会把用户困在服务器列表。
    GiltIconButton {
        visible: root.asSubPage
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: SgsTheme.size("gapLg")
        anchors.rightMargin: SgsTheme.size("gapLg")
        size: SgsTheme.size("iconBtn")
        iconId: "back"
        text: "返回设置"
        z: 10
        onClicked: root.leaveManage()
    }
}
