// qml/controls/SgsComboBox.qml —— 自绘下拉框（UI 方案书 3.8.5，零位图）
// 收起态 bg.control + 1dp gold.dim；展开面板 bg.panel + 2dp gold；选项行 hover 高亮。
//
// ★2026-11-16 用户实测缺陷（「下拉框选项看不清」）：弹层原来是本组件的子项，
//   同时踩了两条：
//     ① 被裁：下拉框常放在 Flickable（对话框内容区）/ GiltFrame(clipContent:true) 里，
//        `clip` 会连子项一起裁掉，弹层只在字段下面露出一条；
//     ② 被盖：QML 的 `z` 只在本父项内比较，本组件在 Column 里排第 2 行，
//        后面几行（出牌时长 / 开关 / 密码）绘制顺序更晚，直接把弹层压住。
//   修法：弹层**不再挂在自己身上**，改为在窗口内容层（`Window.window.contentItem`）
//   惰性创建一块「遮罩 + 面板」覆盖层，`z` 高于 DialogLayer(50)、ToastLayer(40)，
//   因此对话框里、滚动区里、靠近窗口底部都能完整显示。展开方向仍自适应。
// ★关闭路径：点遮罩、点选项、下拉框自身隐藏 / 销毁、窗口尺寸变化 —— 全部收起，
//   不留「弹层悬空」的半开态。
import QtQuick 2.15
import QtQuick.Window 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property var items: []
    property int currentIndex: items.length > 0 ? 0 : -1
    property int pixelSize: SgsTheme.font.body
    property real minimumWidth: SgsTheme.size("gapXl") * 6

    signal activated(int index)

    implicitWidth: Math.max(minimumWidth, label.implicitWidth + SgsTheme.size("gapXl"))
    // ★字号联动（ch5 控件样式核查）：与 GiltButton 同口径——随 font.body 自适应，
    //   不再固定 badgeSize*2（body 15px 中文行高 ≈ 21px，36dp 会被裁切感）
    implicitHeight: Math.max(SgsTheme.size("badgeSize") * 2,
                             label.implicitHeight + SgsTheme.size("gapMd") * 1.5)
    opacity: enabled ? 1.0 : SgsTheme.alpha.disabled

    readonly property string currentText:
        (currentIndex >= 0 && currentIndex < items.length) ? String(items[currentIndex]) : ""
    // 选项行高（与 delegate 同一算式），供弹层高度与翻转判定复用
    readonly property real optionH: Math.max(SgsTheme.size("badgeSize") * 1.6,
                                             root.pixelSize * 1.5)
    readonly property real popupH: Math.min(optionH * Math.max(1, Math.min(items.length, 6))
                                            + SgsTheme.size("gapSm") * 2,
                                            Math.max(optionH, Window.height * 0.6))
    readonly property real popupGap: SgsTheme.size("gapXs")

    // ---- 展开态（弹层在窗口内容层，本组件只持有引用）----
    property Item overlay: null
    readonly property bool popped: root.overlay !== null

    Rectangle {
        id: field
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgControl
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.popped ? SgsTheme.color.gold : SgsTheme.color.goldDim

        // 收起态文案：★必须限宽 + elide，否则长选项会把字段撑开 / 顶掉右侧三角
        Text {
            id: label
            anchors.left: parent.left
            anchors.right: caret.left
            anchors.leftMargin: SgsTheme.size("gapMd")
            anchors.rightMargin: SgsTheme.size("gapSm")
            anchors.verticalCenter: parent.verticalCenter
            text: root.currentText
            color: SgsTheme.color.textMain
            font.pixelSize: root.pixelSize
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        // 下拉三角：自绘（不用位图）
        Rectangle {
            id: caret
            anchors.right: parent.right
            anchors.rightMargin: SgsTheme.size("gapMd")
            anchors.verticalCenter: parent.verticalCenter
            width: SgsTheme.size("gapSm")
            height: width
            rotation: 45
            color: SgsTheme.color.gold
            opacity: 0.9
        }
    }

    MouseArea {
        anchors.fill: field
        cursorShape: Qt.PointingHandCursor
        onClicked: root.popped ? root.closePopup() : root.openPopup()
    }

    // ---- 弹层构件：遮罩（点外收起）+ 面板（选项列表）----
    Component {
        id: overlayComp

        Item {
            id: layer
            // 尺寸 / 位置每次打开时按窗口与字段坐标刷新（见 place()）
            property Item combo: null
            property Item panel: null

            MouseArea {
                anchors.fill: parent
                // 点弹层以外任何位置即收起（等价原生下拉的「失焦关闭」）
                onClicked: if (layer.combo) layer.combo.closePopup()
            }
        }
    }

    Component {
        id: panelComp

        Rectangle {
            id: panel
            property Item combo: null
            property bool openUp: false
            width: panel.combo ? panel.combo.width : 0
            height: panel.combo ? panel.combo.popupH : 0
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.bgPanel
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
            border.color: SgsTheme.color.gold
            // 弹层自身投影感：底部 3dp 暗层（零 Glow / 零 Blur，3.7.4）
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.bottom
                height: SgsTheme.dp(3)
                radius: Math.min(parent.radius, height / 2)
                color: SgsTheme.color.inkMain
                opacity: 0.28
            }
            clip: true

            ListView {
                id: list
                anchors.fill: parent
                anchors.margins: SgsTheme.size("gapSm")
                model: panel.combo ? panel.combo.items : []
                boundsBehavior: Flickable.StopAtBounds
                // 展开即把当前选中项滚进视野，长列表不用手翻
                Component.onCompleted: if (panel.combo && panel.combo.currentIndex > 0)
                                           positionViewAtIndex(panel.combo.currentIndex,
                                                               ListView.Beginning)

                delegate: Rectangle {
                    width: list.width
                    // ★字号联动：选项行高随 pixelSize 自适应（badgeSize*1.6 对 body=15 中文偏紧）
                    height: Math.max(SgsTheme.size("badgeSize") * 1.6,
                                     optionLabel.implicitHeight + SgsTheme.size("gapSm") * 2)
                    radius: SgsTheme.radius.sm
                    color: rowArea.containsMouse ? SgsTheme.color.bgControl : "transparent"
                    border.width: (index === (panel.combo ? panel.combo.currentIndex : -1))
                                  ? Math.max(1, Math.round(SgsTheme.size("borderThin"))) : 0
                    border.color: SgsTheme.color.gold

                    Text {
                        id: optionLabel
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: SgsTheme.size("gapSm")
                        anchors.rightMargin: SgsTheme.size("gapSm")
                        anchors.verticalCenter: parent.verticalCenter
                        text: String(modelData)
                        color: SgsTheme.color.textMain
                        font.pixelSize: panel.combo ? panel.combo.pixelSize : SgsTheme.font.body
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }

                    MouseArea {
                        id: rowArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: if (panel.combo) panel.combo.selectIndex(index)
                    }
                }
            }
        }
    }

    function popupHost() {
        return (Window.window && Window.window.contentItem) ? Window.window.contentItem : null;
    }

    function openPopup() {
        var host = root.popupHost();
        if (!host) return;
        if (root.overlay === null) {
            var layer = overlayComp.createObject(host, { "combo": root });
            var panel = panelComp.createObject(layer, { "combo": root });
            if (!layer || !panel) return;
            layer.panel = panel;
            // 与 DialogLayer(50) / ToastLayer(40) 并列，但压在它们之上
            layer.z = 90;
            root.overlay = layer;
        }
        root.place();
    }

    // 按「窗口坐标」定位：滚动区 / 对话框里滚动、缩放后都能贴住字段
    function place() {
        var layer = root.overlay;
        if (layer === null) return;
        var host = root.popupHost();
        if (!host) return;
        layer.x = 0;
        layer.y = 0;
        layer.width = host.width;
        layer.height = host.height;

        var p = root.mapToItem(null, 0, 0);
        var h = Number(root.popupH);
        var panel = layer.panel;
        var below = p.y + root.height + root.popupGap;
        var openUp = (below + h) > Window.height && p.y - h - root.popupGap >= 0;
        panel.openUp = openUp;
        panel.x = p.x;
        panel.y = openUp ? (p.y - h - root.popupGap) : below;
    }

    function selectIndex(idx) {
        var i = Number(idx);
        if (i < 0 || i >= root.items.length) { root.closePopup(); return; }
        root.currentIndex = i;
        root.closePopup();
        root.activated(i);
    }

    function closePopup() {
        if (root.overlay === null) return;
        var layer = root.overlay;
        root.overlay = null;          // 先置空，避免销毁过程中的递归进入
        layer.destroy();
    }

    onVisibleChanged: if (!visible) root.closePopup()
    Component.onDestruction: root.closePopup()

    // 窗口尺寸变化 / 页面滚动时弹层会脱位，直接收起（比钉在原地更不易误解）
    Connections {
        target: Window.window
        function onWidthChanged() { root.closePopup() }
        function onHeightChanged() { root.closePopup() }
    }
}
