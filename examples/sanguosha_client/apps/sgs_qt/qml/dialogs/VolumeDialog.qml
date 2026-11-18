// qml/dialogs/VolumeDialog.qml —— 音量弹层（UI 方案书 4.5.3 右上功能组「音量」）
//
// ★三组音量（音乐 / 音效 / 语音）+ 静音快捷，全部走 SgsAudioProvider（3.9）。
// ★不新增音频能力、不碰音频文件：只调既有 volumeBgm / volumeSfx / volumeVoice / muteAll。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root
    property var args: ({})

    // 自绘音量滑条（零位图；点击/拖动设置 0..1）
    component VolRow: Column {
        id: vr
        property string label: ""
        property real value: 0.0
        width: parent.width
        spacing: 2

        Row {
            width: parent.width
            Text {
                width: parent.width * 0.3
                text: vr.label
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
            Text {
                text: Math.round(vr.value * 100) + "%"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.caption
            }
        }
        Rectangle {
            id: track
            width: parent.width
            height: SgsTheme.dp(10)
            radius: height * 0.5
            color: SgsTheme.color.bgControl
            border.width: 1
            border.color: SgsTheme.color.goldDim

            Rectangle {
                width: parent.width * vr.value
                height: parent.height
                radius: parent.radius
                color: SgsTheme.color.gold
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                function setFromMouse(mx) {
                    vr.value = Math.max(0, Math.min(1, mx / track.width));
                }
                onPressed: setFromMouse(mouse.x)
                onPositionChanged: if (pressed) setFromMouse(mouse.x)
            }
        }
    }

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
                text: "音量"
            }

            VolRow {
                label: "音乐"
                value: SgsAudio.volumeBgm
                onValueChanged: SgsAudio.volumeBgm = value
            }
            VolRow {
                label: "音效"
                value: SgsAudio.volumeSfx
                onValueChanged: SgsAudio.volumeSfx = value
            }
            VolRow {
                label: "语音"
                value: SgsAudio.volumeVoice
                onValueChanged: SgsAudio.volumeVoice = value
            }

            SgsCheckBox {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "全部静音"
                checked: SgsAudio.muteAll
                onToggled: SgsAudio.muteAll = checked
            }

            GiltButton {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "关闭"
                primary: false
                onClicked: AppUi.closeDialog()
            }
        }
    }
}
