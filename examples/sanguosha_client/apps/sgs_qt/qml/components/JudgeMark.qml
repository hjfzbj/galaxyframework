// qml/components/JudgeMark.qml —— 判定区标记（UI 方案书 3.2 F-28，零位图）
//
// ★由 judgeArea 的 nameCn 取首字（乐/电/兵），**禁止按 code 硬编码图标**（3.2 备注）。
// 边框色按牌类型（延时锦囊 / 其它）。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string nameCn: ""
    property int cardType: 1          // sgs::CardType，判定区默认延时锦囊
    property real slotSize: SgsTheme.size("equipSlotH")

    implicitWidth: slotSize
    implicitHeight: slotSize

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgControl
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.cardType === 1 ? SgsTheme.color.cardTypeDelay
                                          : SgsTheme.color.cardTypeTrick
    }

    Text {
        anchors.centerIn: parent
        text: SgsIcons.judgeHead(root.nameCn)
        color: SgsTheme.color.textMain
        font.pixelSize: Math.round(root.slotSize * 0.5)
        font.bold: true
    }
}
