// qml/controls/SectionLabel.qml —— 分区小标题（UI 方案书 3.8.5 文字层级，零位图）
import QtQuick 2.15
import Sgs.Theme 1.0

Text {
    color: SgsTheme.color.gold
    font.pixelSize: SgsTheme.font.title
    font.bold: true
    font.letterSpacing: 1
    elide: Text.ElideRight
}
