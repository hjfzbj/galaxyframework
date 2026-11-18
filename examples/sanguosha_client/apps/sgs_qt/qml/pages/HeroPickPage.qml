// qml/pages/HeroPickPage.qml —— 选将页（UI 方案书 4.5.8；普通场与 PVE 完全同一套）
//
// ★本页存在的理由：服务端在 GameStartPush **之前**先发 AskPush(type=17)，
//   这段流程既不属于 RoomPage（没有对局数据）也不属于 GamePage（inGame 还没置位）。
// ★身份不在这里揭晓：本人身份 / 主公亮明 / 胜利条件由 GameStartPush 下发，
//   统一在 GamePage 的开局动画翻牌（4.5.8 强制约束 6 / 10.3.1）。
// ★候选下标来自 currentAsk.hero_candidates（field 13），**禁止按武将名匹配**（9.3 下标语义）。
//   此前误读 ask.options：真实链路 HERO_PICK 的 options 为空，候选只在 hero_candidates。
// ★交互：单击选中（金框 + 上浮 8dp）、双击直接确认、hover 展开技能全文（SkillTooltip）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../ask"
import "../js/layout.js" as Layout
import "../js/i18n.js" as I18n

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

    // ---- 选将倒计时（顶部，4.5.8）----
    Row {
        id: topTimer
        anchors.top: parent.top
        anchors.topMargin: SgsTheme.size("gapMd")
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: SgsTheme.size("gapMd")

        CountdownBar {
            width: Math.min(root.width * 0.4, SgsTheme.dp(360))
            height: SgsTheme.dp(12)
            anchors.verticalCenter: parent.verticalCenter
            totalMs: root.totalMs
            remainingMs: root.remaining
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: root.timedOut ? "已超时：由系统代选" : ("剩余 " + Math.ceil(root.remaining / 1000) + " s")
            color: root.timedOut ? SgsTheme.color.semanticDanger : SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
    }

    GiltFrame {
        id: panel
        anchors.top: topTimer.bottom
        anchors.topMargin: SgsTheme.size("gapSm")
        anchors.horizontalCenter: parent.horizontalCenter
        width: Layout.lobbyW(root.width)
        height: Layout.lobbyH(root.height) - topTimer.height - SgsTheme.size("gapLg")
        clipContent: true

        // ---- 顶部牌匾 ----
        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            text: "选择武将"
        }

        // ---- 身份占位区（面板上部 1/4）----
        Item {
            id: roleArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: title.bottom
            height: parent.height * 0.24

            // ★4.5.8 强制约束 5 / V4-22：身份占位**恒显**，普通场与 PVE 都不提前揭晓身份。
            //   PVE 时上方让位给 AI 座位状态条（7.1.3），两者按垂直偏移分层，零重叠。
            Column {
                id: roleHint
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
                // ★两种模式都上移：普通场下方还要放座位胶囊条，居中会与之叠字
                anchors.verticalCenterOffset: -roleArea.height * 0.24
                spacing: SgsTheme.size("gapXs")
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "身份分配中…"
                    color: SgsTheme.color.gold
                    font.pixelSize: SgsTheme.font.calligraphy
                }
                Text {
                    // PVE 下隐藏第二行说明，给下方 AI 胶囊让出高度（避免 1280×800 挤压）
                    visible: !root.pve
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "身份与胜利条件由开局下发，本页不提前显示"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            // ★7.1.3：PVE 座位状态条 —— 本人「你」+ seat_count−1 个「AI · N 号位」。
            //   ★不显示 AI 的倒计时（协议不下发 AI 的选将进度；编造动画就是假状态）。
            //   状态取 players.playerAt(seat).heroId：AI 由 tick_hero_pick 自动应答，
            //   应答后 heroId 才有值 → 「已选」；在此之前恒为「选将中」，语义准确。
            Row {
                id: pveStrip
                visible: root.pve
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
                // 与恒显的身份占位上下分层（4.5.8 约束 5），不吃掉 roleArea 顶部
                anchors.verticalCenterOffset: roleArea.height * 0.20
                spacing: SgsTheme.size("gapMd")
                readonly property real chipW: Math.max(SgsTheme.size("badgeSize") * 2.4,
                                                       Math.min(SgsTheme.size("cardW") * 1.15,
                                                                (roleArea.width - SgsTheme.size("gapLg") * 2)
                                                                / Math.max(1, root.seatCount)
                                                                - SgsTheme.size("gapMd")))
                // 胶囊高度按 roleArea 可用高度封顶，避免与上方身份占位叠字
                readonly property real chipH: Math.min(pveStrip.chipW * 1.15,
                                                       roleArea.height * 0.46)

                function aiPicked(seat) {
                    var row = gameClient.players ? gameClient.players.playerAt(seat) : ({});
                    return row && row.heroId !== undefined && String(row.heroId).length > 0;
                }

                // 本人
                Column {
                    spacing: SgsTheme.size("gapXs")
                    Rectangle {
                        width: pveStrip.chipW
                        height: pveStrip.chipH
                        radius: SgsTheme.radius.sm
                        color: SgsTheme.color.bgPanel
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
                        border.color: SgsTheme.color.goldBright
                        Text {
                            anchors.centerIn: parent
                            text: "你"
                            color: SgsTheme.color.goldBright
                            font.pixelSize: SgsTheme.font.card
                            font.bold: true
                        }
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: root.selected >= 0 ? "已选" : "选将中"
                        color: root.selected >= 0 ? SgsTheme.color.textGold : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                }

                Repeater {
                    model: Math.max(0, root.seatCount - 1)
                    delegate: Column {
                        spacing: SgsTheme.size("gapXs")
                        Rectangle {
                            width: pveStrip.chipW
                            height: pveStrip.chipH
                            radius: SgsTheme.radius.sm
                            color: SgsTheme.color.bgPanel
                            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            border.color: SgsTheme.color.goldDim
                            Column {
                                anchors.centerIn: parent
                                spacing: 0
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: "AI"
                                    color: SgsTheme.color.textMain
                                    font.pixelSize: SgsTheme.font.body
                                    font.bold: true
                                }
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: (index + 2) + " 号位"
                                    color: SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                            }
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: pveStrip.aiPicked(index + 1) ? "已选" : "选将中"
                            color: pveStrip.aiPicked(index + 1) ? SgsTheme.color.textGold
                                                                : SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }
                }
            }

            // 自绘牌背缓慢自转（240ms 步进循环；reduceMotion 静止）
            Item {
                id: backWrap
                anchors.right: parent.right
                anchors.rightMargin: SgsTheme.size("gapLg")
                anchors.verticalCenter: parent.verticalCenter
                width: SgsTheme.size("cardW")
                height: SgsTheme.size("cardH")

                CardBack {
                    id: cardBack
                    anchors.fill: parent
                }
                transform: Rotation {
                    id: backRot
                    origin.x: backWrap.width / 2
                    origin.y: backWrap.height / 2
                    axis { x: 0; y: 1; z: 0 }
                    angle: 0
                }
                SequentialAnimation {
                    running: !SgsTheme.reduceMotion
                    loops: Animation.Infinite
                    // 240ms 循环步进 × 36 = 8.64s/圈（缓慢自转）
                    NumberAnimation {
                        target: backRot; property: "angle"
                        from: 0; to: 360; duration: 240 * 36
                    }
                }
            }

            // 普通场座位状态条（本人「你 / 选将中」、他人「N 号位 / 选将中」）。
            // ★只服务普通场：PVE 已由上方 pveStrip 承担（7.1.3）。
            // ★2026-11-15 复审修复：旧实现把「N 号位 · 选将中」塞进固定
            //   `caption*6.4` 宽的单行胶囊，8 人时文字溢出边框、互相压叠，且整行
            //   贴着 roleArea 底边把身份占位的第二行说明压住。此前因 PVE 误判
            //   （AppUi.matchKind 恒为 pve）该分支从未被渲染，缺陷被遮住。
            //   改为：宽度按可用区间自适应 + 两行文本 + Text 显式宽与 elide；
            //   右界让开自绘牌背，配合 roleHint 上移，零重叠。
            Row {
                id: normalStrip
                visible: !root.pve
                anchors.left: parent.left
                anchors.leftMargin: SgsTheme.size("gapLg")
                anchors.right: backWrap.left
                anchors.rightMargin: SgsTheme.size("gapMd")
                anchors.bottom: parent.bottom
                anchors.bottomMargin: SgsTheme.size("gapXs")
                spacing: SgsTheme.size("gapXs")
                readonly property real chipW: Math.max(
                    SgsTheme.font.caption * 3.6,
                    (normalStrip.width
                     - (Math.max(1, root.seatCount) - 1) * SgsTheme.size("gapXs"))
                    / Math.max(1, root.seatCount))
                readonly property real chipH: Math.min(SgsTheme.font.caption * 3.0,
                                                       roleArea.height * 0.34)

                Repeater {
                    model: root.seatCount
                    delegate: Rectangle {
                        readonly property bool self: index === gameClient.mySeat
                        readonly property bool picked: {
                            // 「已选」态：players 更新 heroId 后自动亮起（数据驱动，不猜测）
                            var p = gameClient.players.playerAt(index);
                            return p && p.heroId !== undefined && String(p.heroId).length > 0;
                        }
                        width: normalStrip.chipW
                        height: normalStrip.chipH
                        radius: SgsTheme.radius.pill
                        color: self ? SgsTheme.color.bgControl : SgsTheme.color.bgPanel
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                        border.color: picked ? SgsTheme.color.goldBright : SgsTheme.color.goldDim

                        Column {
                            anchors.centerIn: parent
                            spacing: 0
                            Text {
                                width: normalStrip.chipW - 4
                                horizontalAlignment: Text.AlignHCenter
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                text: self ? "你" : (index + 1) + " 号位"
                                color: self ? SgsTheme.color.goldBright : SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                            }
                            Text {
                                width: normalStrip.chipW - 4
                                horizontalAlignment: Text.AlignHCenter
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                text: picked ? "已选" : "选将中"
                                color: picked ? SgsTheme.color.textGold : SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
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
            anchors.bottom: bottomRow.top
            candidates: root.candidates
            selected: root.selected
            onPicked: root.selected = index
            onActivated: { root.selected = index; root.confirm(); }
            onHoverHeroIdChanged: root.hoverHeroId = pickPanel.hoverHeroId
        }
        // ---- 底部操作：确定 + 查看技能（无「取消 / 结束出牌」）----
        Row {
            id: bottomRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            spacing: SgsTheme.size("gapMd")

            Item { width: parent.width * 0.4; height: 1 }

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
