// qml/components/HeroDetailCard.qml —— 他人武将图 hover 详情（UI 方案书 8.2.5 / V8-47 / V8-48）
//
// ★游卡官方形态：hover 武将牌 → 立绘缩略 + 势力 + 武将名 + 勾玉 + 全部技能中文 desc 全文。
// ★纯 QML 本地浮层，挂在 main.qml 的 InfoCardLayer（z=25，位于四区之上、Ask 浮层之下）；
//   同一时刻恒 ≤1 个实例（AppUi.heroDetail 单值覆盖，3.7.4 并发红线）。
// ★位置：优先贴座位卡朝中央区一侧，gap=8dp；靠边界水平/垂直翻转；
//   **零进入 stage 禁入矩形**、不与 SeatTurnStrip 重叠（V8-48）。
// ★数据缺失：只显武将名 + 势力 + 昵称，技能区显「技能资料暂不可用」，不弹空白框、
//   不报错、不编造技能（2.5 / G-12 / G-13 同源纪律）。
// ★只用 opacity / scale 过渡，零 Glow / Blur / ShaderEffect / 位图（3.7.4）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/format.js" as Fmt

Item {
    id: root
    objectName: "sgs.heroDetailCard"

    property var info: ({})
    // 窗口坐标下的禁入矩形与中央区矩形：由 GamePage 随 hover 信息一并注入（默认可直接指定）。
    property var stage: (root.info && root.info.stage)
                        ? root.info.stage : ({ x: 0, y: 0, w: 0, h: 0 })
    // ★8.2.5：尺寸与越界判定**一律以中央区为基准**（`0.30·centerW` / `0.46·centerH`），
    //   原实现注入的是整窗 `root.width/height`：1280×800 下宽出 22dp、1024×640 下宽出 66dp，
    //   还会把浮层夹到聊天区上。改为注入中央区矩形（窗口坐标），夹紧范围同源。
    property var bounds: (root.info && root.info.bounds)
                         ? root.info.bounds : ({ x: 0, y: 0, w: 1280, h: 800 })
    readonly property real sceneW: Number(root.bounds.w)
    readonly property real sceneH: Number(root.bounds.h)
    property bool reduceMotion: false

    readonly property bool open: !!(root.info && root.info.seat !== undefined)
    readonly property real cardW: Math.max(220, Math.min(340, Math.round(0.30 * root.sceneW)))
    readonly property real cardH: Math.min(root.sceneH * 0.46,
                                           Math.max(160, 118 + root.skills.length * 34))
    readonly property var skills: root.info && root.info.skills ? root.info.skills : []
    readonly property bool dataMissing: root.skills.length === 0
    readonly property real gap: SgsTheme.dp(8)

    // ---- 位置求解：朝中央一侧 → 边界翻转 → stage 避让 ----
    readonly property var anchor: root.info && root.info.anchor
                                  ? root.info.anchor : ({ x: 0, y: 0 })
    readonly property var sz: root.info && root.info.size
                              ? root.info.size : ({ width: 0, height: 0 })
    readonly property real preferX: {
        var ax = Number(root.anchor.x), aw = Number(root.sz.width);
        var cx = Number(root.bounds.x) + root.sceneW / 2;
        // 座位在中央区左侧 → 浮层贴右；在右侧 → 贴左
        return (ax + aw / 2 < cx) ? (ax + aw + root.gap) : (ax - root.cardW - root.gap);
    }
    readonly property real clampedX: {
        var x = root.preferX;
        var st = root.stage;
        var bx = Number(root.bounds.x);
        // 水平翻转：越界或压住 stage 时改到座位另一侧
        if (x < bx || x + root.cardW > bx + root.sceneW
                || rectsOverlap(x, root.clampedY, st))
            x = root.preferX < root.anchor.x
                ? (Number(root.anchor.x) + Number(root.sz.width) + root.gap)
                : (Number(root.anchor.x) - root.cardW - root.gap);
        return Math.max(bx, Math.min(bx + root.sceneW - root.cardW, x));
    }
    readonly property real clampedY: {
        var by = Number(root.bounds.y);
        var y = Number(root.anchor.y) + Math.max(0, (Number(root.sz.height) - root.cardH) / 2);
        return Math.max(by, Math.min(by + root.sceneH - root.cardH, y));
    }

    function rectsOverlap(x, y, st) {
        if (!st || !st.w) return false;
        return x < st.x + st.w && x + root.cardW > st.x
               && y < st.y + st.h && y + root.cardH > st.y;
    }

    x: root.clampedX
    y: root.clampedY
    width: root.cardW
    height: root.cardH
    visible: root.open
    opacity: root.open ? 1.0 : 0.0
    scale: root.open ? 1.0 : 0.98
    z: 25
    enabled: false      // 不吃鼠标（8.2.5「移开即收」由触发区负责）

    Behavior on opacity { NumberAnimation { duration: root.reduceMotion ? 0 : 120 } }
    Behavior on scale { NumberAnimation { duration: root.reduceMotion ? 0 : 120 } }

    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.md
        color: SgsTheme.color.bgPanel
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.gold
    }

    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapMd")
        clip: true
        contentHeight: content.implicitHeight
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: content
            width: flick.width
            spacing: SgsTheme.size("gapXs")

            // ---- 头部：缩略图 + 势力徽 + 武将名 + 主公角标 ----
            Row {
                width: parent.width
                height: SgsTheme.dp(56)
                spacing: SgsTheme.size("gapSm")

                Item {
                    width: SgsTheme.dp(42)
                    height: SgsTheme.dp(56)
                    clip: true
                    // 3.5 兜底纪律①：剪影常驻底层，透明占位图自然透出；零分支、零跳动。
                    HeroSilhouette {
                        anchors.fill: parent
                        heroName: String(root.info.heroName ? root.info.heroName : "")
                    }
                    Image {
                        anchors.fill: parent
                        source: String(root.info.heroId ? root.info.heroId : "").length > 0
                                ? "image://sgs/hero/" + String(root.info.heroId) : ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                    }
                }
                Rectangle {
                    width: SgsTheme.dp(24); height: SgsTheme.dp(24)
                    radius: SgsTheme.radius.sm
                    color: SgsTheme.color.bgControl
                    border.width: 1
                    border.color: SgsTheme.color.goldDim
                    Text {
                        anchors.centerIn: parent
                        text: String(root.info.kingdomName ? root.info.kingdomName : "?").charAt(0)
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - SgsTheme.dp(42) - SgsTheme.dp(24)
                           - SgsTheme.size("gapSm") * 2
                    elide: Text.ElideRight
                    text: String(root.info.heroName ? root.info.heroName : "未知武将")
                          + (root.info.isLord === true ? " · 主公" : "")
                    color: SgsTheme.color.goldBright
                    font.pixelSize: SgsTheme.font.title
                }
            }

            // ---- 主行：hp/maxHp 勾玉 + 归属行 ----
            HpBar {
                width: parent.width
                hp: Number(root.info.hp ? root.info.hp : 0)
                maxHp: Number(root.info.maxHp ? root.info.maxHp : 0)
                unitSize: SgsTheme.dp(14)
            }
            Text {
                width: parent.width
                elide: Text.ElideRight
                text: Fmt.cnSeat(Number(root.info.seat) + 1) + " · "
                      + String(root.info.nickname ? root.info.nickname : "")
                      + "　" + String(root.info.phaseText ? root.info.phaseText : "")
                      + "　手牌 " + String(root.info.handCount ? root.info.handCount : 0) + " 张"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }
            Rectangle { width: parent.width; height: 1; color: SgsTheme.color.goldDim }

            // ---- 技能表：名称 + 类型徽章 + 中文 desc 全文 ----
            Text {
                visible: root.dataMissing
                width: parent.width
                wrapMode: Text.WordWrap
                text: "技能资料暂不可用"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.body
            }
            Repeater {
                model: root.skills
                Column {
                    width: content.width
                    spacing: SgsTheme.size("gapXs")
                    Row {
                        width: parent.width
                        spacing: SgsTheme.size("gapSm")
                        Rectangle {
                            width: kindTag.implicitWidth + SgsTheme.size("gapSm")
                            height: kindTag.implicitHeight + 2
                            radius: SgsTheme.radius.sm
                            color: SgsTheme.color.bgControl
                            border.width: 1
                            border.color: SgsTheme.color.goldDim
                            Text {
                                id: kindTag
                                anchors.centerIn: parent
                                text: root.kindName(String(modelData.kind))
                                color: SgsTheme.color.gold
                                font.pixelSize: SgsTheme.font.micro
                            }
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - kindTag.width - SgsTheme.size("gapLg")
                            elide: Text.ElideRight
                            text: String(modelData.name ? modelData.name : "")
                            color: SgsTheme.color.goldBright
                            font.pixelSize: SgsTheme.font.body
                        }
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: String(modelData.desc ? modelData.desc : "（暂无说明）")
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Rectangle { width: parent.width; height: 1; color: SgsTheme.color.goldDim }
                }
            }
        }
    }

    function kindName(kind) {
        switch (kind) {
        case "locked": return "锁定技";
        case "lord": case "zhugong": return "主公技";
        case "triggered": return "触发技";
        case "active": return "主动技";
        default: return "技能";
        }
    }
}
