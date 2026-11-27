// qml/fx/ProcessingCard.qml —— 中央处理区牌位（UI 方案书 10.3.5 / 10.3.3 文件落位）
//
// ★四态表现（全部属性动画，3.7.4 白名单）：
//   ENTER   金边长亮 border.opacity 0→0.75
//   ACTIVE  呼吸（只改 opacity 0.92↔1.0，2 层矩形，不用 Glow）
//   RESPONSE 与使用牌并排（位置由父级 Row 决定，本组件只管自身态）
//   RESOLVED 变暗 color→fx.dim + opacity→0.45 + 下沉 8dp
//   DISCARD  平移向弃牌堆 + opacity→0 + scale→0.9
// ★牌面查不到 → 牌背 +「?」，**绝不编造牌名**（8.11.9）。
// ★本组件是纯展示：不写 state_、不上传、不入录像、不影响 state_fp（10.3.5 红线①）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../components"

Item {
    id: root

    property real cw: SgsTheme.dp(72)
    property real ch: root.cw / SgsTheme.ratio.card
    // ENTER / ACTIVE / RESPONSE / RESOLVED / DISCARD
    property string phase: "IDLE"
    // { nameCn, code, suit, rank, cardType }
    property var desc: null
    property bool reduceMotion: false

    width: root.cw
    height: root.ch

    readonly property bool known: {
        if (!root.desc) return false;
        var cn = String(root.desc.nameCn === undefined || root.desc.nameCn === null ? "" : root.desc.nameCn);
        var cd = String(root.desc.code === undefined || root.desc.code === null ? "" : root.desc.code);
        return cn.length > 0 || cd.length > 0;
    }
    readonly property bool resolved: root.phase === "RESOLVED"

    // RESOLVED：下沉 8dp（10.3.5）。★用 Transform.Translate 而不是 y：
    //   本组件在 Row 里被布局（Row 会接管子项 x/y），直接改 y 会被位置器覆盖，
    //   "下沉"就永远看不出来。Translate.y 属 3.7.4 属性动画白名单。
    // DISCARD：向弃牌堆位（stage 右上角）平移 —— 同样只改 Translate.x，不碰 Row 的 x/y。
    transform: [
        Translate {
            id: sink
            y: root.resolved ? SgsTheme.dp(8) : 0
            Behavior on y {
                enabled: !root.reduceMotion
                NumberAnimation { duration: Math.max(1, SgsTheme.anim.turn) }
            }
        },
        Translate {
            id: flyOut
            x: root.phase === "DISCARD" ? SgsTheme.dp(72) : 0
            Behavior on x {
                enabled: !root.reduceMotion
                NumberAnimation { duration: Math.max(1, SgsTheme.anim.turn) }
            }
        }
    ]
    opacity: root.phase === "DISCARD" ? 0.0 : (root.resolved ? 0.45 : 1.0)
    scale: root.phase === "DISCARD" ? 0.9 : 1.0

    Behavior on opacity {
        enabled: !root.reduceMotion
        NumberAnimation { duration: Math.max(1, SgsTheme.anim.turn) }
    }
    Behavior on scale {
        enabled: !root.reduceMotion
        NumberAnimation { duration: Math.max(1, SgsTheme.anim.turn) }
    }

    CardFrame {
        anchors.fill: parent
        visible: root.known
        nameCn: root.known && root.desc ? String(root.desc.nameCn || "") : ""
        code: root.known && root.desc ? String(root.desc.code || "") : ""
        suit: root.known && root.desc ? Number(root.desc.suit || 0) : 0
        rank: root.known && root.desc ? Number(root.desc.rank || 0) : 0
        cardType: root.known && root.desc ? Number(root.desc.cardType || 0) : 0
        selectable: false
        selected: false
    }

    CardBack {
        anchors.fill: parent
        visible: !root.known
        emblem: "?"
    }

    // RESOLVED 变暗：单层半透明矩形把牌面压向 `fx.dim`（10.3.5「color → fx.dim」）。
    // ★为什么要这一层：只把根 opacity 降到 0.45，牌面是**透出背景**而不是**变暗**，
    //   在深色桌上几乎看不出"已结算"，与方案书的"变暗"不是一个观感（实测截图偏亮）。
    //   用半透明矩形而不是改 CardFrame 的 color：3.7.1 廉价手段白名单（2 层矩形），
    //   且 CardFrame 的配色由主题包决定，这里不该逐字段覆盖。
    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.sm
        color: SgsTheme.fx.dim
        opacity: root.resolved ? 0.55 : 0.0
        Behavior on opacity {
            enabled: !root.reduceMotion
            NumberAnimation { duration: Math.max(1, SgsTheme.anim.turn) }
        }
    }

    // ENTER 金边常亮 / ACTIVE 呼吸：2 层半透明矩形（零 FBO）
    Rectangle {
        id: edge
        anchors.fill: parent
        anchors.margins: -SgsTheme.dp(2)
        radius: SgsTheme.radius.sm
        color: "transparent"
        border.width: 2
        border.color: SgsTheme.color.goldBright
        opacity: 0.0
    }

    // ACTIVE 呼吸（只改 opacity）
    SequentialAnimation {
        id: breath
        loops: Animation.Infinite
        NumberAnimation { target: edge; property: "opacity"; from: 1.0; to: 0.45
                          duration: Math.max(1, SgsTheme.anim.breath > 0 ? SgsTheme.anim.breath : 600)
                          easing.type: Easing.InOutQuad }
        NumberAnimation { target: edge; property: "opacity"; from: 0.45; to: 1.0
                          duration: Math.max(1, SgsTheme.anim.breath > 0 ? SgsTheme.anim.breath : 600)
                          easing.type: Easing.InOutQuad }
    }

    onPhaseChanged: {
        breath.stop();
        if (root.reduceMotion) {          // 10.3.5 reduceMotion：跳终态
            edge.opacity = (root.phase === "ENTER" || root.phase === "ACTIVE"
                            || root.phase === "RESPONSE") ? 0.75 : 0.0;
            return;
        }
        if (root.phase === "ENTER") {
            edge.opacity = 0.75;
        } else if (root.phase === "ACTIVE") {
            breath.restart();
        } else {
            edge.opacity = 0.0;
        }
    }

    Component.onCompleted: {
        edge.opacity = (root.phase === "ENTER") ? 0.75 : 0.0;
        if (root.phase === "ACTIVE" && !root.reduceMotion) breath.restart();
    }
}
