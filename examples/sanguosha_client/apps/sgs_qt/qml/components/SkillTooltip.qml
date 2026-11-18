// qml/components/SkillTooltip.qml —— 技能全文浮层（UI 方案书 4.5.8 底部「查看技能」/ hover 展开）
//
// ★只读展示 heroSkills(heroId) 的中文 desc 全文（不做截断）；零位图、零 Glow。
// ★既可整卡 hover 时锚定弹出（hover 技能全文），也可由「查看技能」按钮打开选中武将全文。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"

Item {
    id: root

    property string heroId: ""
    property string heroName: ""
    property var skills: []

    // 引用尺寸：跟随父容器（面板内浮层），不写死 px
    visible: root.skills.length > 0

    GiltFrame {
        anchors.fill: parent

        Column {
            anchors.fill: parent
            anchors.margins: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapSm")

            Text {
                width: parent.width
                text: root.heroName.length > 0 ? root.heroName + " · 技能" : "技能"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.title
                horizontalAlignment: Text.AlignHCenter
            }

            Flickable {
                width: parent.width
                height: parent.height - parent.spacing - SgsTheme.font.title * 1.6
                clip: true
                contentHeight: skillCol.implicitHeight
                Column {
                    id: skillCol
                    width: parent.width
                    spacing: SgsTheme.size("gapSm")

                    Repeater {
                        model: root.skills
                        delegate: Column {
                            width: skillCol.width
                            spacing: 2
                            Row {
                                spacing: SgsTheme.size("gapXs")
                                Text {
                                    text: String(modelData.name ? modelData.name : "—")
                                    color: SgsTheme.color.goldBright
                                    font.pixelSize: SgsTheme.font.caption
                                    font.bold: true
                                }
                                Text {
                                    visible: modelData.locked === true
                                    text: "锁定技"
                                    color: SgsTheme.color.textDanger
                                    font.pixelSize: SgsTheme.font.caption
                                }
                                Text {
                                    visible: modelData.lord === true
                                    text: "主公技"
                                    color: SgsTheme.color.textGold
                                    font.pixelSize: SgsTheme.font.caption
                                }
                            }
                            Text {
                                width: parent.width
                                text: String(modelData.desc ? modelData.desc : "")
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }
        }
    }
}
