// qml/components/HeroPickDialog.qml —— 对局开始前的选将对话框（2026-11-24 官方流程）
//
// ★为什么放在对局页内：匹配完成即进入对局页面（座位与主公身份先亮出），选将只是
//   压在对局桌面上的浮层，不再单独整页呈现；HeroPickPage 仅在 inGame=false 的
//   异常/旧快照场景作为兜底宿主复用本组件。
// ★身份提示：选将阶段就显示「您的身份是……」，由 AskPush 的 self_role（field 14）
//   下发；若旧服务端未下发则回退 selfSeatInfo.role，再不行才显示「身份分配中…」。
// ★非主公：左右两列 —— 左列「主公已选择」+ 主公武将图 + 本人身份；右列候选区 +
//   底部倒计时。主公：单列 —— 顶部本人身份、中间候选区、底部倒计时。
// ★候选下标来自 currentAsk.hero_candidates（field 13），禁止按名字匹配（9.3）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import Sgs.Ui 1.0
import "../controls"
import "../ask"
import "../js/i18n.js" as I18n

Item {
    id: root

    // ★由宿主注入（GamePage 浮层 / HeroPickPage 兜底页）
    property var ask: gameClient.currentAsk
    property bool reduceMotion: false

    readonly property var candidates: ask && ask.hero_candidates ? ask.hero_candidates : []
    readonly property int totalMs: ask && ask.timeout_ms ? Number(ask.timeout_ms) : 0
    // AskPush 优先；旧服务端缺字段时回退座位信息；255 = 未分配
    readonly property int selfRole: {
        var r = ask && ask.self_role !== undefined ? Number(ask.self_role) : 255;
        if (r === 255) {
            var si = gameClient.selfSeatInfo ? gameClient.selfSeatInfo : ({});
            if (si && si.role !== undefined) r = Number(si.role);
        }
        return r;
    }
    readonly property bool isLord: root.selfRole === 0
    readonly property bool roleKnown: root.selfRole >= 0 && root.selfRole <= 3

    // ---- 主公选择的武将（非主公时展示）----
    readonly property string lordHeroId: {
        var h = ask && ask.lord_hero_id !== undefined ? String(ask.lord_hero_id) : "";
        if (h.length > 0) return h;
        var seat = ask && ask.lord_seat !== undefined ? Number(ask.lord_seat) : -1;
        if (seat < 0) seat = 0;
        var row = gameClient.players ? gameClient.players.playerAt(seat) : ({});
        return row && row.heroId !== undefined ? String(row.heroId) : "";
    }
    readonly property var lordHeroInfo: root.lordHeroId.length > 0
                                        ? gameClient.heroInfo(root.lordHeroId) : ({})
    readonly property string lordHeroName: root.lordHeroInfo && root.lordHeroInfo.name
                                           ? String(root.lordHeroInfo.name) : ""

    property int selected: -1
    property int remaining: root.totalMs
    property bool timedOut: false
    property string hoverHeroId: ""

    // 单列（主公）也要容得下 5 张候选卡的完整牌面（窄窗由宿主按窗口宽再收敛）
    implicitWidth: root.isLord ? SgsTheme.dp(920) : SgsTheme.dp(1040)
    implicitHeight: root.isLord ? SgsTheme.dp(560) : SgsTheme.dp(560)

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
        AppUi.heroPickSubmitted = true;
    }

    function heroIdAt(i) {
        return String(root.candidates[i] !== undefined ? root.candidates[i] : "");
    }

    function roleColor(r) {
        if (r === 0) return SgsTheme.color.roleLord;
        if (r === 1) return SgsTheme.color.roleLoyal;
        if (r === 2) return SgsTheme.color.roleRebel;
        if (r === 3) return SgsTheme.color.roleRenegade;
        return SgsTheme.color.textDim;
    }

    GiltFrame {
        anchors.fill: parent
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            text: root.isLord ? "主公选将" : "选择武将"
        }

        // ===================== 非主公：左右两列 =====================
        Row {
            id: cols
            visible: !root.isLord
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: title.bottom
            anchors.bottom: parent.bottom
            anchors.leftMargin: SgsTheme.size("gapMd")
            anchors.rightMargin: SgsTheme.size("gapMd")
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.bottomMargin: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapMd")

            // ---- 左列：主公已选择 + 主公武将 + 本人身份 ----
            Column {
                width: Math.min(SgsTheme.dp(230), cols.width * 0.30)
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                spacing: SgsTheme.size("gapSm")

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.lordHeroId.length > 0 ? "主公已选择" : "主公正在选将…"
                    color: SgsTheme.color.goldBright
                    font.pixelSize: SgsTheme.font.body
                    font.bold: true
                }

                Item {
                    id: lordPortrait
                    width: parent.width
                    height: Math.round(width / Math.max(0.4, SgsTheme.ratio.hero))
                    clip: true

                    // ★3.5 兜底纪律：剪影常驻底层，武将图叠在上面；缺图时 provider
                    //   返回全透明 → 剪影与姓名/势力自然透出，QML 不写资源存在性分支。
                    HeroSilhouette {
                        anchors.fill: parent
                        heroName: root.lordHeroName
                        kingdom: root.lordHeroInfo && root.lordHeroInfo.kingdom !== undefined
                                 ? Number(root.lordHeroInfo.kingdom) : -1
                    }
                    Image {
                        anchors.fill: parent
                        source: root.lordHeroId.length > 0
                                ? ("image://sgs/hero/" + root.lordHeroId) : ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                    }
                    Rectangle {
                        visible: root.lordHeroId.length > 0
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: SgsTheme.dp(26)
                        color: SgsTheme.color.bgPanel
                        opacity: 0.86
                        Text {
                            anchors.centerIn: parent
                            text: root.lordHeroName
                            color: SgsTheme.color.goldBright
                            font.pixelSize: SgsTheme.font.caption
                            font.bold: true
                        }
                    }
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.roleKnown ? ("您的身份是" + I18n.roleName(root.selfRole))
                                         : "您的身份分配中…"
                    color: root.roleColor(root.selfRole)
                    font.pixelSize: SgsTheme.font.body
                    font.bold: true
                }
            }

            // ---- 右列：候选武将 + 底部倒计时 ----
            Column {
                width: cols.width - Math.min(SgsTheme.dp(230), cols.width * 0.30)
                       - cols.spacing
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                spacing: SgsTheme.size("gapSm")

                HeroPickPanel {
                    id: pickPanel
                    width: parent.width
                    height: parent.height - timerRow.height - parent.spacing
                    candidates: root.candidates
                    selected: root.selected
                    onPicked: root.selected = index
                    onActivated: { root.selected = index; root.confirm(); }
                    onHoverHeroIdChanged: root.hoverHeroId = pickPanel.hoverHeroId
                }

                Row {
                    id: timerRow
                    width: parent.width
                    height: SgsTheme.dp(30)
                    spacing: SgsTheme.size("gapSm")

                    CountdownBar {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(SgsTheme.dp(120), parent.width - confirmBtn.width
                                        - timerText.width - parent.spacing * 2)
                        height: SgsTheme.dp(10)
                        totalMs: root.totalMs
                        remainingMs: root.remaining
                    }
                    Text {
                        id: timerText
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.timedOut ? "已超时：由系统代选"
                                            : ("剩余 " + Math.ceil(root.remaining / 1000) + " 秒")
                        color: root.timedOut ? SgsTheme.color.textDanger : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                    GiltButton {
                        id: confirmBtn
                        anchors.verticalCenter: parent.verticalCenter
                        text: "确定"
                        enabled: root.selected >= 0 && !root.timedOut
                        onClicked: root.confirm()
                    }
                }
            }
        }

        // ===================== 主公：单列 =====================
        Column {
            id: lordCol
            visible: root.isLord
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: title.bottom
            anchors.bottom: parent.bottom
            anchors.leftMargin: SgsTheme.size("gapMd")
            anchors.rightMargin: SgsTheme.size("gapMd")
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.bottomMargin: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapSm")

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: root.roleKnown ? ("您的身份是" + I18n.roleName(root.selfRole))
                                     : "您的身份分配中…"
                color: root.roleColor(root.selfRole)
                font.pixelSize: SgsTheme.font.body
                font.bold: true
            }

            HeroPickPanel {
                id: lordPickPanel
                width: parent.width
                height: parent.height - lordTimerRow.height - identityText.height
                        - parent.spacing * 2
                candidates: root.candidates
                selected: root.selected
                onPicked: root.selected = index
                onActivated: { root.selected = index; root.confirm(); }
                onHoverHeroIdChanged: root.hoverHeroId = lordPickPanel.hoverHeroId
            }

            Row {
                id: lordTimerRow
                width: parent.width
                height: SgsTheme.dp(30)
                spacing: SgsTheme.size("gapSm")

                CountdownBar {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(SgsTheme.dp(120), parent.width - lordConfirm.width
                                    - lordTimerText.width - parent.spacing * 2)
                    height: SgsTheme.dp(10)
                    totalMs: root.totalMs
                    remainingMs: root.remaining
                }
                Text {
                    id: lordTimerText
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.timedOut ? "已超时：由系统代选"
                                        : ("剩余 " + Math.ceil(root.remaining / 1000) + " 秒")
                    color: root.timedOut ? SgsTheme.color.textDanger : SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
                GiltButton {
                    id: lordConfirm
                    anchors.verticalCenter: parent.verticalCenter
                    text: "确定"
                    enabled: root.selected >= 0 && !root.timedOut
                    onClicked: root.confirm()
                }
            }
        }

        // 主公身份文案（供 lordCol 高度计算引用）
        Text { id: identityText; visible: false; text: "身份" }
    }

    // ---- hover 技能全文（跟随候选卡，不占用固定版面）----
    SkillTooltip {
        visible: root.hoverHeroId.length > 0
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: SgsTheme.size("gapMd")
        anchors.bottomMargin: SgsTheme.size("gapXl")
        width: parent.width * 0.34
        height: parent.height * 0.46
        heroId: root.hoverHeroId
        heroName: gameClient.heroInfo(root.hoverHeroId).name
                  ? String(gameClient.heroInfo(root.hoverHeroId).name) : ""
        skills: gameClient.heroSkills(root.hoverHeroId)
    }
}
