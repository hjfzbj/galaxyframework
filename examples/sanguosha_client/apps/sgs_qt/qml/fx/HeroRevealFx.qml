// qml/fx/HeroRevealFx.qml —— EVT_GAME_START(21)：开局揭晓（UI 方案书 4.5.8 / 10.3.1 末行）
//
// ★表现（一次性横幅，不占常驻布局）：
//   ① 本人身份翻牌（FontFx.mode="flip"）—— 只读**本人**已公开身份；
//      其他座位身份不在开局显示（8.9 红线：身份只在阵亡/结算亮明）；
//   ② 主公座位提示（lordSeat 来自服务端 GameStart）；
//   ③ **本人胜利条件**（4.5.8 第 6 条；文案唯一出处 js/i18n.js::winCondition）；
//   ④ **武将逐个翻亮**：按座位序 120ms 一格，座位描边闪金 + 武将名飘字
//      （武将名是公开信息，不泄漏身份）；
//   ⑤ 底部「对局开始」。
// ★本组件不判断胜负条件、不推演身份配比（那是结算页与 5.5.1 的事）。
// ★reduceMotion：直接静态显示（FontFx 内部跳终态），不翻牌、不逐个扫。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/i18n.js" as I18n

Item {
    id: root

    property var host: null
    property bool reduceMotion: false
    property int scanSeat: 0

    function play(em) {
        // 本人身份（读不到就不显示身份行，只显示「对局开始」）
        var roleTxt = "";
        var roleId = -1;
        if (root.host && typeof root.host.myRole === "function") {
            var r = Number(root.host.myRole());
            if (!isNaN(r) && r >= 0) { roleId = r; roleTxt = I18n.roleName(r); }
        }
        var lordTxt = "";
        if (root.host && typeof root.host.lordSeat === "function") {
            var ls = Number(root.host.lordSeat());
            if (!isNaN(ls) && ls >= 0) {
                lordTxt = (typeof root.host.seatName === "function")
                          ? String(root.host.seatName(ls)) : (String(ls + 1) + " 号位");
            }
        }
        // ③ 胜利条件（4.5.8：本人身份 + 主公亮明 + 胜利条件）
        var winTxt = (roleId >= 0) ? I18n.winCondition(roleId) : "";
        winLabel.text = winTxt.length > 0 ? ("胜利条件：" + winTxt) : "";
        winLabel.visible = winTxt.length > 0;

        roleFx.text = roleTxt.length > 0 ? ("你的身份 · " + roleTxt) : "对局开始";
        roleFx.colorScheme = "gold";
        roleFx.mode = "flip";
        roleFx.play();

        lordLabel.text = lordTxt.length > 0 ? ("主公 · " + lordTxt) : "";
        lordLabel.visible = lordTxt.length > 0;
        // 身份行已经占了「对局开始」的位置时，底部不再重复
        footLabel.visible = roleTxt.length > 0;

        box.visible = true;
        if (root.reduceMotion) { box.opacity = 1.0; hideTimer.restart(); return; }
        fadeIn.restart();
        hideTimer.restart();

        // ④ 武将逐个翻亮（从 0 号位起 120ms 一格；无 heroName 的座位自动跳过）
        root.scanSeat = 0;
        revealTimer.restart();
    }

    function _tickReveal() {
        var total = (root.host && typeof root.host.seatCount === "function")
                    ? Number(root.host.seatCount()) : 0;
        if (total <= 0 || root.scanSeat >= total) { revealTimer.stop(); return; }
        var s = root.scanSeat;
        root.scanSeat = root.scanSeat + 1;
        var nm = (root.host && typeof root.host.heroName === "function")
                 ? String(root.host.heroName(s) || "") : "";
        if (nm.length === 0) return;                   // 座位无武将（空位）→ 不画
        var r = (root.host && typeof root.host.seatRect === "function")
                ? root.host.seatRect(s) : null;
        if (r === null || r.w <= 0) return;
        seatFlash.flash(r.x, r.y, r.w, r.h, "gold", root.reduceMotion);
        heroSlot.text = nm;
        heroSlot.colorScheme = "gold";
        heroSlot.mode = "floatUp";
        heroSlot.fontStyle = "caption";
        heroSlot.duration = 520;
        heroSlot.anchorX = r.x + r.w / 2;
        heroSlot.anchorY = r.y + r.h * 0.34;
        heroSlot.play();
    }

    Timer {
        id: revealTimer
        interval: 120
        repeat: true
        onTriggered: root._tickReveal()
    }

    FxSeatFlash { id: seatFlash }
    FxFloatSlot { id: heroSlot }

    Item {
        id: box
        objectName: "sgs.fx.gameStart"
        visible: false
        opacity: 0.0
        anchors.horizontalCenter: parent.horizontalCenter
        y: Math.round(root.height * 0.26)
        width: Math.min(root.width * 0.6, SgsTheme.dp(420))
        height: SgsTheme.dp(132)

        // ★底色**必须不透明**：原先写 0.88，实测座位牌上的武将 id（zhuyun / simayi）
        //   会透上来压在「主公 · 一号位」上，两行字互相咬（截图取证见 S10_ch10 §4）。
        //   揭晓是一次性 1.8s 横幅，遮住中央处理区是可接受的；读不清不可接受。
        Rectangle {
            anchors.fill: parent
            radius: SgsTheme.radius.md
            color: SgsTheme.color.bgPanel
            opacity: 1.0
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldBright
        }

        FontFx {
            id: roleFx
            anchors.horizontalCenter: parent.horizontalCenter
            y: SgsTheme.dp(8)
            fontStyle: "title"
            colorScheme: "gold"
            mode: "flip"
        }

        Text {
            id: lordLabel
            anchors.horizontalCenter: parent.horizontalCenter
            y: SgsTheme.dp(44)
            visible: false
            text: ""
            color: SgsTheme.color.textGold
            font.pixelSize: SgsTheme.font.caption
        }

        // ③ 胜利条件（4.5.8 第 6 条：本人身份 + 主公亮明 + 胜利条件）
        Text {
            id: winLabel
            objectName: "sgs.fx.winCondition"
            anchors.horizontalCenter: parent.horizontalCenter
            y: SgsTheme.dp(66)
            width: parent.width - SgsTheme.dp(16)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            visible: false
            text: ""
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.micro
        }

        Text {
            id: footLabel
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.dp(8)
            visible: false
            text: "对局开始"
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.body
            font.bold: true
        }
    }

    NumberAnimation {
        id: fadeIn
        target: box
        property: "opacity"
        from: 0.0; to: 1.0
        duration: Math.max(1, 300)
        easing.type: Easing.OutQuad
    }

    Timer {
        id: hideTimer
        interval: 1800
        repeat: false
        onTriggered: { box.visible = false; box.opacity = 0.0; }
    }
}
