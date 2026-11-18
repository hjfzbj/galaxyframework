// qml/components/CardFrame.qml —— 自绘卡牌外框（UI 方案书 3.2 / 3.8.2 / 3.5，零位图）
//
// ★缺图兜底形态：羊皮纸米白底 + 金描边 + 类型色顶栏 + 细回纹底纹；
//   牌名（nameCn）大字居中靠上，下方花色点数与类型名；武器追加「范围 N」。
// ★尺寸与卡图完全一致（调用方用 SgsTheme.ratio.card 算宽高），缺图零跳动。
// ★手牌区同样用本自绘框：牌名 / 花色点数 / 类型名必须可动态渲染，
//   位图会盖掉这些依赖数据的信息。3.6 白名单② 保留为可选扩展，当前未启用。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property string nameCn: ""
    property string code: ""
    property int suit: 0
    property int rank: 0
    property int cardType: 0          // sgs::CardType
    property int weaponRange: 0
    property bool selectable: true
    property bool selected: false
    // 悬停：由调用方（手牌区 8.5 / 选牌面板）置位。
    // ★呼吸只在 hover 时播 2 次，不做常驻循环——20 张手牌同时常驻呼吸会违反
    //   「单帧并发动画组 ≤3」（3.8.3 ③ / 3.7.4 C）。
    property bool hovered: false

    readonly property real cardRatio: SgsTheme.ratio.card
    implicitWidth: SgsTheme.size("cardW")
    implicitHeight: Math.round(implicitWidth / cardRatio)

    // 选中：上浮 12dp + 缩放 1.06（3.8.2）
    y: selected ? -SgsTheme.dp(12) : 0
    scale: selected ? 1.06 : 1.0
    opacity: selectable ? 1.0 : 0.55   // 不可选降饱和至 55%（等价近似）

    Behavior on y { NumberAnimation { duration: SgsTheme.anim.cardSelect; easing.type: Easing.OutQuad } }
    Behavior on scale { NumberAnimation { duration: SgsTheme.anim.cardSelect; easing.type: Easing.OutQuad } }

    readonly property color _typeColor: {
        switch (SgsIcons.cardTypeColorKey(root.cardType)) {
            case "trick": return SgsTheme.color.cardTypeTrick;
            case "delay": return SgsTheme.color.cardTypeDelay;
            case "equip": return SgsTheme.color.cardTypeEquip;
            default: return SgsTheme.color.cardTypeBasic;
        }
    }

    readonly property real _borderW: Math.max(1, Math.round(SgsTheme.size("borderGold")))

    // 3.8.2「可选中：金边呼吸光晕」——两层半透明金边（替代 Glow），仅 hover 时播 2 次
    Rectangle {
        id: breathA
        z: -1
        anchors.fill: face
        anchors.margins: -SgsTheme.size("gapXs")
        radius: face.radius + SgsTheme.size("gapXs")
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
        opacity: 0.15
        visible: root.selectable && !root.selected
    }
    Rectangle {
        id: breathB
        z: -1
        anchors.fill: face
        anchors.margins: -SgsTheme.size("gapSm")
        radius: face.radius + SgsTheme.size("gapSm")
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
        opacity: 0.15
        visible: root.selectable && !root.selected
    }

    // 3.8.2「已选中：外发光」——两层静态半透明金框，不跑动画（零 FBO、零常驻开销）
    Rectangle {
        z: -1
        anchors.fill: face
        anchors.margins: -SgsTheme.size("gapSm")
        radius: face.radius + SgsTheme.size("gapSm")
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
        border.color: SgsTheme.color.goldBright
        opacity: 0.28
        visible: root.selected
    }

    SequentialAnimation {
        id: breathAnim
        loops: 2
        NumberAnimation { target: breathA; property: "opacity"; from: 0.15; to: 0.35; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        NumberAnimation { target: breathB; property: "opacity"; from: 0.15; to: 0.35; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        NumberAnimation { target: breathA; property: "opacity"; from: 0.35; to: 0.15; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
        NumberAnimation { target: breathB; property: "opacity"; from: 0.35; to: 0.15; duration: SgsTheme.anim.turn; easing.type: Easing.InOutQuad }
    }

    onHoveredChanged: {
        if (!root.hovered || !root.selectable || root.selected || SgsTheme.reduceMotion) return;
        breathAnim.restart();
    }

    // 卡面：羊皮纸米白 + 金描边
    Rectangle {
        id: face
        anchors.fill: parent
        radius: Math.max(2, Math.round(width * 0.06))
        color: SgsTheme.color.cardPaper
        border.width: root._borderW
        border.color: root.selected ? SgsTheme.color.goldBright : SgsTheme.color.gold
    }

    // 3.8.2「内阴影」：卡面内侧下缘的单向暗化（一个矩形 + 竖向渐变，不用 Glow/Blur）
    Rectangle {
        anchors.fill: face
        anchors.margins: root._borderW
        radius: face.radius
        color: "transparent"
        gradient: Gradient {
            GradientStop { position: 0.62; color: "transparent" }
            GradientStop { position: 1.0; color: SgsTheme.color.inkMain }
        }
        opacity: 0.14
    }

    // 细回纹底纹：3 条极淡横线（静态，不建 Repeater 树）
    Column {
        anchors.fill: face
        anchors.margins: root._borderW + 2
        anchors.topMargin: Math.round(parent.height * 0.22)
        spacing: Math.round(face.height * 0.18)
        Repeater {
            model: 3
            Rectangle {
                width: face.width - (root._borderW + 2) * 2
                height: 1
                color: SgsTheme.color.goldDim
                opacity: 0.12
            }
        }
    }

    // 顶部条：类型色实底
    Rectangle {
        id: topBar
        anchors.left: face.left
        anchors.right: face.right
        anchors.top: face.top
        anchors.margins: root._borderW
        height: Math.max(10, Math.round(face.height * 0.14))
        color: root._typeColor
        radius: Math.max(2, Math.round(face.width * 0.06))

        // ★对比度红线（方案书 3.8.1）：类型色实底偏中等亮度，压 45% overlay.dark 后
        //   米黄字到达 6:1 以上，色相不变（朱砂红/靛蓝/墨褐仍一眼可分）
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: SgsTheme.color.overlayDark
            opacity: 0.45
        }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: SgsTheme.size("gapXs")
            anchors.verticalCenter: parent.verticalCenter
            text: SgsIcons.suitGlyph(root.suit)
            // 花色靠字形区分（♥♦/♠♣）；红黑原色压在彩条上只有 1.2:1，改米黄
            color: SgsTheme.color.cardPaper
            font.pixelSize: Math.round(topBar.height * 0.82)
        }

        Text {
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapXs")
            anchors.verticalCenter: parent.verticalCenter
            text: SgsIcons.rankText(root.rank)
            color: SgsTheme.color.cardPaper
            font.pixelSize: Math.round(topBar.height * 0.82)
            font.bold: true
        }
    }

    // 牌名：大字居中靠上（★缺图兜底也按此位置，3.5）
    Text {
        id: nameText
        anchors.top: topBar.bottom
        anchors.topMargin: Math.round(face.height * 0.06)
        anchors.horizontalCenter: face.horizontalCenter
        width: face.width - root._borderW * 2 - SgsTheme.size("gapSm")
        text: root.nameCn
        color: SgsTheme.color.inkMain
        // 卡面宽 62dp 时 0.22 会落到 13px 以下；给 12px 下限保证牌名可读
        font.pixelSize: Math.max(12, Math.round(face.width * 0.23))
        font.bold: true
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WrapAnywhere
        maximumLineCount: 2
        elide: Text.ElideRight
    }

    // 下方：类型名 / 武器范围
    Column {
        anchors.bottom: face.bottom
        anchors.bottomMargin: Math.round(face.height * 0.05)
        anchors.horizontalCenter: face.horizontalCenter
        spacing: 1

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: SgsIcons.cardTypeName(root.cardType)
            color: SgsTheme.color.inkMain
            opacity: 0.86
            font.pixelSize: Math.max(10, Math.round(face.width * 0.14))
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: SgsIcons.isWeapon(root.cardType) && root.weaponRange > 0
            text: "范围 " + root.weaponRange
            color: SgsTheme.color.inkMain
            font.pixelSize: Math.max(10, Math.round(face.width * 0.14))
            font.bold: true
        }
    }
}
