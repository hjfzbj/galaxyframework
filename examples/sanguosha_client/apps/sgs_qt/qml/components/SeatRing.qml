// qml/components/SeatRing.qml —— 3–8 人官方十周年分区座位环（UI 方案书 8.1.2 / 8.1.3）
//
// ★本组件是 8.1.2「组件落位 SeatRing.qml」的唯一实现，输入
//   count / seatW / unitH / centerW / centerH / stage / mySeat，输出每座位 x/y/rotation。
// ★几何全部来自 js/layout.js::solveSeatLayout()（8.1.3 运行时逐 dp 求解），
//   本文件**不写死任何人数坐标表**，也不依赖任何游戏规则（1.3 约束①）。
// ★rotation 恒 0（所有座位卡保持正立），座次由 slot[k-1] 表达：
//   右列自下而上 → 顶排自右向左 → 左列自上而下，k = (seat - mySeat + N) % N。
// ★组件只接属性入参、不订阅任何信号（10.3.3 ⑤），便于替换实现与自动化单测。
// ★V8-46 隐私：本组件只接收 askState 的三个公开字段（deciderSeat / askType / timer），
//   绝不接触 options / hero_candidates / card id / prompt 明文 / 手牌 / 判定区内容。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/layout.js" as Layout

Item {
    id: root
    objectName: "sgs.seatRing"

    // ---- 几何入参 ----
    property int  count: 8
    property int  mySeat: 0
    property real ratioHero: SgsTheme.ratio.hero
    property real padX: Layout.padX
    property real padY: Layout.padY
    property real gap: SgsTheme.dp(12)        // 8.1.3 基准 gap=12（均乘 s）

    // ---- 纯展示入参（由父级页面注入，组件不算规则）----
    property var  seatPlayers: ({})        // { "3": playerMap, ... }
    property var  seatSkills: ({})         // { "3": [skillMap, ...], ... }
    property var  seatUsedSkills: ({})     // { "3": { skillId: true }, ... }（8.10.2 本地已发动态）
    property var  seatDistances: ({})      // { "3": distanceTo(mySeat,3), ... }
    property int  attackRange: -1          // attackRangeOf(mySeat)
    property var  legalTargets: []         // queryLegalTargets(cardId) 的 seat 数组
    property var  seatGuesses: ({})        // AppUi.seatGuesses（纯本地标注）
    property int  turnSeat: -1
    property int  phaseId: -1
    property int  lordSeat: -1
    property int  deciderSeat: -1
    property string askType: ""
    property int  timerTotalMs: 0
    property int  timerRemainingMs: 0
    property string timerMode: "static"    // exact / reference / static
    property bool reduceMotion: false
    property bool replayMode: false
    // 8.10.2 技能发动脉冲：命中的座位 + 技能 id + 序号（纯展示，不判断能否发动）
    property int  firedSeat: -1
    property string firedSkillId: ""
    property int  firedSeq: 0
    property real skillPulse: 0

    // ---- 8.1.3 求解结果（readonly：seatW 是算出来的，不是常量）----
    readonly property var layout: Layout.solveSeatLayout(
        root.width, root.height, root.count, root.ratioHero,
        root.padX, root.padY, root.gap)
    readonly property real seatW: root.layout.seatW
    readonly property real unitH: root.layout.unitH
    readonly property var  stage: root.layout.stage
    readonly property bool degraded: root.layout.degraded
    readonly property bool forced: root.layout.forced
    // 8.1.3 降级链 ②：隐藏距离胶囊、装备文字缩写（几何不变，只减视觉叠层）
    readonly property bool hideOptional: !!root.layout.hideOptional
    readonly property int  nTop: root.layout.nTop
    readonly property int  nSide: root.layout.nSide

    // slot[k-1] 对应座位号 (mySeat + k) % count（8.1.2 的 k = 相对本人逆时针步数）
    readonly property var seatNos: {
        var out = [];
        for (var i = 0; i < root.layout.rects.length; ++i)
            out.push((root.mySeat + i + 1) % Math.max(1, root.count));
        return out;
    }

    signal hoverHero(var info)
    signal hoverLeft()
    signal guessPicked(int seat, string value)
    signal seatClicked(int seat)

    // 座位中心（相对本组件坐标），供 TargetLineLayer 画出牌指示线；
    // 找不到（例如本人座位在 UserArea）返回 (-1,-1)，由调用方兜底。
    function centerOf(seat) {
        for (var i = 0; i < root.seatNos.length; ++i) {
            if (root.seatNos[i] === Number(seat)) {
                var r = root.layout.rects[i];
                return Qt.point(r.x + r.w / 2, r.y + r.h / 2);
            }
        }
        return Qt.point(-1, -1);
    }
    function rectOf(seat) {
        for (var j = 0; j < root.seatNos.length; ++j) {
            if (root.seatNos[j] === Number(seat)) return root.layout.rects[j];
        }
        return ({ x: -1, y: -1, w: 0, h: 0 });
    }
    // 供 L2 门禁脚本读取的布局快照（V8-23 / V8-24）
    function layoutInfo() {
        return { n: root.count, seatW: root.seatW, unitH: root.unitH,
                 nTop: root.nTop, nSide: root.nSide,
                 degraded: root.degraded, forced: root.forced,
                 hideOptional: root.hideOptional,
                 stage: root.stage, seatNos: root.seatNos,
                 rects: root.layout.rects };
    }

    Repeater {
        model: root.layout.rects.length

        SeatUnit {
            id: unit
            objectName: "sgs.seat." + index
            readonly property int sno: root.seatNos[index]
            readonly property var r: root.layout.rects[index]

            x: unit.r.x
            y: unit.r.y
            width: root.seatW
            height: root.unitH
            rotation: 0                     // 8.1.2：所有座位卡保持正立

            seatNo: unit.sno
            player: root.seatPlayers[String(unit.sno)] || ({})
            skills: root.seatSkills[String(unit.sno)] || []
            usedSkills: root.seatUsedSkills[String(unit.sno)] || ({})
            distance: root.seatDistances[String(unit.sno)] !== undefined
                      ? Number(root.seatDistances[String(unit.sno)]) : -1
            attackRange: root.attackRange
            guess: root.seatGuesses[String(unit.sno)] !== undefined
                   ? String(root.seatGuesses[String(unit.sno)]) : "?"
            mySeat: root.mySeat
            seatCount: root.count
            turnSeat: root.turnSeat
            phaseId: root.phaseId
            lordSeat: root.lordSeat
            deciderSeat: root.deciderSeat
            askType: root.askType
            timerTotalMs: root.timerTotalMs
            timerRemainingMs: root.timerRemainingMs
            timerMode: root.timerMode
            hideOptional: root.hideOptional
            reduceMotion: root.reduceMotion
            replayMode: root.replayMode
            firedSkillId: (root.firedSeat === unit.sno) ? root.firedSkillId : ""
            firedSeq: root.firedSeq
            skillPulse: root.skillPulse
            isTarget: root.legalTargets.indexOf(unit.sno) >= 0

            onHoverHero: root.hoverHero(info)
            onHoverLeft: root.hoverLeft()
            onGuessPicked: root.guessPicked(seat, value)
            onSeatClicked: root.seatClicked(seat)
        }
    }

    // 降级链第 ③ 级：强制布局时给出「分辨率过低」提示（8.1.3），不阻断对局。
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        visible: root.forced
        text: "分辨率过低 · 座位已按最小尺寸排列"
        color: SgsTheme.color.textDanger
        font.pixelSize: SgsTheme.font.caption
    }
}
