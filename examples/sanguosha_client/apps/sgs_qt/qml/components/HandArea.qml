// qml/components/HandArea.qml —— 本人手牌区（UI 方案书 8.5 / 8.5.1 / 8.11.4）
//
// ★官方式溢出算法（8.5.1）：手牌**始终全部可见**，牌多时靠层叠重叠压缩间距，
//   只有连 minStep 都放不下（N > N_max）才启用 Flickable 横向滚动 + 两端渐隐。
//     maxStep = cardW + 8 ; minStep = round(0.28·cardW)
//     step    = clamp((avail-cardW)/(N-1), minStep, maxStep)
//     card_i.x = (avail - (cardW+(N-1)·step))/2 + i·step
// ★高亮只认模型自带的 playable / queryLegalCards()，QML 不自算（8.5 / 8.9）。
// ★groupId>0 的转化组合（【丈八蛇矛】两张当杀）整组一起选中（8.5 / V8-7）。
// ★选中牌整体上浮 12dp、置顶、不可裁切（顶部预留 12dp 即为此，V8-26）。
// ★零位图：无图占位走 CardFrame 自绘；两端渐隐用 Canvas 线性渐变，不用遮罩图。
// ★卡牌中文描述只认 C++ `gameClient.cardDesc(code)`（G-13）；i18n.js 是文案表，
//   没有 cardDesc()，不得在那里另造一份描述数据源（8.11 表 #31 / 2.5 同源纪律）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"

Item {
    id: root
    objectName: "sgs.handArea"

    property var cardModel: null
    property var selected: []                 // 选中下标数组（UI 本地态）
    property bool discardMode: false         // 8.11.4 弃牌多选态：下沉 + 暗化 + 勾选角标
    property real cardH: SgsTheme.size("cardH")
    property real fadeW: SgsTheme.dp(24)
    property real topReserve: SgsTheme.dp(12)
    property string emptyText: "暂无手牌"
    signal cardClicked(int index, string cardId, int groupId)

    // hover 详情（8.11 表 #31）：整区只挂**一个** SgsTooltip，避免 20 张牌建 20 个浮层
    property Item hoveredCard: null
    property string hoverTitle: ""
    property string hoverBody: ""

    readonly property real cardW: root.cardH * SgsTheme.ratio.card
    readonly property real avail: Math.max(0, root.width - 2 * root.fadeW)
    readonly property int n: cardRep.count
    readonly property real maxStep: root.cardW + SgsTheme.dp(8)
    readonly property real minStep: Math.max(1, Math.round(0.28 * root.cardW))
    readonly property int nMax: 1 + Math.floor((root.avail - root.cardW) / root.minStep)
    readonly property bool needScroll: root.n > 1 && root.n > root.nMax
    readonly property real step: {
        if (root.n <= 1) return root.maxStep;
        if (root.cardW + (root.n - 1) * root.maxStep <= root.avail) return root.maxStep;
        return Math.max(root.minStep, Math.min(root.maxStep,
                        (root.avail - root.cardW) / (root.n - 1)));
    }
    readonly property real contentW: root.needScroll
                                     ? (root.cardW + (root.n - 1) * root.minStep)
                                     : Math.max(root.width, root.cardW + (root.n - 1) * root.step)
    readonly property real baseX: root.needScroll ? 0
                                  : Math.max(0, (root.avail
                                     - (root.cardW + (root.n - 1) * root.step)) / 2)

    clip: false      // ★选中牌上浮 12dp 必须不被裁切（V8-26）

    // ---- 10.3.1 摸牌 ②「手牌区插入新牌（新牌有 200ms 高亮描边）」----
    // ★为什么不按"模型 insert"判断：VariantListModel 整表重建，Repeater 会把**所有**
    //   delegate 重建一遍，逐张 insert 信号在 QML 侧不可靠。这里用「张数增加」判断：
    //   n 变大 ⇒ 下标 [旧n, 新n) 是本批新牌，只让它们闪一次金边，老牌不重播。
    property int newFrom: -1
    property int newToken: 0
    property int prevN: 0
    // ★首次填充（进对局/重连整表到位）不算「摸牌新增」：整手牌都闪一遍是噪声。
    property bool handSeeded: false
    onNChanged: {
        if (root.n === 0) {                       // 清空（换局/离线）→ 下次填充重新视为初始
            root.handSeeded = false;
            root.newFrom = -1;
        } else if (!root.handSeeded) {
            root.handSeeded = true;
        } else if (root.n > root.prevN) {
            root.newFrom = root.prevN;
            root.newToken = root.newToken + 1;
            newEdgeClear.restart();      // 200ms 后撤掉标记，后续重建不再闪
        }
        root.prevN = root.n;
    }
    Timer {
        id: newEdgeClear
        interval: 260
        repeat: false
        onTriggered: root.newFrom = -1
    }

    Flickable {
        id: flick
        anchors.fill: parent
        clip: true
        interactive: root.needScroll
        contentWidth: cardsHost.width
        contentHeight: height
        boundsBehavior: Flickable.StopAtBounds

        Item {
            id: cardsHost
            width: Math.max(root.width, root.contentW)
            height: flick.height

            Repeater {
                id: cardRep
                model: root.cardModel

                Item {
                    id: cardItem
                    readonly property bool isSel: root.selected.indexOf(index) >= 0
                    readonly property real px: root.fadeW + root.baseX
                                               + index * (root.needScroll ? root.minStep : root.step)
                    readonly property string code: String(model.code ? model.code : "")
                    readonly property string nameCn: String(model.nameCn ? model.nameCn : "")
                    x: cardItem.px
                    // ★整张卡常驻 topReserve（12dp），选中时由 CardFrame 自己上浮 12dp → 净到 0，
                    //   既不被 Flickable 的 clip 切掉，也不会出现「外层 -12 + 内层 -12」双重上浮。
                    y: root.topReserve + (root.discardMode && cardItem.isSel ? SgsTheme.dp(6) : 0)
                    width: root.cardW
                    height: root.cardH
                    // ★8.5.1：hover 与选中都要置顶 —— 重叠牌里 hover 不抬层级就点不到
                    //   被压住的那张（原来只有 isSel 抬 z，hover 无效）。
                    z: cardItem.isSel ? 100 + index
                                      : (cardMouse.containsMouse ? 60 + index : index)
                    opacity: root.discardMode && !cardItem.isSel ? 0.72 : 1.0

                    // 新牌 200ms 金边描边（10.3.1 摸牌 ②）；只对「本批新增」下标生效
                    function maybeFlashNew() {
                        // ★delegate 可能已被销毁（模型重置/回放 seek）：延迟回调里
                        //   外层 id 不再可解析，先判空，避免 ReferenceError 告警。
                        if (typeof root === "undefined" || root === null) return;
                        if (root.reduceMotion) return;
                        if (root.newFrom < 0 || index < root.newFrom || index >= root.n) return;
                        newEdge.opacity = 1.0;
                        newFlash.restart();
                    }
                    Component.onCompleted: Qt.callLater(cardItem.maybeFlashNew)
                    Connections {
                        target: root
                        function onNewTokenChanged() { Qt.callLater(cardItem.maybeFlashNew); }
                    }

                    Rectangle {
                        id: newEdge
                        // ★z 高于 CardFrame（同层声明顺序在前，不显式抬 z 会被牌面盖住）
                        z: 2
                        anchors.fill: parent
                        anchors.margins: -Math.max(1, SgsTheme.dp(2))
                        radius: SgsTheme.radius.sm
                        color: "transparent"
                        border.width: Math.max(2, Math.round(SgsTheme.size("borderThick")))
                        border.color: SgsTheme.color.goldBright
                        opacity: 0.0
                        Behavior on opacity {
                            enabled: !root.reduceMotion
                            NumberAnimation { duration: 200 }
                        }
                        NumberAnimation {
                            id: newFlash
                            target: newEdge
                            property: "opacity"
                            from: 1.0
                            to: 0.0
                            duration: 200
                            easing.type: Easing.OutQuad
                        }
                    }
                    CardFrame {
                        width: root.cardW
                        height: root.cardH
                        nameCn: cardItem.nameCn
                        code: cardItem.code
                        suit: Number(model.suit ? model.suit : 0)
                        rank: Number(model.rank ? model.rank : 0)
                        cardType: Number(model.type ? model.type : 0)
                        weaponRange: Number(model.range ? model.range : 0)
                        selectable: model.playable !== false
                        selected: cardItem.isSel
                        hovered: cardMouse.containsMouse
                    }
                    // 8.11.4 弃牌多选态勾选角标
                    Rectangle {
                        visible: root.discardMode && cardItem.isSel
                        anchors.right: parent.right
                        anchors.top: parent.top
                        width: SgsTheme.dp(16); height: SgsTheme.dp(16)
                        radius: SgsTheme.radius.sm
                        color: SgsTheme.color.actionPrimaryFrom
                        border.width: 1
                        border.color: SgsTheme.color.goldBright
                        Text {
                            anchors.centerIn: parent
                            text: "\u2713"
                            color: SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.micro
                        }
                    }
                    MouseArea {
                        id: cardMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: model.playable !== false || root.discardMode
                        cursorShape: Qt.PointingHandCursor
                        z: cardItem.isSel ? 1000 + index : 500 + index
                        onEntered: {
                            root.hoveredCard = cardItem;
                            root.hoverTitle = cardItem.nameCn;
                            root.hoverBody = cardItem.code.length > 0
                                             ? gameClient.cardDesc(cardItem.code) : "";
                        }
                        onExited: {
                            if (root.hoveredCard === cardItem) {
                                root.hoveredCard = null;
                                root.hoverTitle = "";
                                root.hoverBody = "";
                            }
                        }
                        onClicked: root.cardClicked(index,
                                                    String(model.cardId ? model.cardId : ""),
                                                    Number(model.groupId ? model.groupId : 0))
                    }
                }
            }
        }
    }

    // 8.11 表 #31：卡牌中文 tooltip（title=牌名 / body=中文描述全文）
    // ★EXP-03：无描述时降级为「只显牌名」，不得整块不弹；
    //   因此 shown 只要求有牌名，body 为空由 SgsTooltip 自行隐藏该行。
    // ★挂在 root 上（不在 Flickable 内），否则会被 clip:true 裁掉；
    //   SgsTooltip 的 anchorItem 用 mapToItem(parent) 自动处理坐标与越界翻转。
    SgsTooltip {
        objectName: "sgs.cardTooltip"
        shown: root.hoveredCard !== null && root.hoverTitle.length > 0
        title: root.hoverTitle
        body: root.hoverBody
        anchorItem: root.hoveredCard
    }

    Text {
        anchors.centerIn: parent
        visible: root.n === 0
        text: root.emptyText
        color: SgsTheme.color.textDim
        font.pixelSize: SgsTheme.font.caption
    }

    // 两端渐隐（Canvas 线性渐变，零位图遮罩；只在真正可滚动时出现）
    Repeater {
        model: 2
        Canvas {
            readonly property bool leftSide: index === 0
            z: 5000
            width: root.fadeW
            height: root.height
            x: leftSide ? 0 : (root.width - width)
            opacity: root.needScroll ? 1.0 : 0.0
            onPaint: {
                var ctx = getContext("2d");
                ctx.reset();
                var g = ctx.createLinearGradient(leftSide ? 0 : width, 0,
                                                 leftSide ? width : 0, 0);
                var c = SgsTheme.color.bgUser;
                g.addColorStop(0, Qt.rgba(c.r, c.g, c.b, 1.0));
                g.addColorStop(1, Qt.rgba(c.r, c.g, c.b, 0.0));
                ctx.fillStyle = g;
                ctx.fillRect(0, 0, width, height);
            }
        }
    }

    // 供页面/自动化读取的布局读数（8.5.1 判据 V8-26：不写死张数分段）
    function layoutInfo() {
        return { n: root.n, cardW: root.cardW, cardH: root.cardH,
                 maxStep: root.maxStep, minStep: root.minStep,
                 step: root.step, nMax: root.nMax, needScroll: root.needScroll,
                 contentW: root.contentW, avail: root.avail };
    }
}
