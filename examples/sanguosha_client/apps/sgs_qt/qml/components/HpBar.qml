// qml/components/HpBar.qml —— 勾玉血条（UI 方案书 8.2.1 / 3.2 F-25，零位图）
//
// ★血量上限可能 >4（如 5 血武将），必须按 maxHp 动态数量，**禁止写死 4 格**（V3-6）。
// ★8.2.1「勾玉血槽与手牌数的官方样式」：勾玉是**上尖下圆的水滴形**（Shape 自绘路径），
//   不是方块条、也不是 45° 旋转的方角菱形 —— 原实现用 `Rectangle{rotation:45}`，
//   V8-38 的「朱红水滴形非方块」判据因此不成立。实心 1dp 高光 + 空心 1dp gold.dim 描边。
// ★主公整槽外加 1dp `gold.bright` 金框（`isLord`）。
// ★护甲位预留：armor > 0 时在勾玉右侧追加菱形护甲单元。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    property int hp: 0
    property int maxHp: 0
    property int armor: 0
    // 8.11.1：主公血槽整槽加金色外框（原实现完全没有该外框）
    property bool isLord: false
    property real unitSize: SgsTheme.size("hpUnit")
    // ★8.2.1：勾玉间距 4dp（原默认取 gapXs=2dp，勾玉挤在一起像一条色带）
    property real unitGap: SgsTheme.dp(4)

    implicitWidth: row.implicitWidth
    implicitHeight: unitSize

    // 主公整槽金框（1dp gold.bright，内缩 1dp 避免压住首末枚勾玉）
    Rectangle {
        visible: root.isLord
        x: -1
        y: -1
        width: row.implicitWidth + 2
        height: root.unitSize + 2
        color: "transparent"
        radius: SgsTheme.radius.hair
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
    }

    Row {
        id: row
        spacing: root.unitGap

        // 体力勾玉：按 maxHp 动态生成
        Repeater {
            model: Math.max(0, root.maxHp)
            Item {
                width: root.unitSize
                height: root.unitSize

                // ① 空心底板（暗褐 + gold.dim 描边），恒在
                Shape {
                    anchors.fill: parent
                    ShapePath {
                        strokeColor: SgsTheme.color.goldDim
                        strokeWidth: 1
                        fillColor: SgsTheme.color.hpEmpty
                        startX: root.unitSize * 0.5
                        startY: 0
                        PathCubic {
                            x: root.unitSize * 0.5; y: root.unitSize
                            control1X: root.unitSize * 0.98; control1Y: root.unitSize * 0.22
                            control2X: root.unitSize * 1.00; control2Y: root.unitSize * 0.76
                        }
                        PathCubic {
                            x: root.unitSize * 0.5; y: 0
                            control1X: 0; control1Y: root.unitSize * 0.76
                            control2X: root.unitSize * 0.02; control2Y: root.unitSize * 0.22
                        }
                    }
                }

                // ② 实心层（朱红）：满血恒亮，掉血时 240ms 淡出（3.8.3 逐枚过渡）
                Shape {
                    anchors.fill: parent
                    opacity: index < root.hp ? 1.0 : 0.0
                    Behavior on opacity {
                        NumberAnimation {
                            duration: SgsTheme.anim.turn
                            easing.type: Easing.OutQuad
                        }
                    }
                    ShapePath {
                        strokeColor: SgsTheme.color.goldDim
                        strokeWidth: 1
                        fillColor: SgsTheme.color.hpFull
                        startX: root.unitSize * 0.5
                        startY: 0
                        PathCubic {
                            x: root.unitSize * 0.5; y: root.unitSize
                            control1X: root.unitSize * 0.98; control1Y: root.unitSize * 0.22
                            control2X: root.unitSize * 1.00; control2Y: root.unitSize * 0.76
                        }
                        PathCubic {
                            x: root.unitSize * 0.5; y: 0
                            control1X: 0; control1Y: root.unitSize * 0.76
                            control2X: root.unitSize * 0.02; control2Y: root.unitSize * 0.22
                        }
                    }
                }

                // ③ 1dp 高光（左上斜向短笔，纯 Rectangle，零位图）
                Rectangle {
                    visible: index < root.hp
                    x: root.unitSize * 0.28
                    y: root.unitSize * 0.30
                    width: Math.max(1, Math.round(root.unitSize * 0.10))
                    height: Math.max(2, Math.round(root.unitSize * 0.34))
                    radius: width * 0.5
                    rotation: -22
                    color: SgsTheme.color.textMain
                    opacity: 0.34
                }
            }
        }

        // 护甲位（预留）：单独一种形态，与体力勾玉视觉可区分
        Repeater {
            model: Math.max(0, root.armor)
            Item {
                width: SgsTheme.size("hpUnitArmor")
                height: root.unitSize

                Rectangle {
                    anchors.centerIn: parent
                    width: SgsTheme.size("hpUnitArmor")
                    height: width
                    radius: SgsTheme.radius.sm
                    color: "transparent"
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: SgsTheme.color.goldBright
                }
            }
        }
    }
}
