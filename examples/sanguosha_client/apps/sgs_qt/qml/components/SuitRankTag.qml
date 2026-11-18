// qml/components/SuitRankTag.qml —— 花色点数（UI 方案书 3.2，零位图）
// ★花色符号用字体字符（U+2660/2665/2663/2666），红桃/方片红、黑桃/梅花黑 —— 不是图片。
import QtQuick 2.15
import Sgs.Theme 1.0

Row {
    id: root

    property int suit: 0
    property int rank: 0
    property int pixelSize: SgsTheme.font.card
    property string orientation: "horizontal"   // horizontal / vertical

    spacing: SgsTheme.size("gapXs")

    readonly property color tint: SgsIcons.suitIsRed(root.suit)
                                  ? SgsTheme.color.suitRed
                                  : SgsTheme.color.suitBlack

    Text {
        text: SgsIcons.suitGlyph(root.suit)
        color: root.tint
        font.pixelSize: root.pixelSize
    }

    Text {
        text: SgsIcons.rankText(root.rank)
        color: root.tint
        font.pixelSize: root.pixelSize
        font.bold: true
    }
}
