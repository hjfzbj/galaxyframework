// qml/components/StatusMarks.qml —— 状态标记（UI 方案书 3.2 F-33，零位图）
//
// 横置（旋转菱形）/ 翻面（背面纹）/ 托管（齿轮）/ 离线（断链）/ 逃跑（逃跑符）
// 全部 Shape / Rectangle 自绘；可叠加多个，按 SgsIcons.markOrder 固定顺序排列。
import QtQuick 2.15
import Sgs.Theme 1.0

Row {
    id: root

    property bool tied: false
    property bool flipped: false
    property bool trustee: false
    property bool offline: false
    property bool fled: false
    // ★8.8「阵亡后离场」：契约侧 `leftAfterDeath`（game_client.cpp 解析 + 下发）
    //   原来完全没有渲染位 —— 六种状态标记只实现了五种。离场用「空框斜杠」，
    //   与「逃跑」的符形区分（逃跑是脚印式折线）。
    property bool leftAfterDeath: false
    property real markSize: SgsTheme.size("markSize")
    // ★座位卡只有 127dp 宽，右列已被身份徽 / 技能 chips 占满，故状态标记横排在图区左下，
    //   最多同显 maxMarks 枚（真实对局并发上限 3：托管 / 离线 / 逃跑；横置 / 翻面属机制预留）。
    property int maxMarks: 6

    spacing: SgsTheme.size("gapXs")

    // 固定顺序：横置 → 翻面 → 托管 → 离线 → 逃跑 → 阵亡离场
    Repeater {
        model: {
            var out = [];
            if (root.tied) out.push("tied");
            if (root.flipped) out.push("flipped");
            if (root.trustee) out.push("trustee");
            if (root.offline) out.push("offline");
            if (root.fled) out.push("fled");
            if (root.leftAfterDeath) out.push("left");
            return out.slice(0, Math.max(0, root.maxMarks));
        }

        Item {
            width: root.markSize
            height: root.markSize

            // 横置：45° 旋转的菱形（红色系）
            Rectangle {
                visible: modelData === "tied"
                anchors.centerIn: parent
                width: root.markSize * 0.66
                height: width
                rotation: 45
                radius: SgsTheme.radius.hair
                color: SgsTheme.color.cinnabarLight
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.goldDim
            }

            // 翻面：背面纹（实心方块 + 内框）
            Item {
                visible: modelData === "flipped"
                anchors.fill: parent
                Rectangle {
                    anchors.centerIn: parent
                    width: root.markSize * 0.66
                    height: width
                    radius: SgsTheme.radius.hair
                    color: SgsTheme.color.bgControl
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: SgsTheme.color.goldDim
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: root.markSize * 0.34
                    height: width
                    color: SgsTheme.color.goldDim
                }
            }

            // 托管：齿轮字形（字体字符 + 自绘圆环底）
            Item {
                visible: modelData === "trustee"
                anchors.fill: parent
                Rectangle {
                    anchors.centerIn: parent
                    width: root.markSize * 0.66
                    height: width
                    radius: SgsTheme.radius.pill
                    color: SgsTheme.color.bgControl
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: SgsTheme.color.semanticWarning
                }
                Text {
                    anchors.centerIn: parent
                    text: SgsIcons.markTrustee
                    color: SgsTheme.color.semanticWarning
                    font.pixelSize: Math.round(root.markSize * 0.5)
                }
            }

            // 离线：断链（两个错开的小矩形 + 中间缺口）
            Item {
                visible: modelData === "offline"
                anchors.fill: parent
                Rectangle {
                    anchors.centerIn: parent
                    width: root.markSize * 0.66
                    height: Math.max(1, Math.round(root.markSize * 0.18))
                    rotation: 30
                    color: SgsTheme.color.semanticDisabled
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: Math.max(1, Math.round(root.markSize * 0.12))
                    height: root.markSize * 0.66
                    rotation: 30
                    color: SgsTheme.color.bgTable
                }
            }

            // 逃跑：向右箭头（自绘三角 + 短杠）
            Item {
                visible: modelData === "fled"
                anchors.fill: parent
                Rectangle {
                    anchors.centerIn: parent
                    anchors.horizontalCenterOffset: -root.markSize * 0.08
                    width: root.markSize * 0.4
                    height: Math.max(1, Math.round(root.markSize * 0.16))
                    color: SgsTheme.color.semanticDanger
                }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right
                    anchors.rightMargin: root.markSize * 0.12
                    width: root.markSize * 0.2
                    height: width
                    rotation: 45
                    color: SgsTheme.color.semanticDanger
                }
            }

            // 阵亡后离场（8.8 `leftAfterDeath`）：空心方框 + 斜杠（「已离席」符形），
            // 与「逃跑」的实心箭头区分；全部 Rectangle 自绘，零位图、零 ShapeEffect。
            Item {
                visible: modelData === "left"
                anchors.fill: parent
                Rectangle {
                    anchors.centerIn: parent
                    width: root.markSize * 0.62
                    height: width
                    color: "transparent"
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: SgsTheme.color.semanticDisabled
                    radius: SgsTheme.radius.hair
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: root.markSize * 0.66
                    height: Math.max(1, Math.round(root.markSize * 0.12))
                    rotation: -45
                    color: SgsTheme.color.semanticDisabled
                }
            }
        }
    }
}
