// qml/fx/DeathFx.qml —— EVT_DEATH(9)：阵亡与身份亮明（UI 方案书 10.1 第 9 行 / 10.3.1）
//
// ★表现：「阵亡」暗色浮现（目标座位上方）+ 身份徽章翻转亮明（em.role，仅当服务端下发）。
//   座位置灰本身由座位卡读 `hp<=0` 快照自然呈现，本组件不重复改座位状态。
// ★10.1 第 9 行括注「若 roleRevealed」：em.role 是 0 也是合法身份（主公），
//   故判据是「键存在」而不是「值 >0」——用 em.role !== undefined 判断。
// ★不写身份推断：拿不到 role 就只显示「阵亡」，绝不显示「?」猜身份（8.9 红线）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/i18n.js" as I18n

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    // 取证用：`SGS_DEBUG=1` 时打一行阵亡标落点（V10-10 断言"落在该座位上"）
    property bool trace: false

    function play(em) {
        var seat = Number(em.seat);
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(seat) : null;
        if (!r || r.w <= 0) return;

        var roleTxt = "";
        if (em.role !== undefined) {
            roleTxt = I18n.roleName(Number(em.role));
        }
        title.text = roleTxt.length > 0 ? "阵亡 · " + roleTxt : "阵亡";
        box.x = r.x;
        // 10.1 第 9 行：「阵亡」标在**目标座位上方**（原实现落在 r.y + 35%，
        //   正好压在座位卡标题条上，既不合口径也会被卡面盖住看不清）。
        box.y = Math.max(0, r.y - SgsTheme.dp(28) - SgsTheme.dp(4));
        box.width = r.w;
        box.height = SgsTheme.dp(28);
        box.visible = true;
        if (root.trace)
            console.log("fx.death.tag seat=" + seat + " text=" + title.text
                        + " at=" + Math.round(box.x) + "," + Math.round(box.y)
                        + " " + Math.round(box.width) + "x" + Math.round(box.height));
        if (root.trace) stateTimer.restart();

        if (root.reduceMotion) { box.opacity = 0.9; hideTimer.restart(); return; }
        fadeIn.restart();
        hideTimer.restart();
    }

    Rectangle {
        id: box
        objectName: "sgs.fx.deathTag"
        visible: false
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgBase2
        opacity: 0.0
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.fx.dim

        Text {
            id: title
            anchors.centerIn: parent
            text: "阵亡"
            color: SgsTheme.fx.dim
            font.pixelSize: SgsTheme.font.body
            font.bold: true
            style: Text.Outline
            styleColor: SgsTheme.color.inkMain
        }
    }

    NumberAnimation {
        id: fadeIn
        target: box
        property: "opacity"
        from: 0.0; to: 0.9
        duration: Math.max(1, SgsTheme.anim.fxTotal > 0 ? SgsTheme.anim.fxTotal : 400)
        easing.type: Easing.OutQuad
    }

    Timer {
        id: hideTimer
        // ★`--shot-hold-fx` 会把淡入时长放大 8 倍（SgsTheme.holdScale）。显示保持
        //   时长若仍写死 2600ms，慢放时标签会在淡入完成前被隐藏 —— 取证截图只能
        //   拍到半透明残影。故保持时长按同一比例缩放；正常启动 holdScale=1 不变。
        interval: Math.round(2600 * (SgsTheme.holdScale > 0 ? SgsTheme.holdScale : 1))
        repeat: false
        onTriggered: box.visible = false
    }

    // 取证：700ms 后回报标签的实际可见性与不透明度（排查"画了但看不见"）
    Timer {
        id: stateTimer
        interval: 700
        repeat: false
        onTriggered: console.log("fx.death.state visible=" + box.visible
                                 + " opacity=" + box.opacity.toFixed(2)
                                 + " z=" + root.z
                                 + " parentZ=" + (root.parent ? root.parent.z : -999)
                                 + " rect=" + Math.round(box.x) + "," + Math.round(box.y)
                                 + "," + Math.round(box.width) + "x" + Math.round(box.height))
    }
}
