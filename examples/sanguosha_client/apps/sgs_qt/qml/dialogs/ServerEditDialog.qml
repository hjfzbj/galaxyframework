// qml/dialogs/ServerEditDialog.qml —— 服务器条目增 / 改（UI 方案书 4.5.1 底部折叠区）
//
// args = { mode: "add"|"edit", id, name, alias, host, port, wsHost, wsPort, transport }
// ★字段校验一律交给 SgsServerConfig（C++）：QML 不自造规则，只把 error 逐项红字显示。
//   依据 4.5.1「校验失败在表单内逐项红字提示，不写文件」。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root
    property var args: ({})
    property string formError: ""
    // 逐项红字（4.5.1「校验失败在表单内逐项红字提示」）：按 C++ 错误串关键词路由到字段
    property string errName: ""
    property string errHost: ""
    property string errPort: ""
    property string errWs: ""

    function _num(v, def) {
        var n = parseInt(v, 10);
        return isNaN(n) ? def : n;
    }

    function routeError(err) {
        root.formError = err;
        root.errName = ""; root.errHost = ""; root.errPort = ""; root.errWs = "";
        var e = String(err);
        if (e.indexOf("显示名") >= 0) root.errName = e;
        else if (e.indexOf("host") >= 0) root.errHost = e;
        else if (e.indexOf("wsPort") >= 0) root.errWs = e;
        else if (e.indexOf("port") >= 0) root.errPort = e;
        else if (e.indexOf("transport") >= 0) root.errWs = e;
    }

    GiltFrame {
        id: frame
        anchors.centerIn: parent
        width: Layout.dialogW(parent.width)
        // ★高度 = min(内容高, 可用高)：字段多 + 字号放大后，固定按内容撑高会在
        //   1024×640 这类小视口里把「保存/取消」顶到窗口外。超高时内部滚动。
        height: Math.min(col.implicitHeight + SgsTheme.size("gapXl") * 2, parent.height)

        Flickable {
            id: body
            anchors.fill: parent
            contentWidth: width
            contentHeight: col.implicitHeight + SgsTheme.size("gapLg") * 2
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick

            Column {
                id: col
                x: 0
                y: SgsTheme.size("gapLg")
                width: body.width
                spacing: SgsTheme.size("gapSm")

                PlaqueTitle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.args.mode === "edit" ? "编辑服务器" : "添加服务器"
                }

                Text {
                    width: parent.width
                    text: "服务器显示名（登录页只显示此名，不暴露 host/port）"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                    wrapMode: Text.WordWrap
                }
                SgsTextField { id: fName;  width: parent.width; placeholder: "如：官渡之战·一服" }
                Text {
                    width: parent.width
                    visible: root.errName.length > 0
                    text: root.errName
                    color: SgsTheme.color.textDanger
                    font.pixelSize: SgsTheme.font.caption
                    wrapMode: Text.WordWrap
                }

                Text {
                    width: parent.width
                    text: "别名说明（可选）"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                }
                SgsTextField { id: fAlias; width: parent.width; placeholder: "如：2区/6区 合并" }

                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    SgsTextField { id: fHost; width: parent.width * 0.66; placeholder: "IPv4 或域名" }
                    SgsTextField { id: fPort; width: parent.width - fHost.width - SgsTheme.size("gapMd"); placeholder: "端口" }
                }
                Text {
                    width: parent.width
                    visible: root.errHost.length > 0 || root.errPort.length > 0
                    text: (root.errHost.length > 0 ? root.errHost : "")
                          + (root.errHost.length > 0 && root.errPort.length > 0 ? "\n" : "")
                          + (root.errPort.length > 0 ? root.errPort : "")
                    color: SgsTheme.color.textDanger
                    font.pixelSize: SgsTheme.font.caption
                    wrapMode: Text.WordWrap
                }

                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    SgsTextField { id: fWsHost; width: parent.width * 0.66; placeholder: "wsHost（空=回落 host）" }
                    SgsTextField { id: fWsPort; width: parent.width - fWsHost.width - SgsTheme.size("gapMd"); placeholder: "wsPort（0=回落）" }
                }
                Text {
                    width: parent.width
                    visible: root.errWs.length > 0
                    text: root.errWs
                    color: SgsTheme.color.textDanger
                    font.pixelSize: SgsTheme.font.caption
                    wrapMode: Text.WordWrap
                }

                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    SgsRadioButton { id: rTcp; text: "tcp"; checked: true; onToggled: if (checked) rWs.checked = false }
                    SgsRadioButton { id: rWs;  text: "ws";  onToggled: if (checked) rTcp.checked = false }
                }

                Text {
                    width: parent.width
                    visible: root.formError.length > 0
                    text: root.formError
                    color: SgsTheme.color.textDanger
                    font.pixelSize: SgsTheme.font.caption
                    wrapMode: Text.WordWrap
                }

                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: SgsTheme.size("gapLg")

                    GiltButton {
                        text: "保存"
                        onClicked: {
                            var m = {
                                id: root.args.id ? String(root.args.id) : "",
                                name: fName.text,
                                alias: fAlias.text,
                                host: fHost.text,
                                port: root._num(fPort.text, 0),
                                wsHost: fWsHost.text,
                                wsPort: root._num(fWsPort.text, 0),
                                transport: rWs.checked ? "ws" : "tcp"
                            };
                            var err = SgsServerConfig.upsertServer(m);
                            if (err && err.length > 0) {
                                root.routeError(err);      // 逐项红字
                                return;
                            }
                            AppUi.closeDialog();
                            AppUi.toast("服务器配置已保存（用户态文件）");
                        }
                    }
                    GiltButton {
                        text: "取消"
                        primary: false
                        onClicked: AppUi.closeDialog()
                    }
                }
            }
        }

        // ★超高时内部滚动，但没有滚动条用户看不出还能滚（小视口实测）
        SgsScrollBar {
            flickable: body
            vertical: true
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapXs")
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.bottomMargin: SgsTheme.size("gapSm")
        }
    }

    Component.onCompleted: {
        fName.text = root.args.name ? String(root.args.name) : "";
        fAlias.text = root.args.alias ? String(root.args.alias) : "";
        fHost.text = root.args.host ? String(root.args.host) : "";
        fPort.text = root.args.port ? String(root.args.port) : "7777";
        fWsHost.text = root.args.wsHost ? String(root.args.wsHost) : "";
        fWsPort.text = root.args.wsPort ? String(root.args.wsPort) : "0";
        rWs.checked = root.args.transport === "ws";
        rTcp.checked = !rWs.checked;
        root.formError = "";
    }
}
