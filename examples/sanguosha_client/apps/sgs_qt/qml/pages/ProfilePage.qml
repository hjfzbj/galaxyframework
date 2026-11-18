// qml/pages/ProfilePage.qml —— 玩家资料（UI 方案书 4.5 / 偏离②，2026-11-13 按行业标准重做）
//
// ★用户评审：旧版把「资料卡 + 改密表单」硬塞成左右两栏，控件布局不合理。
//   行业标准：玩家资料是**展示维度的资料面板**，左侧一列分栏 tab：
//     基本资料 / 战绩
//   选中项唯一真源 = AppUi.profileTab。
// ★★2026-11-13 第二轮用户定稿：**本页不留任何账号相关内容**（账号 ID / 服务器 /
//   切换服务器 / 退出登录全部删掉），账号与安全**只在「设置 → 账号安全」一处**。
//   本页只负责「我是谁、我打得怎么样」：头像 / 昵称 / 积分 / 战绩。
// ★★评审结论（沿用）：**修改密码不属于玩家资料**，改密属「账号与安全」。
// ★只展示服务端实际返回的字段（昵称 / 积分）。协议未下发的等级 / 称号 / 胜率
//   一律不显示，不编造。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../panels"
import "../js/layout.js" as Layout
import "../js/format.js" as Fmt
import "../js/route.js" as Route

Item {
    id: root

    property string statusText: ""

    readonly property var tabs: [
        { id: "profile", label: "基本资料" },
        { id: "record",  label: "战绩" }
    ]

    // 旧版本可能残留 "account"（账号 tab 已删除）→ 回落到基本资料，避免无选中项
    Component.onCompleted: {
        if (AppUi.profileTab !== "profile" && AppUi.profileTab !== "record")
            AppUi.profileTab = "profile";
    }

    Connections {
        target: gameClient
        function onNicknameChanged(ok, code, nick) {
            root.statusText = ok ? ("昵称已改为 " + nick) : ("改昵称失败（code " + code + "）");
        }
    }

    InkScene {
        anchors.fill: parent
        seed: 113
        calligraphyText: "玩家资料"
    }

    // ---- 紧凑页头：小牌匾 + 右侧「返回」----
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
            text: "玩家资料"
            titlePixelSize: SgsTheme.font.title
            plaquePadding: SgsTheme.size("gapMd")
        }

        GiltIconButton {
            anchors.right: parent.right
            anchors.rightMargin: Layout.padX
            anchors.verticalCenter: parent.verticalCenter
            size: Math.max(20, header.height - SgsTheme.size("gapXs") * 2)
            iconId: "back"
            text: "返回"
            onClicked: AppUi.closeSubPage()
        }
    }

    // ---- 主体：左 tab 列 + 右内容区 ----
    Row {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: status.top
        anchors.leftMargin: Layout.padX
        anchors.rightMargin: Layout.padX
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.bottomMargin: SgsTheme.size("gapSm")
        spacing: Layout.tabRailGap(root.width)

        Item {
            width: Layout.tabRailW(root.width)
            height: parent.height

            SgsTabRail {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                items: root.tabs
                currentId: AppUi.profileTab
                onActivated: AppUi.profileTab = tabId
            }

            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                color: SgsTheme.color.goldDim
            }
        }

        GiltFrame {
            width: parent.width - Layout.tabRailW(root.width) - Layout.tabRailGap(root.width)
            height: parent.height
            clipContent: true

            Column {
                id: paneCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: SgsTheme.size("gapLg")
                spacing: SgsTheme.size("gapMd")

                // ================= 基本资料 =================
                Column {
                    id: profilePane
                    visible: AppUi.profileTab === "profile"
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    Row {
                        width: parent.width
                        spacing: SgsTheme.size("gapLg")

                        // 圆形头像徽（零位图）
                        Item {
                            width: SgsTheme.size("heroW") * 0.72
                            height: width
                            Rectangle {
                                anchors.fill: parent
                                radius: width * 0.5
                                color: SgsTheme.color.bgControl
                                border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
                                border.color: SgsTheme.color.gold
                            }
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.top: parent.top
                                anchors.topMargin: parent.height * 0.20
                                width: parent.width * 0.26
                                height: width
                                radius: width * 0.5
                                color: SgsTheme.color.inkSilhouette
                            }
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.bottom: parent.bottom
                                anchors.bottomMargin: parent.height * 0.18
                                width: parent.width * 0.52
                                height: parent.height * 0.28
                                radius: width * 0.5
                                color: SgsTheme.color.inkSilhouette
                            }
                        }

                        Column {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - SgsTheme.size("heroW") * 0.72
                                    - parent.spacing
                            spacing: SgsTheme.size("gapXs")

                            Text {
                                width: parent.width
                                elide: Text.ElideRight
                                text: gameClient.myNickname.length > 0
                                      ? Fmt.ellipsis(gameClient.myNickname, 14) : "未设置昵称"
                                color: gameClient.myNickname.length > 0 ? SgsTheme.color.goldBright
                                                                        : SgsTheme.color.semanticDanger
                                font.pixelSize: SgsTheme.font.title
                            }
                            Text {
                                text: "积分 " + String(gameClient.myScore)
                                color: SgsTheme.color.gold
                                font.pixelSize: SgsTheme.font.numeric
                            }
                            Item { width: 1; height: SgsTheme.size("gapXs") }
                            GiltButton {
                                text: "修改昵称"
                                pixelSize: SgsTheme.font.caption
                                onClicked: AppUi.openDialog("Nickname", { mode: "change" })
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        color: SgsTheme.color.goldDim
                    }

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: "本页只展示服务端下发的展示字段（昵称 / 积分）。"
                              + "等级、称号、胜率等维度协议未下发，界面不编造占位数据；"
                              + "账号与安全（改密 / 切换服务器 / 退出登录）统一在「设置 → 账号安全」。"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        visible: root.statusText.length > 0
                        text: root.statusText
                        color: SgsTheme.color.textDanger
                        font.pixelSize: SgsTheme.font.caption
                    }
                }

                // ================= 战绩 =================
                Column {
                    id: recordPane
                    visible: AppUi.profileTab === "record"
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    Text {
                        text: "战绩"
                        color: SgsTheme.color.gold
                        font.pixelSize: SgsTheme.font.title
                    }

                    // 只放协议真有的两个维度：积分、名次（名次需排行榜页拉取）
                    Grid {
                        columns: 2
                        columnSpacing: SgsTheme.size("gapLg")
                        rowSpacing: SgsTheme.size("gapSm")

                        Text {
                            text: "积分"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            text: String(gameClient.myScore)
                            color: SgsTheme.color.goldBright
                            font.pixelSize: SgsTheme.font.numeric
                        }
                        Text {
                            text: "对局场次"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            text: "协议未下发"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.body
                        }
                        Text {
                            text: "胜率"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                        Text {
                            text: "协议未下发"
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.body
                        }
                    }

                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: "名次请看「排行榜」页（Top100 列表 + 右上角我的名次）。"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }

                    GiltButton {
                        text: "查看排行榜"
                        primary: false
                        pixelSize: SgsTheme.font.caption
                        onClicked: AppUi.openSubPage(Route.PAGES.rank)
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
