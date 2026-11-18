// qml/controls/CornerFlourish.qml —— 金框四角角花（UI 方案书 3.8.8，零位图）
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    // 0 左上 / 1 右上 / 2 右下 / 3 左下
    property int corner: 0
    property real armLength: SgsTheme.size("gapLg")
    property real thickness: Math.max(1, Math.round(SgsTheme.size("borderThin")))
    property color tint: SgsTheme.color.gold
    property real tintOpacity: 1.0

    width: armLength + thickness
    height: armLength + thickness

    // 横臂
    Rectangle {
        width: root.armLength
        height: root.thickness
        color: root.tint
        opacity: root.tintOpacity
        x: (root.corner === 1 || root.corner === 2) ? (root.width - root.armLength) : 0
        y: (root.corner === 2 || root.corner === 3) ? (root.height - root.thickness) : 0
    }
    // 竖臂
    Rectangle {
        width: root.thickness
        height: root.armLength
        color: root.tint
        opacity: root.tintOpacity
        x: (root.corner === 1 || root.corner === 2) ? (root.width - root.thickness) : 0
        y: (root.corner === 2 || root.corner === 3) ? (root.height - root.armLength) : 0
    }
    // 角上小方（45° 旋转即菱形角花）
    Rectangle {
        width: Math.round(root.thickness * 2.4)
        height: width
        color: root.tint
        opacity: root.tintOpacity
        rotation: 45
        x: (root.corner === 1 || root.corner === 2) ? (root.width - width * 0.72) : (-width * 0.28)
        y: (root.corner === 2 || root.corner === 3) ? (root.height - height * 0.72) : (-height * 0.28)
    }
}
