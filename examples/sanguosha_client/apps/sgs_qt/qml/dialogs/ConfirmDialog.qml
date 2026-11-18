// qml/dialogs/ConfirmDialog.qml —— 通用二次确认（UI 方案书 4.5.5「返回 = 逃跑」必须二次确认）
//
// args = { title, text, okText, danger, onOk }
// ★onOk 由调用方传入函数；本对话框只负责"确认后调一次"，不判断业务。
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
        // 上限 = 对话框层可用高（视口 640 时不会把按钮顶出窗口）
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
                spacing: SgsTheme.size("gapMd")

                PlaqueTitle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.args.title ? root.args.title : "确认"
                }

                Text {
                    width: parent.width
                    text: root.args.text ? root.args.text : ""
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: SgsTheme.size("gapLg")

                    GiltButton {
                        text: root.args.okText ? root.args.okText : "确定"
                        danger: root.args.danger === true
                        onClicked: {
                            var fn = root.args.onOk;
                            AppUi.closeDialog();
                            if (typeof fn === "function") fn();
                        }
                    }
                    GiltButton {
                        text: "取消"
                        primary: false
                        // 4.5.2 A：版本不匹配等阻断型确认框**不提供"仍要继续"**（cancelVisible:false）
                        visible: root.args.cancelVisible !== false
                        onClicked: AppUi.closeDialog()
                    }
                }
            }
        }

        // ★滚动指示：长确认文案（如服务端错误详情）超视口时可滚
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
}
