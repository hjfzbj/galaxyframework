// qml/pages/RankPage.qml —— 排行榜页（UI 方案书 4.5 / F-13 / F-46，2026-11-13 按行业标准重做）
//
// ★用户评审：旧版把「我的名次」做成占 1/3 屏高的金框，且与 Top 列表抢空间，明显不合理。
//   行业标准：**榜单是一张整表**（表头 + 密集行 + 斑马纹 + 前三名徽章），
//   自己那一行固定在底部**单行条**（约 56–78dp），点「附近名次」才向上展开 ±5。
// ★2026-11-13 第二轮用户实测：「底下我的名次还是不对，不需要这么大，专业游戏就是几个小字
//   放右上角」。故**删掉底部整条 selfBar**，把「我的名次」压成表头右上角一行小字
//   （等级同表头字号），「附近名次」也收成同一行的小字开关；列表因此吃满整个金框。
// ★数据：refreshLeaderboard(offset, count, "rank")（0x1060）→ leaderboardReceived(ok, code, board)
//        + leaderboardRefreshed(info)（0x1062 推送）；列表行由 gameClient.leaderboard 提供。
// ★框架为 **ordinal ranking**：禁止渲染并列同名次（sgs_leaderboard.proto 注释 / 4.5 样式矩阵）。
//   因此名次徽章直接显示服务端 rank 值，不做任何"分数相同则同名词"的本地推导。
// ★Top100 + 自己 + 自己 ±5：top 与 surrounding 是两份数据，分区展示，不混表。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../panels"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt

Item {
    id: root

    property var board: ({})
    property string loadingText: ""
    property bool nearOpen: false          // 「附近名次」展开态（默认收起，不占空间）

    readonly property real rowH: SgsTheme.font.body * 2.4
    readonly property var surrounding: (root.board && root.board["surrounding"])
                                        ? root.board["surrounding"] : []

    // 表格列宽比例：表头与数据行必须用同一套常量，否则密集表格无从对齐
    readonly property real colRankW: 0.12
    readonly property real colNameW: 0.34
    readonly property real colScoreW: 0.10

    // 「我的名次」单行文案（表头右上角显示，不再占一条大横条）
    readonly property string selfText: {
        if (root.loadingText.length > 0) return root.loadingText;
        var s = (root.board && root.board["self"]) ? root.board["self"] : null;
        // 0x1060 self 恒返回；不在榜时服务端给 0/0，界面如实显示，不做并列推导
        if (!s || Number(s.rank) <= 0)
            return "我的名次 · 未上榜 · 积分 " + String(gameClient.myScore);
        return "我的名次 · 第 " + String(s.rank) + " 名 · 积分 " + String(s.score);
    }

    Component.onCompleted: root.reload()

    Connections {
        target: gameClient
        function onLeaderboardReceived(ok, code, b) {
            root.loadingText = "";
            if (ok) root.board = b;
            else AppUi.toast("排行榜获取失败（code " + code + "）");
        }
        function onLeaderboardRefreshed(info) {
            // 0x1062：服务端榜单有变更 → 重新拉一次（不轮询，4.5 V4-11）
            root.reload();
            AppUi.toast("榜单已刷新");
        }
    }

    function reload() {
        root.loadingText = "正在获取排行榜…";
        root.nearOpen = false;
        // 4.5 V4-11：只在进入或手动刷新时拉取，不做周期性轮询
        gameClient.refreshLeaderboard(0, 100, "rank");
    }

    InkScene {
        anchors.fill: parent
        seed: 61
        calligraphyText: "排行榜"
    }

    // ---- 紧凑页头 ----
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
            text: "排行榜"
            titlePixelSize: SgsTheme.font.title
            plaquePadding: SgsTheme.size("gapMd")
        }

        Row {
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

    // ---- 榜单主体 ----
    GiltFrame {
        id: panel
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: status.top
        anchors.leftMargin: Layout.margin(root.width)
        anchors.rightMargin: Layout.margin(root.width)
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.bottomMargin: SgsTheme.size("gapSm")
        clipContent: true

        // 表头（列名 + 右上角「我的名次」小字）
        Row {
            id: tableHead
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: SgsTheme.size("gapLg")
            height: SgsTheme.font.caption * 2

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width * root.colRankW
                text: "名次"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width * root.colNameW
                text: "玩家"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width * root.colScoreW
                text: "积分"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
            // ★「我的名次」与「附近名次」不再作为列名 Row 的子项——
            //   Row 会接管子项 x 坐标，两段小字因此只能首尾紧贴：
            //   实测渲染成「积分 2315附近名次」，数值与开关读成一串。
            //   改为独立一簇锚到表头右端（见下方 selfCluster）。
        }

        // ---- 表头右段：「我的名次」小字 + 「附近名次」开关，整簇贴右端 ----
        Row {
            id: selfCluster
            anchors.right: tableHead.right
            anchors.verticalCenter: tableHead.verticalCenter
            spacing: SgsTheme.size("gapMd")

            // 6.4：我的名次只是右上角一行 caption 小字，宽度按内容取，
            //      上限 34% 防长昵称顶掉整行
            Text {
                id: selfTextLabel
                width: Math.min(implicitWidth, tableHead.width * 0.34)
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                text: root.selfText
                color: SgsTheme.color.goldBright
                font.pixelSize: SgsTheme.font.caption
            }

            // 附近名次：同一行的小字开关，点开才在右下角浮出 ±5
            Text {
                id: nearToggle
                // ★不要给 Row 子项设 anchors（Qt 会报 "Cannot specify anchors
                //   for items inside Row" 并以告警降级），纵向对齐由 Row 负责。
                text: root.nearOpen ? "收起附近" : "附近名次"
                color: nearToggleArea.containsMouse ? SgsTheme.color.goldBright
                                                    : SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
                visible: root.surrounding.length > 0
                MouseArea {
                    id: nearToggleArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.nearOpen = !root.nearOpen
                }
            }
        }

        Rectangle {
            id: headLine
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: tableHead.bottom
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            color: SgsTheme.color.goldDim
        }

        // ---- Top 列表（吃满整个金框：底部不再有「我的名次」横条）----
        ListView {
            id: rankList
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: headLine.bottom
            anchors.bottom: parent.bottom
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            anchors.topMargin: SgsTheme.size("gapXs")
            anchors.bottomMargin: SgsTheme.size("gapLg")
            clip: true
            spacing: 0
            model: gameClient.leaderboard

            delegate: Rectangle {
                width: ListView.view.width
                height: root.rowH

                // ★角色名契约：`gameClient.leaderboard` 是 VariantListModel，
                //   `roleNames()` 只登记**一个**角色 `item`（整行是一个 QVariantMap），
                //   所以行字段必须写 `model.item.xxx`。
                //   旧实现直接写 `model.rank` / `model.nickname` / `model.score`，
                //   三个角色都不存在 → 名次与玩家显「—」、积分显 `undefined`
                //   （2026-11-14 本地假数据截图实测）。这不是假数据问题，真实
                //   GameClient::onLeaderboardQueryRsp 填的也是同一个 VariantListModel。
                readonly property var e: (model && model.item !== undefined) ? model.item : ({})
                // 斑马纹：密集表格必须靠交替底色分行，否则整屏同色无从对齐
                color: (index % 2 === 0) ? SgsTheme.color.bgPanel : "transparent"
                radius: SgsTheme.radius.none

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                    color: SgsTheme.color.goldDim
                    opacity: 0.35
                }

                Row {
                    anchors.fill: parent
                    spacing: 0

                    // 名次徽章：前三名用金/银/铜区分，其余纯文字（ordinal，禁止并列）
                    Item {
                        width: parent.width * root.colRankW
                        height: parent.height
                        Rectangle {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            visible: Number(e.rank) <= 3
                            width: SgsTheme.size("badgeSize") * 1.35
                            height: width
                            radius: width * 0.5
                            // ★6.4「前三名金 / 银 / 铜徽」：三色必须互不相同。
                            //   旧实现第 3 名借 roleLord（= gold.bright #D4AF37）与第 1 名同色、
                            //   第 2 名借 textMain（米黄）读不出「银」，三枚徽章实际只有两色。
                            color: Number(e.rank) === 1 ? SgsTheme.color.goldBright
                                 : Number(e.rank) === 2 ? SgsTheme.color.rankSilver
                                                        : SgsTheme.color.rankBronze
                            Text {
                                anchors.centerIn: parent
                                text: String(e.rank)
                                color: SgsTheme.color.inkMain
                                font.pixelSize: SgsTheme.font.caption
                                font.bold: true
                            }
                        }
                        Text {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            visible: Number(e.rank) > 3
                            text: String(e.rank)
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.body
                        }
                    }
                    Text {
                        width: parent.width * root.colNameW
                        anchors.verticalCenter: parent.verticalCenter
                        elide: Text.ElideRight
                        text: String(e.nickname ? e.nickname : "—")
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.body
                    }
                    Text {
                        width: parent.width * root.colScoreW
                        anchors.verticalCenter: parent.verticalCenter
                        text: (e.score !== undefined && e.score !== null) ? String(e.score) : "—"
                        color: SgsTheme.color.gold
                        font.pixelSize: SgsTheme.font.numeric
                    }
                }
            }
        }

        // ---- 附近名次（±5）：点表头小字才浮出，收起时不占任何空间 ----
        Rectangle {
            id: nearPanel
            visible: root.nearOpen && root.surrounding.length > 0
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: SgsTheme.size("gapLg")
            width: Layout.rankNearPanelW(parent.width)
            height: nearCol.implicitHeight + SgsTheme.size("gapSm") * 2
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.bgPanel
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim
            z: 5

            Column {
                id: nearCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: SgsTheme.size("gapSm")
                spacing: SgsTheme.size("gapXs")

                Repeater {
                    model: root.surrounding
                    delegate: Text {
                        width: nearCol.width
                        elide: Text.ElideRight
                        text: String(modelData.rank) + "　" + String(modelData.nickname)
                              + "　积分 " + String(modelData.score)
                        color: Number(modelData.rank) === Number(root.board &&
                                                                  root.board["self"]
                                                                  ? root.board["self"].rank : -1)
                               ? SgsTheme.color.goldBright : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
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
