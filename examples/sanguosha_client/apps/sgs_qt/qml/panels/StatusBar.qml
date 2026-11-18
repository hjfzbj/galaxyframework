// qml/panels/StatusBar.qml —— 全局状态条（UI 方案书 4.5 页面外框：版本 / 延迟 / 提示，可折叠）
//
// ★只显示游戏层真实拿得到的状态：连接、数据就绪、当前服务器显示名。
//   版本号与延迟需要协议字段，属第 5 章（5.2 两层版本校验），本期不伪造。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0

Item {
    id: root

    implicitHeight: SgsTheme.font.caption * 2

    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.bgBase
        opacity: 0.85
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: SgsTheme.size("gapLg")
        anchors.verticalCenter: parent.verticalCenter
        spacing: SgsTheme.size("gapMd")

        // 在线绿点：reachable 的语义色（4.5.1 / 3.8.6）
        Rectangle {
            width: Math.round(SgsTheme.size("gapSm") * 1.6)
            height: width
            radius: width * 0.5
            anchors.verticalCenter: parent.verticalCenter
            color: gameClient.connected ? SgsTheme.color.semanticOnline
                                        : SgsTheme.color.semanticDisabled
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: gameClient.connected ? "已连接" : "未连接"
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: SgsServerConfig.currentName.length > 0
                  ? "服务器：" + SgsServerConfig.currentName : ""
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
    }

    Text {
        anchors.right: parent.right
        anchors.rightMargin: SgsTheme.size("gapLg")
        anchors.verticalCenter: parent.verticalCenter
        text: gameClient.gameDataReady ? "规则数据就绪" : "规则数据缺失（占位显示）"
        color: gameClient.gameDataReady ? SgsTheme.color.textDim : SgsTheme.color.textDanger
        font.pixelSize: SgsTheme.font.caption
    }

    // ★调试模式（V5-15）：host:port 仅此处可见（业务文案只显示服务器显示名）。
    //   SGS_DEBUG=1 或 --debug 开启；非调试模式整条隐藏、零占位。
    Text {
        visible: sgsDebug === true
        anchors.right: parent.right
        anchors.rightMargin: SgsTheme.size("gapLg") + 120
        anchors.verticalCenter: parent.verticalCenter
        text: {
            if (SgsServerConfig.currentId.length === 0) return "";
            var e = SgsServerConfig.entry(SgsServerConfig.currentId);
            return e && e.host ? (String(e.host) + ":" + Number(e.port)) : "";
        }
        color: SgsTheme.color.textDim
        font.pixelSize: SgsTheme.font.caption
        opacity: 0.7
    }
}
