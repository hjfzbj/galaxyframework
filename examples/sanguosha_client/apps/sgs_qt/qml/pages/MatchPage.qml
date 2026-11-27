// qml/pages/MatchPage.qml —— 匹配 AI 过程画面（7.1.3）/ 竞技场占位（7.2），两态同一套几何
//
// ★为什么一个页面两态：方案书 7.1.3 与 7.2 要求「与 7.1.3 同一套几何与 GiltFrame 牌匾」，
//   且 S10 启用竞技场时只换数据源、页面零改动（2349–2350 行）。用 matchKind 分两段内容，
//   几何与层级只有一份。
// ★PVE 态只做"匹配到 AI"的过程表演：**立即** createPveSession（调用方已经发了），
//   本页不做任何协议请求、不排队（7.1.3 时序 ①）。
// ★2026-11-25：服务端开局信息已提前到选将前下发，**不能**因此跳过本页 ——
//   Route 中 matching 优先于 inGame，本页用「AI 逐个加入（300ms/位）+ 最短展示时长」
//   把匹配过程完整演完，再退出到对局页面。
// ★comingSoon 态**绝不调用 startMatch()**（0x1082），也不排队计时（V4-13 / V7-9）。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../components"
import "../fx"
import "../js/layout.js" as Layout

Item {
    id: root

    readonly property bool comingSoon: AppUi.matchKind === "comingSoon"
    readonly property int seatCount: Math.max(2, AppUi.pveSeatCount)
    readonly property int aiCount: Math.max(0, root.seatCount - 1)
    // ★2026-11-25：AI 逐个加入的节拍（每 300ms 点亮一位，可清晰看到过程）
    readonly property int aiJoinStepMs: 300
    // 7.1.3 ②：最短展示时长 = max(主题下限, AI 全部加入完毕 + 一拍收尾)
    readonly property int minShowMs: Math.max(
        SgsTheme.timing.matchMinShowMs,
        root.aiCount * root.aiJoinStepMs + SgsTheme.anim.turn)
    // 已加入的 AI 数（进度文案用）
    readonly property int joinedAi: Math.min(root.aiCount,
        Math.floor(root.elapsedMs / root.aiJoinStepMs))

    // 7.1.3 座位胶囊：chipW 只是上限，实际宽度必须让 seatCount 枚胶囊 + 间隔 + 内边距
    // 塞进牌匾（否则 5 人局首尾两枚会被牌匾裁掉）。公式唯一实现在 layout.js。
    readonly property real chipGapPx: Layout.chipGap(width)
    readonly property real chipW: Layout.matchChipWidth(
        Layout.chipW(width), Layout.matchPanelW(width), root.seatCount,
        root.chipGapPx, SgsTheme.size("gapLg"))

    // pve 态运行期状态
    property bool sessionReady: false      // 收到 pveSessionStarted
    property int  elapsedMs: 0             // 本地单调钟（不是服务端排队计时）
    property bool success: false

    Timer {
        interval: 100
        repeat: true
        running: !root.comingSoon && !root.success
        onTriggered: {
            root.elapsedMs += interval;
            // 7.1.3 ③：退出条件 = 会话已建 **且** 已展示 ≥ minShowMs
            if (root.sessionReady && root.elapsedMs >= root.minShowMs) root.success = true;
        }
    }

    // 匹配成功过渡：240ms 后退出匹配页 —— 此时 inGame 已为 true，
    //   route.js 自然落到对局页面（选将对话框以浮层压在对局桌面上）
    Timer {
        interval: SgsTheme.anim.turn
        running: root.success
        onTriggered: AppUi.matching = false;
    }

    // 匹配成功过渡：240ms 内 opacity 1→0 渐隐后进入对局页面（仅 opacity，零资源）
    NumberAnimation on opacity {
        running: root.success && !SgsTheme.reduceMotion
        from: 1.0
        to: 0.0
        duration: SgsTheme.anim.turn
    }

    Connections {
        target: gameClient
        function onPveSessionStarted() { root.sessionReady = true; }
        function onPveSessionEnded() {
            AppUi.matching = false;
            AppUi.toast("人机对战会话已结束");
        }
        // 7.1.3 ⑤「失败立即退出」：建会话被拒（如 10002）等任何错误都不得把
        //   用户卡死在匹配画面。中文 Toast 由 main.qml 统一错误提示承担，不重复弹。
        function onErrorOccurred(code, msg) {
            if (AppUi.matching && !root.comingSoon) root.cancelMatch(false);
        }
    }

    // 三段状态文字（7.1.3 状态文字）：逐个加入期间显示进度，全部加入后宣告结果
    readonly property string stateText: {
        if (root.success) return "准备进入对局";
        if (root.joinedAi < root.aiCount) {
            return "正在为您匹配 AI 对手…（" + root.joinedAi + "/" + root.aiCount + "）";
        }
        if (root.sessionReady) return "已找到 " + root.aiCount + " 位 AI 对手";
        return "正在匹配对手…";
    }
    // 状态推进 → 重放 glowBreath（FontFx 的 label 初始 opacity=0，必须 play 才显形）
    onStateTextChanged: stateFx.play()
    Component.onCompleted: stateFx.play()

    InkScene {
        anchors.fill: parent
        seed: 29
        calligraphyText: root.comingSoon ? "竞技场" : "匹配对手"
    }

    // ======================= 中央牌匾（两态共用） =======================
    GiltFrame {
        id: panel
        anchors.centerIn: parent
        width: Layout.matchPanelW(root.width)
        height: Layout.matchPanelH(root.height)
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            text: root.comingSoon ? "竞技场" : (root.success ? "匹配成功" : "匹配对手")
        }

        // 7.2：牌匾右下朱砂「筹备中」印章
        SealTag {
            visible: root.comingSoon
            text: "筹备中"
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: SgsTheme.size("gapLg")
        }

        // ---------------- PVE 态 ----------------
        Item {
            id: pveBody
            visible: !root.comingSoon
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: title.bottom
            anchors.bottom: parent.bottom

            // ★纵向流式排布，而不是"顶部锚 ring + 底部锚说明"：
            //   牌匾高度 matchPanelH 是 clamp 出来的（0.42H，300–420），在小屏/5 人局下
            //   会比内容矮，两端各锚一次就让「状态文字」与「底部说明」叠在了一起
            //   （首版 1280×800 实测踩到）。流式后内容整体居中，任何牌匾高度都不重叠。
            Column {
                id: pveCol
                anchors.centerIn: parent
                width: parent.width
                // ★牌匾高度是 clamp(0.42H,300,420)：1024×640 下只有 300dp，
                //   ring + 胶囊 + 状态 + 说明四段用 gapMd 会顶出牌匾（实测圆环被胶囊压住）。
                //   这里压到 gapXs，并让圆环按可用高度取，保证任何档位都不重叠
                //   （★2026-11-25：1024×640 实测底部说明仍被裁掉一行 → 说明按可用高度隐藏）。
                spacing: SgsTheme.size("gapXs")

                // ① 环形进度：自绘金环 + 绕环旋转的金点（rotation 单属性动画，零 Glow/Blur）
                Item {
                    id: ring
                    anchors.horizontalCenter: parent.horizontalCenter
                    // ★尺寸取「看得清」与「塞得下」的交集：上限 font.huge*1.2=72dp（再大就抢镜），
                    //   下限 48dp（再小就退化成一个小圆点，1024×640 实测就是"一个点"）。
                    //   同时受 pveBody 高度约束——牌匾高度是 clamp(0.42H,300,420)，小屏只剩 300dp。
                    width: Math.max(44, Math.min(SgsTheme.font.huge * 1.2,
                                                 pveBody.height * 0.26))
                    height: width

                    Rectangle {
                        anchors.fill: parent
                        radius: width * 0.5
                        color: "transparent"
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderGold")))
                        border.color: SgsTheme.color.goldDim
                    }

                    Item {
                        id: ringSpinner
                        anchors.fill: parent

                        // 7.1.3：gold.bright 金弧（自绘 Shape 弧段 + rotation 单属性动画，零 Glow）
                        Shape {
                            anchors.fill: parent
                            ShapePath {
                                id: arcPath
                                strokeWidth: Math.max(3, Math.round(ring.width * 0.10))
                                strokeColor: root.success ? SgsTheme.color.goldBright
                                                          : SgsTheme.color.gold
                                fillColor: "transparent"
                                capStyle: ShapePath.RoundCap
                                readonly property real r: Math.max(1, (ring.width - strokeWidth) / 2)
                                readonly property real c: ring.width / 2
                                startX: arcPath.c
                                startY: arcPath.c - arcPath.r
                                PathArc {
                                    x: arcPath.c + arcPath.r
                                    y: arcPath.c
                                    radiusX: arcPath.r
                                    radiusY: arcPath.r
                                    direction: PathArc.Clockwise
                                }
                            }
                        }

                        // reduceMotion 时静止（8.3.3 ②：只保留状态变化，几何不变）
                        RotationAnimation on rotation {
                            running: !SgsTheme.reduceMotion
                            from: 0
                            to: 360
                            duration: SgsTheme.reduceMotion ? 0 : SgsTheme.anim.breath * 2
                            loops: Animation.Infinite
                        }
                    }
                }

                // ② 座位胶囊行（宽度由 7.1.3 公式派生，且必须塞进牌匾内）
                Row {
                    id: chipRow
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: root.chipGapPx

                    // 第 1 枚：「你」
                    Rectangle {
                        width: root.chipW
                        height: width * 1.25
                        radius: SgsTheme.radius.sm
                        color: SgsTheme.color.bgPanel
                        border.width: Math.max(1, Math.round(SgsTheme.size("borderThick")))
                        border.color: SgsTheme.color.goldBright

                        Column {
                            anchors.centerIn: parent
                            spacing: SgsTheme.size("gapXs")
                            // 自绘头像占位（零位图，与 SeatCard 同源剪影）
                            Item {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: parent.parent.width * 0.46
                                height: width
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: Math.round(parent.width * 0.44)
                                    height: Math.round(parent.height * 0.30)
                                    radius: width * 0.5
                                    color: SgsTheme.color.inkSilhouette
                                }
                                Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    anchors.bottom: parent.bottom
                                    width: Math.round(parent.width * 0.56)
                                    height: Math.round(parent.height * 0.28)
                                    radius: width * 0.5
                                    color: SgsTheme.color.inkSilhouette
                                }
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: "你"
                                color: SgsTheme.color.goldBright
                                font.pixelSize: SgsTheme.font.caption
                            }
                        }
                    }

                    // 其余 AI 座位：每 aiJoinStepMs(300ms) 由暗转金逐个点亮（可见的加入过程）
                    Repeater {
                        model: root.aiCount
                        delegate: Rectangle {
                            readonly property int litAtMs: root.aiJoinStepMs * (index + 1)
                            readonly property bool lit: root.success
                                                        || root.elapsedMs >= litAtMs
                                                        || SgsTheme.reduceMotion
                            width: root.chipW
                            height: width * 1.25
                            radius: SgsTheme.radius.sm
                            color: lit ? SgsTheme.color.bgPanel : SgsTheme.color.overlayDark
                            opacity: lit ? 1.0 : 0.55
                            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            border.color: lit ? SgsTheme.color.gold : SgsTheme.color.goldDim
                            // ★加入瞬间轻微放大，强化「逐个加入」的可见性
                            scale: lit ? 1.0 : 0.92

                            Behavior on opacity {
                                // 7.1.3「240ms/枚」：点亮过渡取 anim.turn(240)，不是 anim.switch(120)
                                NumberAnimation { duration: SgsTheme.anim.turn }
                            }
                            Behavior on scale {
                                NumberAnimation { duration: SgsTheme.anim.turn }
                            }

                            // ★两行文字必须各自定位：首版两个 Text 都缺垂直锚点，都落在 y=0，
                            //   "AI" 被 "N号位" 完全盖住（1280×800 实测只剩号位、没有 AI）。
                            //   这里用居中 Column，与左侧「你」胶囊的排布同构。
                            Column {
                                anchors.centerIn: parent
                                spacing: SgsTheme.size("gapXs")

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    // ★胶囊只有 ~73dp 宽："AI · 2号位" 一行放不下（实测溢出压边），
                                    //   拆成两行；号位信息由下方文字承担
                                    text: "AI"
                                    color: lit ? SgsTheme.color.textGold : SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.body
                                    font.bold: true
                                }
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: (index + 2) + "号位"
                                    color: lit ? SgsTheme.color.textMain : SgsTheme.color.textDim
                                    font.pixelSize: SgsTheme.font.caption
                                }
                            }
                        }
                    }
                }

                // ③ 状态文字 + 等待计时
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    // ★gapLg 而不是 gapMd：状态文字以「…」收尾，紧跟计时会被读成
                    //   "对手…已等待 1.8 s" 一坨（1280×800 实测）。
                    spacing: SgsTheme.size("gapLg")

                    // 7.1.3 书法光效：FontFx glowBreath = 2 层半透明金矩形 opacity 呼吸
                    //   （3.7.1 廉价手段白名单，零 Glow/Blur）。不用 8.2.4 PhaseGlowLabel：
                    //   它是"外层字号 +2 描边 + 内层描边"，在 title 号上逐字累积漂移出重影
                    //   （1280×800 实测）；FontFx 的矩形呼吸不碰字形渲染，无此问题。
                    FontFx {
                        id: stateFx
                        text: root.stateText
                        fontStyle: "title"
                        colorScheme: "gold"
                        mode: "glowBreath"
                        // 1024×640 下默认字距 2 会把状态行撑到牌匾边缘，收紧到 0
                        letterSpacing: 0
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        // ★本地单调钟，不是服务端排队计时（7.1.3）
                        text: "已等待 " + (root.elapsedMs / 1000).toFixed(1) + " s"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                }

                // ④ 底部说明（牌匾过矮时隐藏，避免被 clipContent 裁成半行）
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: pveBody.height >= SgsTheme.dp(240)
                    text: "人机对战 · 无需等待真人玩家"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.body
                }
            }
        }

        // ---------------- comingSoon 态（7.2） ----------------
        // ★主视觉唯一实现在 components/ArenaSoonPanel.qml（大厅「竞技场」页签共用，
        //   视觉零漂移）；外层只负责"牌匾标题以下"区域的锚定。
        Item {
            id: soonBody
            visible: root.comingSoon
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: title.bottom
            anchors.bottom: parent.bottom

            ArenaSoonPanel {
                anchors.fill: parent
                showBackButton: true
                onBackRequested: root.backToLobby()
            }
        }
    }

    // 牌匾外左上「返回」图标（★#190 菜单栏纯图标）/ 右下「取消匹配」主操作文字按钮
    GiltIconButton {
        visible: !root.comingSoon
        iconId: "back"
        text: "返回"
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: SgsTheme.size("gapLg")
        onClicked: root.cancelMatch()
    }

    GiltButton {
        visible: !root.comingSoon
        text: "取消匹配"
        primary: false
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: SgsTheme.size("gapLg")
        onClicked: root.cancelMatch()
    }

    // ---- 行为 ----
    // 7.1.3 / V7-4：清 matching、会话已建则离会，**保留 selectedModeId**——
    //   信息架构修订后 PVE 入口在「模式大厅 → 人机对战页签」，取消匹配回大厅该页签
    //   （路由见 4.3：selectedMode 非空 → ModeLobbyPage），无残留计时器。
    //   showToast=false 供「失败立即退出」路径复用（Toast 由统一错误提示承担）
    function cancelMatch(showToast) {
        var wasMatching = AppUi.matching;
        AppUi.matching = false;
        root.sessionReady = false;
        root.elapsedMs = 0;
        root.success = false;
        if (gameClient.sessionId > 0) gameClient.leavePveSession();
        AppUi.matchKind = "pve";
        // 7.1.3 ⑤「取消…给中文 Toast」
        if (showToast !== false && wasMatching) AppUi.toast("已取消匹配");
    }

    function backToLobby() {
        // 回模式大厅（保留 selectedModeId，不回首页）
        AppUi.matchKind = "pve";
        AppUi.matching = false;
    }
}
