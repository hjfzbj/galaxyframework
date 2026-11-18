// qml/pages/AnnouncePage.qml —— 公告页（UI 方案书 4.5 / F-12 / F-47；2026-11-13 按行业标准重做）
//
// ★2026-11-13 第二轮用户实测：「点公告进去还是旧页面，请按行业标准优化」。
//   旧版挂的是 `TopBar`（大厅外的通用外框：个人中心卡 + 连接状态 + 功能图标组），
//   与设置 / 排行 / 资料三页的紧凑页头完全不统一，且正文区被一个重复的「刷新 / 返回」
//   底部按钮行占掉高度。现改为行业标准「邮件 / 公告」双栏：
//     ① 紧凑页头：左小牌匾「公告」+ 右侧「刷新 / 返回」——与 4.5.3 其余子页同一套；
//     ② 左栏：公告条目列表（标题 + 时间，选中项金边 + 左侧金条），头部给「共 N 条」；
//     ③ 右栏：详情（标题 + 发布时间 + 分隔线 + 可滚动正文），不再放重复按钮；
//     ④ 空态两处：无公告（列表）/ 未选中（详情），都给可读引导。
// ★数据：refreshAnnouncements()（0x1020）→ announcements（id/title/content/publish_at）
//        + announcementChanged(revision, enabledCount)（0x1022 推送）。
// ★内容 ≤4096 字符（F-12 契约）：正文超高只在详情区内部滚动，不撑破面板、不裁任何按钮。
// ★只在进入或手动刷新时拉取，不轮询（4.5 V4-11）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../panels"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt

Item {
    id: root

    property var items: []
    property int selIndex: 0

    Component.onCompleted: root.reload()

    Connections {
        target: gameClient
        function onAnnouncementsUpdated() {
            root.items = gameClient.announcements;
            root.clampSelection();
        }
        // 0x1022：公告有变更 → 重拉 + 红点角标（4.5.5 MenuBar 表 / 5.4）
        function onAnnouncementChanged(revision, enabledCount) { root.reload(); }
    }

    function reload() {
        gameClient.refreshAnnouncements();
        root.items = gameClient.announcements;
        root.clampSelection();
    }

    // 列表变短时把选中项收回范围内，避免右侧详情停在已不存在的条目
    function clampSelection() {
        var n = root.items.length;
        if (n === 0) root.selIndex = 0;
        else if (root.selIndex >= n) root.selIndex = n - 1;
    }

    readonly property var current: (root.items.length > root.selIndex)
                                   ? root.items[root.selIndex] : null

    InkScene {
        anchors.fill: parent
        seed: 73
        calligraphyText: "公告"
    }

    // ---- 紧凑页头：小牌匾 + 右侧「刷新 / 返回」（与设置 / 排行 / 资料同构）----
    Item {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Layout.subPageHeaderH(root.height)

        PlaqueTitle {
            anchors.left: parent.left
            anchors.leftMargin: Layout.padX
            anchors.verticalCenter: parent.verticalCenter
            text: "公告"
            titlePixelSize: SgsTheme.font.title
            plaquePadding: SgsTheme.size("gapMd")
        }

        Row {
            id: headerActions
            anchors.right: parent.right
            anchors.rightMargin: Layout.padX
            anchors.verticalCenter: parent.verticalCenter
            spacing: SgsTheme.size("gapSm")

            GiltIconButton {
                size: Math.max(20, header.height - SgsTheme.size("gapXs") * 2)
                iconId: "refresh"
                text: "刷新"
                onClicked: root.reload()
            }
            GiltIconButton {
                size: Math.max(20, header.height - SgsTheme.size("gapXs") * 2)
                iconId: "back"
                text: "返回"
                onClicked: AppUi.closeSubPage()
            }
        }
    }

    // ---- 主体：左列表 + 右详情（双栏，行业标准公告 / 邮件形态）----
    Item {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: status.top
        anchors.leftMargin: Layout.padX
        anchors.rightMargin: Layout.padX
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.bottomMargin: SgsTheme.size("gapSm")

        readonly property real gap: SgsTheme.size("gapMd")
        readonly property real listW: Math.max(SgsTheme.size("gapXl") * 11,
                                               Math.round(body.width * 0.32))

        // ================= 左：公告条目列表 =================
        GiltFrame {
            id: listFrame
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: body.listW
            clipContent: true

            Item {
                id: listHead
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: SgsTheme.size("gapSm")
                height: SgsTheme.font.caption * 2

                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: "公告列表"
                    color: SgsTheme.color.gold
                    font.pixelSize: SgsTheme.font.caption
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: "共 " + String(root.items.length) + " 条"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            Rectangle {
                id: listHeadLine
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: listHead.bottom
                anchors.leftMargin: SgsTheme.size("gapSm")
                anchors.rightMargin: SgsTheme.size("gapSm")
                height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                color: SgsTheme.color.goldDim
            }

            ListView {
                id: announceList
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: listHeadLine.bottom
                anchors.bottom: parent.bottom
                anchors.margins: SgsTheme.size("gapSm")
                anchors.topMargin: SgsTheme.size("gapXs")
                clip: true
                spacing: SgsTheme.size("gapXs")
                model: root.items
                currentIndex: root.selIndex

                delegate: Rectangle {
                    id: rowItem
                    readonly property bool active: root.selIndex === index
                    width: ListView.view.width
                    height: SgsTheme.font.body * 2.9
                    radius: SgsTheme.radius.sm
                    // 公告条目 bg.control（4.5 样式矩阵）；选中金边 + 左侧金条
                    color: rowItem.active ? SgsTheme.color.bgControl : SgsTheme.color.bgPanel
                    border.width: Math.max(1, Math.round(rowItem.active
                                                         ? SgsTheme.size("borderThick")
                                                         : SgsTheme.size("borderThin")))
                    border.color: rowItem.active ? SgsTheme.color.goldBright
                                                 : SgsTheme.color.goldDim

                    Rectangle {
                        visible: rowItem.active
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.margins: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        width: SgsTheme.size("gapXs")
                        radius: SgsTheme.radius.sm
                        color: SgsTheme.color.cinnabar
                    }

                    Column {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: SgsTheme.size("gapSm")
                        anchors.rightMargin: SgsTheme.size("gapSm")
                        spacing: 0
                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            text: String(modelData.title ? modelData.title : "公告")
                            color: rowItem.active ? SgsTheme.color.goldBright
                                                  : SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.body
                        }
                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            text: modelData.publish_at !== undefined
                                  ? Fmt.hhmm(Number(modelData.publish_at)) : ""
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selIndex = index
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                width: parent.width - SgsTheme.size("gapLg") * 2
                visible: root.items.length === 0
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: "暂无公告。\n点右上「刷新」重新拉取（0x1020）。"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.body
                lineHeight: 1.5
            }
        }

        // ================= 右：公告详情（正文超高只在内部滚动） =================
        GiltFrame {
            id: detailFrame
            anchors.left: listFrame.right
            anchors.leftMargin: body.gap
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            clipContent: true

            Item {
                anchors.fill: parent
                anchors.margins: SgsTheme.size("gapLg")

                // 标题行：标题（左，可省略）+ 发布时间（右，小字）
                Item {
                    id: detailHead
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: Math.max(detailTitle.implicitHeight, detailMeta.implicitHeight)

                    Text {
                        id: detailTitle
                        anchors.left: parent.left
                        anchors.right: detailMeta.left
                        anchors.rightMargin: SgsTheme.size("gapMd")
                        anchors.verticalCenter: parent.verticalCenter
                        elide: Text.ElideRight
                        text: root.current && root.current.title
                              ? String(root.current.title) : "公告详情"
                        color: SgsTheme.color.goldBright
                        font.pixelSize: SgsTheme.font.title
                    }
                    Text {
                        id: detailMeta
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.current && root.current.publish_at !== undefined
                              ? Fmt.hhmm(Number(root.current.publish_at)) : ""
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                }

                Rectangle {
                    id: detailLine
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: detailHead.bottom
                    anchors.topMargin: SgsTheme.size("gapSm")
                    height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    color: SgsTheme.color.goldDim
                }

                Flickable {
                    id: detailScroll
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: detailLine.bottom
                    anchors.topMargin: SgsTheme.size("gapMd")
                    anchors.bottom: parent.bottom
                    clip: true
                    contentWidth: width
                    contentHeight: detailText.implicitHeight
                    flickableDirection: Flickable.VerticalFlick
                    boundsBehavior: Flickable.StopAtBounds

                    Text {
                        id: detailText
                        width: parent.width
                        wrapMode: Text.WordWrap
                        lineHeight: 1.55
                        text: root.current && root.current.content
                              ? String(root.current.content)
                              : "请选择左侧公告条目查看正文。"
                        color: root.current && root.current.content
                               ? SgsTheme.color.textMain : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.body
                    }
                }
            }
        }
    }

    StatusBar {
        id: status
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }
}
