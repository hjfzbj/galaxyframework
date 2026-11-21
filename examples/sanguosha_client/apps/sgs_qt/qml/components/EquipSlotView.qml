// qml/components/EquipSlotView.qml —— 装备栏（UI 方案书 8.4.1 / 3.2 F-27，零位图）
//
// ★8.4.1 结构：N 个装备**行**占满整列（N 由后端 equipSlots 数组长度决定），每行四段自绘：
//     [ 槽位徽标 ][ 装备中文名（flex，超 6 字省略） ][ 花色点数 ][ 范围 N（仅武器） ]
//   空槽也占位（虚线观感），数量变化不跳动。
// ★首版实现是「5 个小方块横排 + 单字」，只占列顶 30% 高度、且不显示装备名，
//   与 8.4.1 不符（实测整列 70% 空白、槽位字 9px 不可读），本轮按方案书重写。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0

Item {
    id: root

    // 每项：{ slotLabel, nameCn, cardType, range, suit, rank, suitName, rankName }；
    //   空槽用 null 或空对象。★槽数 / 徽标一律来自数据（13.1「新增装备类型/槽位」），
    //   本组件**不写死 5 槽**，有多少项渲染多少行。
    property var slots: []
    // ★8.4.1：行间距 8dp（原默认取 gapSm=4dp，5 行只占列高 70%，底部留 30dp 空白）
    property real rowGap: SgsTheme.dp(8)
    // 兼容旧调用（StyleGallery / 旧 GamePage）：作为徽标边长上限，不再决定行高
    property real slotSize: SgsTheme.size("equipSlotH")

    // 行高按 8.4.1：clamp((H - (N-1)·gap)/N, 24, 34)。★由调用方传入，组件不读自身 height，
    //   否则 implicitHeight ← rowH ← height ← implicitHeight 会形成绑定环。
    property real rowH: SgsTheme.size("equipSlotH")
    // 行数由数据决定（空数组为 0 行）
    readonly property int slotCount: root.slots ? root.slots.length : 0
    // 徽标边长上限仍取主题尺寸，不参与行高计算
    readonly property real badge: Math.min(Math.round(rowH * 0.72),
                                          Math.max(SgsTheme.size("badgeSize"), slotSize))

    implicitWidth: SgsTheme.size("equipSlotW")
    implicitHeight: root.slotCount > 0
                    ? rowH * root.slotCount + rowGap * (root.slotCount - 1) : 0

    Column {
        id: col
        width: root.width
        spacing: root.rowGap

        Repeater {
            model: root.slotCount

            Item {
                id: rowItem
                width: col.width
                height: root.rowH

                readonly property var slotData:
                    (root.slots && index < root.slots.length) ? root.slots[index] : null
                readonly property bool empty: !slotData || !slotData.nameCn
                readonly property int cardType: empty ? -1 : slotData.cardType
                // ★槽位徽标来自后端每槽下发的 slotLabel（空槽也有），组件不内置字表
                readonly property string slotLabel:
                    (slotData && slotData.slotLabel !== undefined)
                    ? String(slotData.slotLabel) : ""
                // ★8.4.1 第 ③ 段：花色用 Unicode 字符（♠♥♣♦）+ 点数，
                //   数据侧 `suit` / `rank` 是整型枚举（G-06/D8-15 已下发）。
                //   原实现拼的是 `suitName + rankName`，而 `rankName` 是
                //   `sgs::to_string(Rank)` 正常、`suitName` 是 `sgs::to_string(Suit)`
                //   → 界面显示 **「SPADE3」**（英文枚举直接上屏，本轮复审确认）。
                readonly property int suitId: empty ? -1 : Number(slotData.suit)
                readonly property int rankId: empty ? 0 : Number(slotData.rank)
                readonly property string suitTxt:
                    (empty || slotData.suit === undefined || slotData.rank === undefined)
                    ? ""
                    : SgsIcons.suitGlyph(rowItem.suitId)
                      + SgsIcons.rankText(rowItem.rankId)
                readonly property bool suitRed: SgsIcons.suitIsRed(rowItem.suitId)

                Rectangle {
                    anchors.fill: parent
                    radius: SgsTheme.radius.sm
                    color: SgsTheme.color.bgControl
                    opacity: rowItem.empty ? 0.55 : 1.0
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: {
                        switch (rowItem.cardType) {
                            case 3: return SgsTheme.color.cardTypeEquip;
                            case 4: return SgsTheme.color.cardTypeEquip;
                            case 5: return SgsTheme.color.cardTypeEquip;
                            case 6: return SgsTheme.color.cardTypeEquip;
                            case 7: return SgsTheme.color.cardTypeEquip;
                            default: return SgsTheme.color.goldDim;
                        }
                    }
                }

                // ★8.4 / 8.4.1：空槽必须是**虚线**占位（原实现是实线 + 半透明，
                //   与「已占槽」的实线框无法区分）。Rectangle 不支持虚线描边，
                //   故用 Shape + DashLine 叠一层；实线底色保持透明。
                Shape {
                    anchors.fill: parent
                    visible: rowItem.empty
                    ShapePath {
                        strokeColor: SgsTheme.color.goldDim
                        strokeWidth: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        strokeStyle: ShapePath.DashLine
                        dashPattern: [3, 3]
                        fillColor: "transparent"
                        startX: rowItem.width - 2
                        startY: 1
                        PathLine { x: 1; y: 1 }
                        PathLine { x: 1; y: rowItem.height - 1 }
                        PathLine { x: rowItem.width - 1; y: rowItem.height - 1 }
                        PathLine { x: rowItem.width - 1; y: 1 }
                    }
                }

                // ① 槽位徽标（单字）
                Rectangle {
                    id: badgeBox
                    anchors.left: parent.left
                    anchors.leftMargin: SgsTheme.size("gapXs")
                    anchors.verticalCenter: parent.verticalCenter
                    width: root.badge
                    height: root.badge
                    radius: SgsTheme.radius.sm
                    color: SgsTheme.color.bgPanel
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    border.color: SgsTheme.color.goldDim

                    Text {
                        anchors.centerIn: parent
                        text: rowItem.slotLabel
                        color: rowItem.empty ? SgsTheme.color.textDim : SgsTheme.color.textGold
                        font.pixelSize: Math.max(SgsTheme.font.caption - 2,
                                                 Math.round(root.badge * 0.62))
                        font.bold: !rowItem.empty
                    }
                }

                // ② 装备中文名（空槽显「—」）
                Text {
                    id: nameTxt
                    anchors.left: badgeBox.right
                    anchors.leftMargin: SgsTheme.size("gapXs")
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(0, parent.width - badgeBox.width - SgsTheme.size("gapXs") * 3
                                       - suitTxt.width - rangeTxt.width)
                    text: rowItem.empty ? "—" : String(rowItem.slotData.nameCn)
                    color: rowItem.empty ? SgsTheme.color.textDim : SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                // ③ 花色点数（数据缺席不显，不造假）
                Text {
                    id: suitTxt
                    anchors.right: rangeTxt.visible ? rangeTxt.left : parent.right
                    anchors.rightMargin: SgsTheme.size("gapXs")
                    anchors.verticalCenter: parent.verticalCenter
                    visible: rowItem.suitTxt.length > 0
                    text: rowItem.suitTxt
                    // 8.4.1：♥♦ 红、♠♣ 黑（第三段「红黑着色」）
                    color: rowItem.suitRed ? SgsTheme.color.cinnabarLight
                                           : SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                    font.bold: true
                }

                // ④ 武器攻击范围（range==0 / 非武器不显，G-14）
                Text {
                    id: rangeTxt
                    anchors.right: parent.right
                    anchors.rightMargin: SgsTheme.size("gapXs")
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !rowItem.empty && rowItem.cardType === 3
                             && rowItem.slotData.range !== undefined && rowItem.slotData.range > 0
                    text: "范围 " + String(rowItem.slotData ? rowItem.slotData.range : 0)
                    color: SgsTheme.color.textGold
                    font.pixelSize: SgsTheme.font.caption
                }
            }
        }
    }
}
