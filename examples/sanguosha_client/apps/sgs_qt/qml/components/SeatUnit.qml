// qml/components/SeatUnit.qml —— 他人武将卡（UI 方案书 8.2.1 / 8.2.4 / 8.3 / 8.4 / 8.10 / 8.11.2）
//
// ★本组件只做「按归一化比例锚定的展示叠层」：所有坐标以自身 W × H（H = W / r_h）
//   为基准，来源于 8.1.3 的运行时求解结果，页面不得再写死 8 人坐标表。
// ★规则红线（1.3 约束① / 8.9 / 8.10）：距离 / 攻击范围 / 合法目标 / 技能能否发动
//   一律来自 C++ Query，QML 不自算；技能区只呈现「有哪些技能、叫什么、类型、描述」。
// ★8.2.4 三段紧挨：PhaseGlowLabel 底边 y=0.815 == SeatTimerBar 顶边 y=0.815（间距 0），
//   唯一留白是 breathGap（0.72→0.745）；三者共用同一个 SeatTurnStrip Item，缩放不散开。
// ★8.2.5 hover：鼠标进入武将图区 200ms 后发 hoverHero(info)，离开立即发 hoverLeft()；
//   浮层本体 HeroDetailCard 挂在 main.qml 根部（z=25），本组件不承载浮层。
// ★★V8-46 隐私红线：本组件只读 askState 的 decider_seat / type / timeout_ms 三个公开字段，
//   绝不接触 options / hero_candidates / card id / prompt 明文 / 手牌 / 判定区内容。
import QtQuick 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../js/format.js" as Fmt
import "../js/i18n.js" as I18n

Item {
    id: root
    objectName: "sgs.seatUnit"

    // ---- 由页面注入（全部是展示层入参，不含规则判断）----
    property int seatNo: -1
    property var player: ({})
    property int mySeat: -1
    property int seatCount: 8
    property int turnSeat: -1
    property int phaseId: -1
    property int lordSeat: -1
    property int deciderSeat: -1          // askState.decider_seat（公开）
    property string askType: ""           // askState.type（公开）
    property int timerTotalMs: 0
    property int timerRemainingMs: 0
    property string timerMode: "static"   // exact(askState) / reference(C-04) / static
    property bool reduceMotion: false
    property bool isTarget: false         // queryLegalTargets(cardId) 的结果
    property int distance: -1            // distanceTo(mySeat, seatNo)
    property int attackRange: -1         // attackRangeOf(mySeat)
    property string guess: "?"           // 纯本地身份推测标注（8.2.1 红线）
    property bool replayMode: false      // 回放页不显示身份推测下拉
    property bool hideOptional: false    // 8.1.3 降级链 ②：隐藏距离胶囊 / 装备文字缩写
    property var skills: []              // heroSkills(heroId) + grantedSkills
    // 8.10.2：本座位「限定 / 觉醒技已发动」的纯本地标记表 { skillId: true }。
    // ★不是规则状态：只由 EVT_SKILL_FIRE(12) 点亮，不上传、不写 state_、不入录像。
    property var usedSkills: ({})
    // 8.10.2 技能发动金光脉冲（240ms，纯 opacity）：只照亮命中的那一枚 chip
    property string firedSkillId: ""
    property int firedSeq: 0
    property real skillPulse: 0
    signal hoverHero(var info)
    signal hoverLeft()
    // ★不能叫 guessChanged：QML 会为 `property string guess` 自动生成同名无参信号，
    //   显式定义带参同名信号会报 "Duplicate signal name"，整个座位环类型直接不可用。
    signal guessPicked(int seat, string value)
    signal seatClicked(int seat)

    // ---- 派生展示值（只读）----
    readonly property bool occupied: !!(root.player && root.player.seat !== undefined)
    readonly property bool roleLocked: !!(root.player && (root.player.roleRevealed === true
                                                         || root.player.alive === false))
    readonly property bool isLord: root.lordSeat >= 0 && root.lordSeat === root.seatNo
    readonly property bool isCurrent: root.turnSeat >= 0 && root.turnSeat === root.seatNo
    readonly property bool isDecider: root.deciderSeat >= 0 && root.deciderSeat === root.seatNo
    readonly property bool timerExact: root.timerMode === "exact" && root.isDecider
    readonly property bool timerReference: root.timerMode === "reference" && root.isCurrent
    // 8.2.4：座位阶段文字要「出牌阶段」四字，SgsIcons.phaseName 只给短名「出牌」；
    //   255 = SKIPPED 显「跳过」，不追加「阶段」。
    readonly property string phaseText: {
        var p = Number(root.phaseId);
        if (p === 255) return "跳过";
        var n = SgsIcons.phaseName(p);
        return n.length > 0 ? (n + "阶段") : "—";
    }
    readonly property string heroId: String(root.player && root.player.heroId ? root.player.heroId : "")
    readonly property string heroName: String(root.player && root.player.heroName
                                              ? root.player.heroName : root.heroId)
    readonly property string kingdomName: String(root.player && root.player.kingdomName
                                                  ? root.player.kingdomName : "?")
    readonly property int hp: root.player && root.player.hp !== undefined ? Number(root.player.hp) : 0
    readonly property int maxHp: root.player && root.player.maxHp !== undefined ? Number(root.player.maxHp) : 0
    readonly property int handCount: root.player && root.player.handCount !== undefined
                                     ? Number(root.player.handCount) : 0
    readonly property var judgeArea: root.player && root.player.judgeArea ? root.player.judgeArea : []
    readonly property var equipSlots: root.player && root.player.equipSlots ? root.player.equipSlots : []
    readonly property real breathGap: Math.max(3, Math.min(6, Math.round(0.025 * height)))
    // ★8.2.4 / V8-43：条区总高恒 0.125H（= 底部信息带 0.845H − 条区 0.72H），三段
    //   0.025（呼吸）+ 0.065（文字）+ 0.035（条）= 0.125 精确闭合。
    //   ★方案书原文给文字 0.07H，三段合计 0.13H > 0.125H，末条会压到底部信息带上沿 1dp；
    //     实测收紧到 0.065H 后「文字底 == 条顶」与「条底 == 信息带顶」同时成立。
    readonly property real textH: Math.max(1, root.height * 0.065)
    // 8.2.4 ③ 达标态显「N s」；秒数画在阶段文字同一行右端（不额外占高）
    readonly property bool showSeconds: root.timerExact
    readonly property int remainSec: Math.max(0, Math.ceil(root.timerRemainingMs / 1000.0))
    readonly property bool timerUrgent: root.timerExact && root.timerTotalMs > 0
                                        && root.timerRemainingMs * 4 < root.timerTotalMs
    // ★契约扩项④（2026-11-16）：对局中掉线宽限「重连中 N s」。
    //   秒数**只**来自服务端 RoomTimerPush(kind="offline")（服务端由会话侧
    //   flee_deadline_ms 算出），QML 只做 ceil 换算，绝不自己数秒。
    //   判定必须同时看 kind：等待房同一时刻只有一个计时条，只读 remainingMs
    //   会把「未准备 / 房主未开局」的秒数错贴到重连语义上。
    readonly property int offlineRemainingSec: {
        if (!root.player) return 0;
        if (String(root.player.timerKind ? root.player.timerKind : "") !== "offline") return 0;
        var ms = Number(root.player.remainingMs ? root.player.remainingMs : 0);
        return ms > 0 ? Math.ceil(ms / 1000.0) : 0;
    }

    // 势力色（3.8.1；统一走 SgsTheme.kingdomColor，未知势力灰底，V8-13）
    readonly property color kingdomColor: SgsTheme.kingdomColor(root.kingdomName)

    // ======================= 卡底 / 描边 / 高亮 =======================
    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        opacity: root.occupied && root.player.alive === false ? SgsTheme.alpha.dead : 0.94
        // 8.11.1 主公双线金框：外框 thick + 内框 thin，其它座位单线
        border.width: root.isLord ? Math.max(2, Math.round(SgsTheme.size("borderThick")))
                                 : Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.isLord ? SgsTheme.color.goldBright
                                  : (root.isCurrent ? SgsTheme.color.gold
                                                    : SgsTheme.color.goldDim)
    }
    Rectangle {
        visible: root.isLord
        anchors.fill: parent
        anchors.margins: Math.max(2, Math.round(SgsTheme.size("borderThick"))) + 1
        border.width: 1
        border.color: SgsTheme.color.goldBright
        color: "transparent"
        radius: SgsTheme.radius.sm
    }
    TurnRing { anchors.fill: parent; active: root.isCurrent }
    TargetHighlight { anchors.fill: parent; highlight: root.isTarget }
    // 8.11.5 濒死座位暗红呼吸描边（低强度，不遮挡手牌）
    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: "transparent"
        border.width: 2
        border.color: SgsTheme.color.danger
        visible: root.occupied && root.player.dying === true
        opacity: 0.75
    }

    // 8.2.1 势力色细条 (0, 0, 1, 0.015)
    Rectangle {
        x: 0; y: 0; width: root.width; height: Math.max(2, root.height * 0.015)
        color: root.kingdomColor
    }

    // ======================= 顶部横幅 (0, 0.015, 1, 0.135) =======================
    Item {
        id: topBanner
        x: 0; y: root.height * 0.015
        width: root.width; height: root.height * 0.135
        Rectangle {
            anchors.fill: parent
            color: SgsTheme.color.bgBase2
            opacity: 0.72
            border.width: 1
            border.color: SgsTheme.color.gold
        }
        Text { // 位次汉字 (0.02, 0.02, 0.24, 0.11)
            x: root.width * 0.02; y: root.height * 0.02
            width: root.width * 0.24; height: root.height * 0.11
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: Fmt.cnSeat(root.seatNo + 1)
            color: SgsTheme.color.gold
            // ★8.2.1 位次汉字必须完整可见：0.24W≈30dp 只够「八号位」三个字，
            //   固定字号会被 elide 成「二…」（实测踩到），故按区域自适应缩放。
            font.pixelSize: SgsTheme.font.caption
            fontSizeMode: Text.Fit
            minimumPixelSize: 8
        }
        Text { // 玩家昵称 (0.26, 0.02, 0.52, 0.11)
            x: root.width * 0.26; y: root.height * 0.02
            width: root.width * 0.52; height: root.height * 0.11
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: String(root.player && root.player.nickname ? root.player.nickname : "空位")
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.caption
        }
        // ---- 8.2.1 IdentityGuess：纯本地推测标注，虚线 + 小字「推测」----
        Item {
            id: guessBox
            x: root.width * 0.79; y: root.height * 0.02
            width: root.width * 0.19; height: root.height * 0.11
            visible: !root.replayMode && root.occupied && !root.roleLocked
            Shape {
                anchors.fill: parent
                ShapePath {
                    strokeWidth: 1
                    strokeColor: SgsTheme.color.textDim
                    strokeStyle: ShapePath.DashLine
                    dashPattern: [3, 2]
                    fillColor: "transparent"
                    startX: 1; startY: 1
                    PathLine { x: guessBox.width - 1; y: 1 }
                    PathLine { x: guessBox.width - 1; y: guessBox.height - 1 }
                    PathLine { x: 1; y: guessBox.height - 1 }
                    PathLine { x: 1; y: 1 }
                }
            }
            Text {
                anchors.centerIn: parent
                width: parent.width - 2
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: root.guess + " 推测"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.micro
            }
            MouseArea {
                anchors.fill: parent
                enabled: !root.roleLocked
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    var opts = ["?", "主", "忠", "反", "内"];
                    var k = opts.indexOf(root.guess);
                    root.guessPicked(root.seatNo, opts[(k + 1) % opts.length]);
                }
            }
        }
    }

    // ======================= 武将图区 (0, 0.15, 1, 0.57) =======================
    // ★坐标换算（与 SeatTurnStrip 同一类坑）：本 Item 原点已在 0.15H，
    //   其子项若继续写 `root.height * 0.17`（方案书的**整卡**绝对比例）就会
    //   变成 0.32H，整卡叠层系统性下移 0.15H（实测：手牌胶囊飘到 stage 下缘、
    //   装备栏压住阶段文字）。故子项一律写「绝对比例 − 0.15H」，并取消 clip，
    //   让 0.72H 以下的叠层（如距离胶囊）不被图区裁掉。
    Item {
        id: heroArt
        x: 0; y: root.height * 0.15
        width: root.width; height: root.height * 0.57

        // ★3.5 兜底纪律①：剪影常驻底层、武将图叠上层；provider 缺图返回 1×1
        //   全透明（status 仍 Ready），旧实现的 status 判显隐会让零资源页面丢掉
        //   武将名 / 势力字。3.4 已归一化到 ratio.hero，PreserveAspectFit 等比填满。
        HeroSilhouette {
            anchors.fill: parent
            heroName: root.heroName
            kingdom: root.player && root.player.kingdom !== undefined
                     ? Number(root.player.kingdom) : -1
        }
        Image {
            anchors.fill: parent
            source: root.heroId.length > 0 ? "image://sgs/hero/" + root.heroId : ""
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            cache: false
        }
        // 势力徽标 → 图区内 y=0.005H（整卡 0.155H 起）。
        // ★8.2.1 原写 (0.03, 0.17, 0.20W, 0.20W)：0.20W 在 r_h=0.75 下等于 0.15H，
        //   纵向 0.17→0.32H，而下方 EquipMini 从 0.27H 起 —— 方案书自身重叠 0.05H
        //   （实测「武」字被徽标压掉上半）。故缩到 0.14W 并上移到 0.155H，
        //   与 EquipMini（0.27H 起）留 0.01H≈2dp 净空。
        Rectangle {
            x: root.width * 0.03; y: root.height * 0.005
            width: root.width * 0.14; height: root.width * 0.14
            radius: SgsTheme.radius.sm
            color: root.kingdomColor
            Text {
                anchors.centerIn: parent
                text: root.kingdomName === "?" ? "?" : root.kingdomName.charAt(0)
                color: SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.caption
                font.bold: true
            }
        }
        // 8.2.1 EquipMini：5 行纯文字装备（整卡 0.27→0.72，图区内 0.12H 起）
        // ★行高取 0.09H（5 行共 0.45H）而不是 0.096H：0.096 会把末行推到 0.75H，
        //   与 0.72H 起的 SeatTurnStrip 阶段文字相撞（8.2.4 / V8-43）。
        Column {
            x: 0; y: root.height * 0.12
            width: root.width * 0.22; height: root.height * 0.45
            spacing: 0
            Repeater {
                // ★13.1：槽数与徽标都由后端 equipSlots 决定（slotLabel），不写死 5 槽
                model: root.equipSlots ? root.equipSlots.length : 0
                Rectangle {
                    width: root.width * 0.22
                    height: root.height * 0.45
                           / Math.max(1, root.equipSlots ? root.equipSlots.length : 0)
                    color: SgsTheme.color.bgBase2
                    opacity: 0.62
                    border.width: 1
                    border.color: root.equipSlots.length > index && root.equipSlots[index]
                                  ? SgsTheme.color.goldDim : SgsTheme.color.disabled
                    // 空槽虚线占位（以半透明 + 细边表达，零位图）
                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 2
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 4
                        elide: Text.ElideRight
                        // 8.1.3 降级链 ②：hideOptional 时只留槽位字，缩掉牌名
                        // ★8.2.1 原要求本行尾再挂「范围 N」：0.22W≈32dp 装不下
                        //   「武青龙 范围3」，实测整行被 elide 成「武…」（连牌名都看不见）。
                        //   范围已由 8.4.1 本人装备栏（EquipSlotView 第 ④ 段）与
                        //   8.11.2 距离胶囊表达，故他人座位卡**不再重复**，只显「槽位字 + 牌名首 2 字」。
                        text: (root.equipSlots.length > index && root.equipSlots[index]
                               && root.equipSlots[index].slotLabel !== undefined
                               ? String(root.equipSlots[index].slotLabel) : "")
                              + (root.hideOptional ? ""
                                 : (String(root.equipSlots.length > index && root.equipSlots[index]
                                           && root.equipSlots[index].nameCn
                                           ? String(root.equipSlots[index].nameCn).substr(0, 2)
                                           : "—")))
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.micro
                        // 3 个汉字必须整行可见：按框宽自适应缩字号（下限 6），不靠 elide
                        fontSizeMode: Text.Fit
                        minimumPixelSize: 6
                    }
                }
            }
        }
        // 8.2.1 StatusMarks（★实测重排）：方案书把状态标记与身份徽标都锚在 (0.80W,0.17)，
        //   两者必然互相遮盖（RoleBadge 0.20W 见方正好压住第一枚标记）；右列又被技能 chips
        //   占满。故改**横排一行**贴武将图下沿（0.43H 图区内 = 整卡 0.58H，装备末行 0.57H 之下），
        //   13dp 见方、最多 5 枚，整行不压 0.72H 起的 SeatTurnStrip。
        StatusMarks {
            // ★左边界必须让开 EquipMini（0…0.22W 竖排到 0.72H），否则首枚标记
            //   会压住「武/防/−/+/宝」文字；右边界让开技能 chips（0.78W 起）。
            x: root.width * 0.24; y: root.height * 0.43
            width: root.width * 0.52; height: root.height * 0.12
            tied: root.player && root.player.chained === true
            flipped: root.player && root.player.flipped === true
            trustee: root.player && root.player.trustee === true
            offline: root.player && root.player.online === false
            fled: root.player && root.player.fled === true
            // 8.8 第六种标记：阵亡后离场（契约 `leftAfterDeath` 早已下发，此前零渲染）
            leftAfterDeath: root.player && root.player.leftAfterDeath === true
            markSize: Math.max(9, root.width * 0.10)
            maxMarks: 6
            spacing: Math.max(1, SgsTheme.dp(2))
        }
        // ★契约扩项④（2026-11-16）：「重连中 N s」。
        //   放在状态标记行（0.43–0.55H）与 SeatTurnStrip（0.72H）之间的空带
        //   0.58–0.66H，横向 0.20–0.80W —— 该区间左不压 EquipMini（≤0.22W）、
        //   右不压技能 chips（≥0.78W），也不与 0.29–0.39H 的距离标签相交。
        //   ★掉线本身仍由 StatusMarks 的离线角标表示（online==false），本行只补
        //     「还剩几秒」；两者同时为真才是「掉线 + 宽限中」。
        Rectangle {
            visible: root.offlineRemainingSec > 0
            x: root.width * 0.20; y: root.height * 0.58
            width: root.width * 0.60; height: root.height * 0.08
            radius: SgsTheme.radius.pill
            color: SgsTheme.color.bgBase2
            border.width: 1
            border.color: SgsTheme.color.goldDim
            Text {
                anchors.fill: parent
                anchors.margins: 1
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                // 文案长度随秒数变化（3 位秒数=8 字）：给显式宽度 + elide，
                // 否则被卡片硬切（V8 系列「文字不被裁」判据）。
                elide: Text.ElideRight
                text: "重连中 " + root.offlineRemainingSec + " s"
                color: SgsTheme.color.gold
                font.pixelSize: SgsTheme.font.micro
                fontSizeMode: Text.Fit
                minimumPixelSize: 6
            }
        }
        // 8.11.2 DistanceTag（图区内 0.29H → 整卡 0.44–0.54H）
        // ★方案书原写 0.70H：与 0.72H 起的 SeatTurnStrip 只差 2dp，实测压字；
        //   且 0.58H 起要让给状态标记横排（见下），故上移到武将图腰部（那里是纯立绘）。
        Rectangle {
            id: distanceTag
            visible: !root.hideOptional
            x: root.width * 0.36; y: root.height * 0.29
            width: root.width * 0.28; height: root.height * 0.10
            radius: SgsTheme.radius.pill
            color: SgsTheme.color.bgControl
            border.width: 1
            border.color: (root.distance >= 0 && root.attackRange >= 0
                           && root.distance <= root.attackRange)
                          ? SgsTheme.color.goldBright : SgsTheme.color.goldDim
            Text {
                anchors.centerIn: parent
                width: parent.width - 2
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: root.distance >= 0 ? "距 " + root.distance : "距 —"
                color: (root.distance >= 0 && root.attackRange >= 0
                        && root.distance <= root.attackRange)
                       ? SgsTheme.color.goldBright : SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.micro
            }
        }
        // 8.2.1 RoleBadge (0.79W, 0.17, 0.20W, 0.20W) → 图区内相对 0.02H
        RoleBadge {
            x: root.width * 0.79; y: root.height * 0.02
            width: root.width * 0.20; height: root.width * 0.20
            role: root.player && root.player.role !== undefined ? Number(root.player.role) : 255
            revealed: root.roleLocked
            badgeSize: root.width * 0.20
        }
        // 8.10.2 他人技能 chips 竖排（只读、不判断能否发动）→ 图区内相对 0.15H
        // 8.10.3 类型视觉区分：左侧类型字形（锁定=实心块 / 主公=金菱形 / 触发=空心圆 /
        //   主动=实心三角）+ 描边色；★28dp 宽胶囊放不下「·锁定」后缀，类型全称见
        //   hover 浮层与 HeroDetailCard 的类型徽章（8.2.5）。
        Column {
            // ★8.2.1 实测重排：原写 y=0.30H（图区内 0.15H），而 RoleBadge 占
            //   0.17–0.32H（图区内 0.02H + 0.20W=25.4dp）→ chips 顶边压住身份徽
            //   下缘 3.4dp，且 x 区间 0.78–1.00W 与徽标 0.79–0.99W 完全重叠。
            //   故下移到整卡 0.36H（图区内 0.21H），高度收紧到 0.36H，末枚仍不进 0.72H。
            x: root.width * 0.78; y: root.height * 0.21
            width: root.width * 0.22; height: root.height * 0.36
            spacing: 1
            Repeater {
                model: Math.min(root.skills.length, 4)
                Rectangle {
                    id: skillChip
                    width: root.width * 0.22
                    height: Math.max(9, root.height * 0.09)
                    radius: SgsTheme.radius.pill
                    // 锁定技底色加深（8.10.3）；已用限定/觉醒技整体置灰
                    color: skillChip.usedOnce ? SgsTheme.color.bgBase2
                          : (skillChip.skind === "locked" ? SgsTheme.color.bgControl
                                                          : SgsTheme.color.bgPanel)
                    opacity: skillChip.usedOnce ? 0.55 : 1.0
                    border.width: 1
                    border.color: skillChip.usedOnce ? SgsTheme.color.disabled
                                  : (skillChip.skind === "locked" ? SgsTheme.color.goldBright
                                     : (skillChip.isLordSkill ? SgsTheme.color.gold
                                                              : SgsTheme.color.goldDim))

                    readonly property string sid: String(root.skills[index].id
                                                         ? root.skills[index].id : "")
                    readonly property string skind: String(root.skills[index].kind
                                                          ? root.skills[index].kind : "active")
                    readonly property bool isLordSkill: skillChip.skind === "lord"
                                                        || skillChip.skind === "zhugong"
                    readonly property bool granted: root.skills[index].granted === true
                    // 8.10.2：限定 / 觉醒技「已发动」是纯本地展示态，不上传、不入录像
                    readonly property bool usedOnce: (skillChip.skind === "limited"
                                                      || skillChip.skind === "awaken")
                                                     && root.usedSkills[skillChip.sid] === true

                    // 8.10.2：发动时金光脉冲（服务端 EVT_SKILL_FIRE 驱动，非 UI 自算）
                    Rectangle {
                        anchors.fill: parent
                        radius: parent.radius
                        color: SgsTheme.color.goldBright
                        opacity: (root.firedSkillId.length > 0
                                  && root.firedSkillId === skillChip.sid)
                                 ? 0.35 * root.skillPulse : 0
                    }
                    // 8.10.4 获得的技能：虚线描边（纯 Shape，零位图）
                    Shape {
                        anchors.fill: parent
                        visible: skillChip.granted
                        ShapePath {
                            strokeWidth: 1
                            strokeColor: SgsTheme.color.gold
                            strokeStyle: ShapePath.DashLine
                            dashPattern: [2, 2]
                            fillColor: "transparent"
                            startX: 1; startY: 1
                            PathLine { x: skillChip.width - 1; y: 1 }
                            PathLine { x: skillChip.width - 1; y: skillChip.height - 1 }
                            PathLine { x: 1; y: skillChip.height - 1 }
                            PathLine { x: 1; y: 1 }
                        }
                    }
                    // 左侧类型字形
                    Item {
                        x: SgsTheme.dp(3)
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(4, root.width * 0.04)
                        height: width
                        Rectangle {    // 锁定 = 实心方块 / 主公 = 金菱形
                            anchors.fill: parent
                            visible: skillChip.skind === "locked" || skillChip.isLordSkill
                            rotation: skillChip.isLordSkill ? 45 : 0
                            radius: skillChip.isLordSkill ? 1 : 0
                            color: SgsTheme.color.goldBright
                        }
                        Rectangle {    // 触发 = 空心圆
                            anchors.fill: parent
                            visible: skillChip.skind === "triggered"
                            radius: width / 2
                            color: "transparent"
                            border.width: 1
                            border.color: SgsTheme.color.goldDim
                        }
                        Shape {        // 主动 = 实心三角
                            id: activeGlyph
                            anchors.fill: parent
                            visible: skillChip.skind !== "locked" && !skillChip.isLordSkill
                                     && skillChip.skind !== "triggered"
                            ShapePath {
                                strokeWidth: 0
                                fillColor: SgsTheme.color.gold
                                startX: 0; startY: 0
                                PathLine { x: activeGlyph.width; y: activeGlyph.height / 2 }
                                PathLine { x: 0; y: activeGlyph.height }
                                PathLine { x: 0; y: 0 }
                            }
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        width: parent.width - SgsTheme.dp(8)
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        text: (skillChip.granted ? "获·" : "")
                              + String(root.skills[index].name ? root.skills[index].name : "")
                        color: skillChip.usedOnce ? SgsTheme.color.textDim
                                                  : SgsTheme.color.gold
                        font.pixelSize: SgsTheme.font.micro
                    }
                    // 「已发动」角标（限定 / 觉醒技已用）
                    Text {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 1
                        visible: skillChip.usedOnce
                        text: "已"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.micro
                    }
                }
            }
        }
        // 8.2.5 hover 命中区只在武将图区；SkillChip / RoleBadge 不抢事件
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            Timer {
                id: hoverDelay
                interval: 200
                repeat: false
                onTriggered: root.hoverHero(root.detailInfo())
            }
            onEntered: { if (!root.reduceMotion) hoverDelay.restart(); else root.hoverHero(root.detailInfo()); }
            onExited: { hoverDelay.stop(); root.hoverLeft(); }
            onClicked: root.seatClicked(root.seatNo)
        }
    }

    // ======================= 8.2.4 SeatTurnStrip 三段紧挨 =======================
    Item {
        id: seatTurnStrip
        objectName: "sgs.seatTurnStrip"
        x: 0; y: root.height * 0.72
        width: root.width; height: root.height * 0.125

        // ① 呼吸空间：透明，禁止放任何控件或描边（V8-43）
        Item {
            id: breathSpace
            objectName: "sgs.breathGap"
            x: 0; y: 0
            width: root.width
            height: root.breathGap
        }
        // ★坐标换算（V8-43 实测踩到）：seatTurnStrip 自身 y 已经是 0.72·H，
        //   其**子项**的 y 是相对该 Item 的，不能再写 0.745·H，否则双重偏移把
        //   文字/计时条画到座位卡外面。相对条内：
        //     文字顶 = 0.745H − 0.72H = 0.025H
        //     文字底 = 0.025H + textH(0.065H) = 0.09H == 计时条顶（间距 0）
        //     条底   = 0.09H + 0.035H = 0.125H == 底部信息带顶（0.845H − 0.72H）
        PhaseGlowLabel {
            id: phaseGlow
            objectName: "sgs.phaseGlowLabel"
            x: root.width * 0.02; y: root.height * 0.025
            width: root.width * 0.96; height: root.textH
            text: root.phaseText
            stageId: (root.isCurrent || root.isDecider) ? Number(root.phaseId) : -1
            myTurn: root.isCurrent || root.isDecider
            pixelSize: Math.max(SgsTheme.font.micro, Math.min(SgsTheme.font.calligraphy, root.textH))
        }
        // 8.2.4 ③ 达标态剩余秒数：画在阶段文字同一行右端，不额外占高。
        // ★不再重复写「N 号位」——位次已由顶部横幅（8.2.1）完整显示，
        //   127dp 宽的条区一行放不下「阶段文字 + 号位 + 秒数」，实测会压住
        //   PhaseGlowLabel 的末字。故本行只承担秒数，非达标态为空。
        Text {
            objectName: "sgs.seatStripMeta"
            visible: text.length > 0
            x: root.width * 0.70; y: root.height * 0.025
            width: root.width * 0.28; height: root.textH
            horizontalAlignment: Text.AlignRight
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: root.showSeconds ? (String(root.remainSec) + "s") : ""
            color: root.timerUrgent ? SgsTheme.color.danger : SgsTheme.color.textDim
            font.pixelSize: Math.max(8, root.textH * 0.72)
        }
        // ③ 倒计时条：达标态显秒数；降级态只收缩不显秒数；其它座位静态暗金
        SeatTimerBar {
            id: seatTimer
            objectName: "sgs.seatTimerBar"
            x: root.width * 0.02; y: root.height * 0.09
            width: root.width * 0.96
            // ★高度恒 0.035H（不再为「N s」加高）：秒数已移到阶段文字行右端，
            //   加高会把条顶出 0.125H 条区、压到底部信息带上（实测溢出 12dp）。
            height: Math.max(5, Math.min(7, Math.round(0.035 * root.height)))
            totalMs: root.timerTotalMs
            remainingMs: root.timerRemainingMs
            authoritative: root.timerExact
            dimmed: !root.timerExact && !root.timerReference
            hostHeight: root.height
        }
    }

    // ======================= 底部信息带 (0, 0.845, 1, 0.155) =======================
    Rectangle {
        id: infoBand
        x: 0; y: root.height * 0.845
        width: root.width; height: root.height * 0.155
        color: SgsTheme.color.bgBase2
        opacity: 0.94
        border.width: 1
        border.color: SgsTheme.color.goldDim

        // 行 1：武将名 + 手牌数（自绘牌堆图标 + 数字，只显张数）
        // ★坐标换算：infoBand 自身 y=0.845H，子项 y 必须减掉 0.845H，
        //   否则 0.852H 会落到底部信息带之外（实测：手牌胶囊飘到 stage 下缘）。
        Text {
            x: root.width * 0.03; y: root.height * 0.007
            width: root.width * 0.60; height: root.height * 0.068
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: root.heroName.length > 0 ? root.heroName : "—"
            color: SgsTheme.color.goldBright
            font.pixelSize: SgsTheme.font.body
        }
        Rectangle {
            x: root.width * 0.63; y: root.height * 0.010
            width: root.width * 0.34; height: root.height * 0.062
            radius: SgsTheme.radius.pill
            color: SgsTheme.color.bgControl
            border.width: 1
            border.color: SgsTheme.color.goldDim
            // 叠放牌背（≤3 层，自绘）
            Repeater {
                model: 3
                Rectangle {
                    x: 2 + index * 2; y: 2 - index
                    width: Math.max(4, parent.height * 0.45)
                    height: parent.height - 4
                    radius: SgsTheme.radius.hair
                    color: SgsTheme.color.bgBase2
                    border.width: 1
                    border.color: SgsTheme.color.goldDim
                }
            }
            Text {
                anchors.left: parent.left
                anchors.leftMargin: root.width * 0.09
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                elide: Text.ElideRight
                // ★V8-38：他人手牌**只显张数**（牌背图标已表达语义），
                //   写「手牌 N 张」在 0.34W 胶囊里必然被 elide 成「手…」（实测踩到）
                text: String(root.handCount)
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.micro
            }
        }
        // 行 2：勾玉血槽（格数按 maxHp 动态）+ 护甲预留位
        HpBar {
            x: root.width * 0.03; y: root.height * 0.077
            width: root.width * 0.94; height: root.height * 0.072
            hp: root.hp
            maxHp: root.maxHp
            armor: root.player && root.player.armor !== undefined ? Number(root.player.armor) : 0
            // 8.11.1：主公血槽整槽加金框
            isLord: root.isLord
            unitSize: Math.max(6, root.width * 0.09)
            // 8.2.1：勾玉间距 4dp（原取 gapXs=2dp）
            unitGap: SgsTheme.dp(4)
        }
    }

    // ======================= 8.4 判定区 JudgeStrip =======================
    // ★实测重排：方案书按 0.30W × 3 枚铺满 0.96W，但 0.17–0.27H 这一行两端已被
    //   势力徽标（0.03–0.23W）与身份徽标（0.79–0.99W）占住，3 枚 0.30W 必压角标。
    //   故判定区收窄到中部 0.24–0.76W，单枚 0.16W（20dp，够放一个类型字 + 牌名首字），
    //   数量 1–3 时左对齐、不跳动；超出仍横向滚动。
    Row {
        x: root.width * 0.24; y: root.height * 0.15
        width: root.width * 0.52; height: root.height * 0.10
        spacing: Math.max(2, SgsTheme.dp(4))
        clip: true
        Repeater {
            model: Math.min(root.judgeArea.length, 3)
            JudgeMark {
                width: root.width * 0.16
                height: root.height * 0.10
                nameCn: String(root.judgeArea[index] && root.judgeArea[index].nameCn
                               ? root.judgeArea[index].nameCn : "判")
                cardType: Number(root.judgeArea[index] && root.judgeArea[index].type
                                 ? root.judgeArea[index].type : 1)
                slotSize: root.height * 0.10
            }
        }
    }

    // 8.11.1 主公金「主」角标：★不再单独占一块（原实现画在顶部横幅的推测框上，
    //   把「? 推测」压住），改贴身份徽标右上角的 0.10W 小金章；金框仍由卡底双线承担。
    Rectangle {
        visible: root.isLord
        x: root.width * 0.89; y: root.height * 0.15
        width: root.width * 0.10; height: root.width * 0.10
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgBase2
        border.width: 1
        border.color: SgsTheme.color.goldBright
        Text {
            anchors.centerIn: parent
            text: "主"
            color: SgsTheme.color.goldBright
            font.pixelSize: SgsTheme.font.micro
            font.bold: true
        }
    }

    // 8.2.5 传给 HeroDetailCard 的公开信息（不含具体牌 / 未亮身份）
    function detailInfo() {
        return {
            seat: root.seatNo,
            nickname: String(root.player && root.player.nickname ? root.player.nickname : "空位"),
            heroId: root.heroId,
            heroName: root.heroName,
            kingdomName: root.kingdomName,
            hp: root.hp,
            maxHp: root.maxHp,
            handCount: root.handCount,
            phaseText: root.phaseText,
            isLord: root.isLord,
            role: root.roleLocked ? Number(root.player.role) : 255,
            skills: root.skills,
            anchor: root.mapToItem(null, 0, 0),
            size: Qt.size(root.width, root.height)
        };
    }
}
