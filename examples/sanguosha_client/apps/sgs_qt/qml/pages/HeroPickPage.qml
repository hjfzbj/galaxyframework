// qml/pages/HeroPickPage.qml —— 选将页（UI 方案书 4.5.8；普通场与 PVE 完全同一套）
//
// ★本页存在的理由：服务端在 GameStartPush **之前**先发 AskPush(type=17)，
//   这段流程既不属于 RoomPage（没有对局数据）也不属于 GamePage（inGame 还没置位）。
// ★身份不在这里揭晓：本人身份 / 主公亮明 / 胜利条件由 GameStartPush 下发，
//   统一在 GamePage 的开局动画翻牌（4.5.8 强制约束 6 / 10.3.1）。
// ★候选下标来自 currentAsk.hero_candidates（field 13），**禁止按武将名匹配**（9.3 下标语义）。
//   此前误读 ask.options：真实链路 HERO_PICK 的 options 为空，候选只在 hero_candidates。
// ★交互：单击选中（金框 + 上浮 8dp）、双击直接确认、hover 展开技能全文（SkillTooltip）。
//
// ★2026-11-22 布局返工（用户实测：倒计时位置不对 / 身份提示区拥挤）：
//   ① 倒计时从**窗顶外挂**收进选将面板顶部，紧跟牌匾居中，读序「标题 → 剩余时间 → 身份 → 候选」；
//   ② 身份占位区由 24% 面板高压到固定 64dp 的**单行提示 + 座位胶囊**，删掉无意义的自转牌背；
//   ③ 底部按钮改为居中排布，不再用 40% 空白占位把按钮挤到右侧；
//   ④ 身份仍是「分配中…（开局揭晓）」，但**不再在候选卡上打「主公」角标**——
//      那个角标是「主公候选池」标记，被误读成玩家身份，已移除（身份文案在 GamePage 开局给出）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../ask"
import "../js/layout.js" as Layout

Item {
    id: root

    readonly property var ask: gameClient.currentAsk
    // ★field 13 hero_candidates：hero id 字符串列表（双端解码同口径）
    readonly property var candidates: ask && ask.hero_candidates ? ask.hero_candidates : []
    // ★4.5.8 / V4-22 复审修复：PVE 判定必须取**服务端会话**这个权威数据源，
    //   不能用 AppUi.matchKind —— 后者默认就是 "pve"（AppUi.qml:20），普通场
    //   没有任何地方改它，旧实现会让普通场选将页也显示「AI · N 号位」并丢失
    //   「身份分配中…」占位（4.5.8 强制约束 5 / V4-22 恒显）。与 GamePage
    //   confirmExit() 的 PVE 判定同口径：sessionId > 0 才是 PVE 会话。
    readonly property bool pve: Number(gameClient.sessionId) > 0
    readonly property int seatCount: {
        // PVE 用 createPveSession 的本地 seatCount；普通场用 roomInfo；兜底 G-20
        if (root.pve && AppUi.pveSeatCount > 0) return AppUi.pveSeatCount;
        var n = Number(gameClient.roomInfo.seat_count ? gameClient.roomInfo.seat_count : 0);
        return n > 0 ? n : 8;
    }
    readonly property int totalMs: ask && ask.timeout_ms ? Number(ask.timeout_ms) : 0

    property int selected: -1
    property int remaining: totalMs
    property bool timedOut: false
    property string hoverHeroId: ""          // hover 技能全文
    property bool skillPanelOpen: false      // 「查看技能」全文面板

    onTotalMsChanged: { root.remaining = root.totalMs; root.timedOut = false; }
    onCandidatesChanged: root.selected = -1

    Timer {
        interval: 200
        repeat: true
        running: !root.timedOut && root.remaining > 0
        onTriggered: {
            root.remaining = Math.max(0, root.remaining - interval);
            if (root.remaining === 0) root.timedOut = true;   // 超时走 G-03 系统代答
        }
    }

    function confirm() {
        if (root.selected < 0 || root.timedOut) return;
        gameClient.answerAsk({ indices: [root.selected] });   // 9.2/9.3 下标语义
    }

    function heroIdAt(i) {
        return String(root.candidates[i] !== undefined ? root.candidates[i] : "");
    }

    InkScene {
        anchors.fill: parent
        seed: 17
        calligraphyText: "选择武将"
    }

    GiltFrame {
        id: panel
        anchors.top: parent.top
        anchors.topMargin: SgsTheme.size("gapLg")
        anchors.horizontalCenter: parent.horizontalCenter
        width: Layout.lobbyW(root.width)
        height: Layout.lobbyH(root.height) - SgsTheme.size("gapLg") * 2
        clipContent: true

        // ---- 顶部牌匾 ----
        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            text: "选择武将"
        }

        // ---- 倒计时（面板内、牌匾正下方居中；4.5.8）----
        Row {
            id: timerRow
            anchors.top: title.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.horizontalCenter: parent.horizontalCenter
            height: SgsTheme.dp(24)
            spacing: SgsTheme.size("gapMd")

            CountdownBar {
                width: Math.min(panel.width * 0.42, SgsTheme.dp(340))
                height: SgsTheme.dp(10)
                anchors.verticalCenter: parent.verticalCenter
                totalMs: root.totalMs
                remainingMs: root.remaining
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: root.timedOut ? "已超时：由系统代选"
                                    : ("剩余 " + Math.ceil(root.remaining / 1000) + " 秒")
                color: root.timedOut ? SgsTheme.color.textDanger : SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // ---- 身份 / 座位区（固定 64dp，单行提示 + 座位胶囊）----
        Item {
            id: roleArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: timerRow.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            height: SgsTheme.dp(64)

            // ★4.5.8 强制约束 5 / V4-22：身份占位**恒显**，不提前揭晓。
            //   2026-11-22：合并成一行，字号回到 caption，右侧座位胶囊同排。
            Text {
                id: roleHint
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                text: "身份分配中…（开局揭晓）"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.caption
            }

            // ★7.1.3：座位状态条 —— 本人「你」+ 其余座位。
            //   ★2026-11-22 修复：旧实现用「按座位数均分宽度」硬压芯片，
            //     「AI 2 号位 选将中」在 5/8 人局下必然溢出并互相覆盖。
            //     现改为**按内容自适应宽度**：芯片只放座位号 + 一个状态圆点，
            //     「选将中/已选」由圆点颜色表达（行业标准做法，避免长文案）。
            //   ★不显示 AI 的倒计时（协议不下发 AI 的选将进度；编造动画就是假状态）。
            Row {
                id: pveStrip
                visible: root.pve
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                height: SgsTheme.dp(28)
                spacing: SgsTheme.size("gapSm")
                readonly property real chipH: SgsTheme.dp(24)
                readonly property real dotSize: SgsTheme.dp(7)

                function aiPicked(seat) {
                    var row = gameClient.players ? gameClient.players.playerAt(seat) : ({});
                    return row && row.heroId !== undefined && String(row.heroId).length > 0;
                }

                // 本人
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: selfBody.implicitWidth + SgsTheme.size("gapSm") * 2
                    height: pveStrip.chipH
                    radius: SgsTheme.radius.pill
                    color: SgsTheme.color.bgControl
                    border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
                    border.color: SgsTheme.color.goldBright
                    Row {
                        id: selfBody
                        anchors.centerIn: parent
                        spacing: SgsTheme.size("gapXs")
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "你"
                            color: SgsTheme.color.goldBright
                            font.pixelSize: SgsTheme.font.caption
                            font.bold: true
                        }
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: pveStrip.dotSize
                            height: pveStrip.dotSize
                            radius: width / 2
                            color: root.selected >= 0 ? SgsTheme.color.goldBright
                                                      : SgsTheme.color.bgPanel
                            border.width: 1
                            border.color: SgsTheme.color.goldDim
                        }
                    }
                }

                Repeater {
                    model: Math.max(0, root.seatCount - 1)
                    delegate: Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: aiBody.implicitWidth + SgsTheme.size("gapSm") * 2
                        height: pveStrip.chipH
                        radius: SgsTheme.radius.pill
                        color: SgsTheme.color.bgPanel
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        border.color: pveStrip.aiPicked(index + 1) ? SgsTheme.color.goldBright
                                                                   : SgsTheme.color.goldDim
                        Row {
                            id: aiBody
                            anchors.centerIn: parent
                            spacing: SgsTheme.size("gapXs")
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "AI " + (index + 2)
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                            }
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: pveStrip.dotSize
                                height: pveStrip.dotSize
                                radius: width / 2
                                color: pveStrip.aiPicked(index + 1) ? SgsTheme.color.goldBright
                                                                    : SgsTheme.color.bgPanel
                                border.width: 1
                                border.color: SgsTheme.color.goldDim
                            }
                        }
                    }
                }
            }

            // 普通场座位状态条（同口径：座位号 + 状态圆点）。
            Row {
                id: normalStrip
                visible: !root.pve
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                height: SgsTheme.dp(28)
                spacing: SgsTheme.size("gapSm")
                readonly property real chipH: SgsTheme.dp(22)
                readonly property real dotSize: SgsTheme.dp(6)

                function seatPicked(seat) {
                    // 「已选」态：players 更新 heroId 后自动亮起（数据驱动，不猜测）
                    var p = gameClient.players ? gameClient.players.playerAt(seat) : ({});
                    return p && p.heroId !== undefined && String(p.heroId).length > 0;
                }

                Repeater {
                    model: root.seatCount
                    delegate: Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        readonly property bool self: index === gameClient.mySeat
                        readonly property bool picked: normalStrip.seatPicked(index)
                        width: seatBody.implicitWidth + SgsTheme.size("gapSm") * 2
                        height: normalStrip.chipH
                        radius: SgsTheme.radius.pill
                        color: self ? SgsTheme.color.bgControl : SgsTheme.color.bgPanel
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        border.color: (self || picked) ? SgsTheme.color.goldBright
                                                       : SgsTheme.color.goldDim

                        Row {
                            id: seatBody
                            anchors.centerIn: parent
                            spacing: SgsTheme.size("gapXs")
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: self ? "你" : (index + 1) + " 号"
                                color: self ? SgsTheme.color.goldBright : SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                                font.bold: self
                            }
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: normalStrip.dotSize
                                height: normalStrip.dotSize
                                radius: width / 2
                                color: picked ? SgsTheme.color.goldBright : SgsTheme.color.bgPanel
                                border.width: 1
                                border.color: SgsTheme.color.goldDim
                            }
                        }
                    }
                }
            }
        }

        // ---- 候选武将区（9.2 第 17 行：HeroPickPage 整页承载 + HeroPickPanel 候选区组件）----
        // ★候选来源 = currentAsk.hero_candidates（field 13），下标即候选下标（9.3 白名单）。
        //   卡片渲染 / 选中上浮 / hover 技能全文全部收在 ask/HeroPickPanel.qml，
        //   本页只负责「哪一个是选中的」与「确定提交」。
        HeroPickPanel {
            id: pickPanel
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: roleArea.bottom
            anchors.topMargin: SgsTheme.size("gapXs")
            anchors.bottom: bottomRow.top
            anchors.bottomMargin: SgsTheme.size("gapSm")
            candidates: root.candidates
            selected: root.selected
            onPicked: root.selected = index
            onActivated: { root.selected = index; root.confirm(); }
            onHoverHeroIdChanged: root.hoverHeroId = pickPanel.hoverHeroId
        }

        // ---- 底部操作：居中「确定」+「查看技能」（无「取消 / 结束出牌」）----
        Row {
            id: bottomRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapLg")

            GiltButton {
                text: "确定"
                enabled: root.selected >= 0 && !root.timedOut
                onClicked: root.confirm()
            }
            GiltButton {
                text: root.skillPanelOpen ? "收起技能" : "查看技能"
                primary: false
                enabled: root.selected >= 0 || root.skillPanelOpen
                onClicked: root.skillPanelOpen = !root.skillPanelOpen
            }
        }
    }

    // ---- 「查看技能」全文面板（SkillTooltip，选中武将）----
    SkillTooltip {
        visible: root.skillPanelOpen && root.selected >= 0
        anchors.right: panel.right
        anchors.rightMargin: SgsTheme.size("gapMd")
        anchors.bottom: panel.bottom
        anchors.bottomMargin: SgsTheme.size("gapXl")
        width: panel.width * 0.36
        height: panel.height * 0.5
        heroId: root.selected >= 0 ? root.heroIdAt(root.selected) : ""
        heroName: root.selected >= 0 && gameClient.heroInfo(root.heroIdAt(root.selected)).name
                  ? String(gameClient.heroInfo(root.heroIdAt(root.selected)).name) : ""
        skills: root.selected >= 0 ? gameClient.heroSkills(root.heroIdAt(root.selected)) : []
    }
}
