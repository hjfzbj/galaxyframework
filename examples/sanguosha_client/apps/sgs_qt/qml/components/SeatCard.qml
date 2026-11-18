// qml/components/SeatCard.qml —— 房间等待页座位卡（UI 方案书 4.5.4「座位卡内部锚定」+ 状态矩阵）
//
// ★所有内部位置都是**归一化坐标**（相对 cardW × cardH），零写死 px（4.5.4 红线）。
// ★头像区是「玩家头像占位」：浅色底 + 暗黑人形剪影，方形 1:1。
//   等待页尚未选将 → 不加载 images/heroes/**、不套用 r_h=3:4（4.5.4 明文）。
// ★空位与已入座用**同一剪影**，仅 opacity 不同（0.22 vs 1.0），入座 240ms 翻亮，
//   不换图不闪白屏（官方形态对标表）。
// ★状态矩阵（4.5.4）：空位虚线金框 / 本人 2dp 金 + 「我」角标 / 已准备金 8% 叠层 +
//   ReadySeal / 临界未准备 2dp 朱砂 + 朱砂 6% 叠层慢速呼吸 / 离线降饱和 55% /
//   hover 上浮 4dp 120ms。
// ★同 IP 朱砂条由 players[].sameIpWith（C-09，第 6 章）驱动，字段缺席时自动隐藏——
//   只落 UI 槽位，不造假数据。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../js/format.js" as Fmt
import "../js/layout.js" as Layout

Item {
    id: root

    property var player: ({})
    property int seatIndex: 0
    property bool empty: true
    property bool showKick: false
    // ★6.3.2：kind=offline 的掉线宽限秒数（由 RoomPage 从同一条 RoomTimerPush 算出，
    //   只给本座位；本卡不起 Timer、不另算秒数）。0=无宽限。
    property int offlineRemainingSec: 0

    signal kickRequested()
    signal profileRequested()

    readonly property bool isSelf: player && player.isSelf === true
    readonly property bool isOwner: player && player.isOwner === true
    readonly property bool isAi: player && player.isAi === true      // ★role 名是 isAi（player_list_model.h）
    readonly property bool ready: player && player.ready === true
    readonly property bool online: !player || player.online === undefined ? true : player.online === true
    readonly property string sameIpWith: player && player.sameIpWith !== undefined
                                         ? String(player.sameIpWith) : ""   // C-09 达标态驱动
    // S-14 / C-12（6.3.2）未合流前字段缺席 → 不显倒计时；字段一到即自动生效
    readonly property bool hasDeadline: !empty && player && player.remainingMs !== undefined
                                        && player.totalMs !== undefined && player.totalMs > 0
    readonly property real deadlineRatio: hasDeadline
        ? Math.max(0, Math.min(1, Number(player.remainingMs) / Number(player.totalMs))) : 1.0
    readonly property bool counting: hasDeadline && !ready && deadlineRatio > 0
    readonly property bool critical: counting && deadlineRatio < 0.25   // 「临界未准备」行
    readonly property bool hovered: hoverArea.containsMouse
    // ★「我」角标的占位量（右上角，与踢人 ✕ 同槽——本人卡永不出踢人，两者互斥）。
    //   为什么放右上而不是左上：左上角就是汉字位次的位置，旧实现两者 x/y 完全重合，
    //   本人卡位次被压掉首字读成「我」号位；只把位次右移，又会在窄卡
    //   （1024 八人局，卡宽 ≈153dp）上撞到居中的房主「冠」，读成「一号位冠」。
    //   移到右上后位次与「冠」都留在原位，任何卡宽下都不再有挤字。
    readonly property real selfTagShift: (isSelf && !empty)
                                         ? Math.round(width * 0.13) + SgsTheme.size("gapXs") : 0

    // 入座 240ms 反馈（空位→有人）：scale 0.96→1，同源剪影 opacity 走 Behavior
    onEmptyChanged: if (!empty) joinPulse.restart()

    // ---- 卡底（状态矩阵「卡边框 / 底」列）----
    Rectangle {
        id: cardBase
        anchors.fill: parent
        radius: SgsTheme.radius.md
        color: root.empty ? SgsTheme.color.overlayDark : SgsTheme.color.bgPanel
        opacity: root.empty ? 0.45 : (root.online ? 1.0 : 0.55)   // 离线降饱和近似
        // ★6.3.2 / 8.11 #42：掉线座位用**朱砂**描边（原实现是禁用灰，与方案书不符）
        border.width: (root.isSelf || root.critical || !root.online)
                      ? Math.max(2, Math.round(SgsTheme.size("borderThick")))
                      : Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.critical ? SgsTheme.color.semanticDanger
                    : (!root.online ? SgsTheme.color.cinnabar
                    : (root.isSelf ? SgsTheme.color.goldBright
                    : (root.ready ? SgsTheme.color.goldBright : SgsTheme.color.goldDim)))
    }

    // 空位虚线金框（Canvas 自绘，零位图；零 Glow/Blur）
    Canvas {
        id: dashFrame
        anchors.fill: parent
        visible: root.empty
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            var w = width, h = height, r = SgsTheme.radius.md * 1.2, lw = 2;
            ctx.strokeStyle = String(SgsTheme.color.goldDim);
            ctx.lineWidth = lw;
            ctx.setLineDash([5, 4]);
            ctx.beginPath();
            ctx.moveTo(r, lw / 2);
            ctx.lineTo(w - r, lw / 2);
            ctx.arcTo(w - lw / 2, lw / 2, w - lw / 2, r, r);
            ctx.lineTo(w - lw / 2, h - r);
            ctx.arcTo(w - lw / 2, h - lw / 2, w - r, h - lw / 2, r);
            ctx.lineTo(r, h - lw / 2);
            ctx.arcTo(lw / 2, h - lw / 2, lw / 2, h - r, r);
            ctx.lineTo(lw / 2, r);
            ctx.arcTo(lw / 2, lw / 2, r, lw / 2, r);
            ctx.closePath();
            ctx.stroke();
        }
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        Component.onCompleted: requestPaint()
    }

    // 金 8% 叠层（已准备）/ 朱砂叠层（临界未准备，0.06↔0.13 慢速呼吸）
    Rectangle {
        id: readyOverlay
        anchors.fill: parent
        radius: SgsTheme.radius.md
        color: SgsTheme.color.goldBright
        opacity: root.ready && !root.empty && !root.critical ? 0.08 : 0
        Behavior on opacity { NumberAnimation { duration: 240 } }
    }
    Rectangle {
        id: critOverlay
        anchors.fill: parent
        radius: SgsTheme.radius.md
        color: SgsTheme.color.cinnabar
        opacity: root.critical ? 0.06 : 0
        Behavior on opacity { enabled: !root.critical; NumberAnimation { duration: 240 } }
        // 慢速呼吸（3.7.4：纯属性动画，reduceMotion 静止）
        SequentialAnimation on opacity {
            running: root.critical && !SgsTheme.reduceMotion
            loops: Animation.Infinite
            NumberAnimation { from: 0.06; to: 0.13; duration: 1100; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.13; to: 0.06; duration: 1100; easing.type: Easing.InOutSine }
        }
    }

    // hover：上浮 4dp + 明度 +10%（120ms 纯属性动画；按下不缩尺寸）
    transform: Translate {
        id: lift
        y: root.hovered && !root.empty && !SgsTheme.reduceMotion ? -SgsTheme.dp(4) : 0
        Behavior on y { NumberAnimation { duration: 120 } }
    }
    Rectangle {
        anchors.fill: parent
        radius: SgsTheme.radius.md
        color: SgsTheme.color.cardPaper
        opacity: root.hovered && !root.empty ? 0.06 : 0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }

    // ---- 顶行 (0.03,0.03,0.94,0.17)：汉字位次 + 房主冠 + AI 徽 + 在线点 ----
    Item {
        x: parent.width * 0.03
        y: parent.height * 0.03
        width: parent.width * 0.94
        height: parent.height * 0.17

        Text {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: Fmt.cnSeat(root.seatIndex + 1)                  // ★汉字位次（4.5.4 顶行）
            color: SgsTheme.color.gold
            font.pixelSize: SgsTheme.font.caption
        }
        Text {
            anchors.centerIn: parent
            visible: root.isOwner
            text: "冠"
            color: SgsTheme.color.goldBright
            font.pixelSize: SgsTheme.font.caption
            font.bold: true
        }
        Text {
            anchors.centerIn: parent
            anchors.horizontalCenterOffset: -SgsTheme.size("gapXl")
            visible: root.isAi
            text: "AI"
            // bamboo 是「分隔线 / 底纹」用色（方案书 3.8.1），拿它当字色在暗底上只有
            // 1.7:1；AI 徽是中性托管标记，改用次文色
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.caption
        }
        Rectangle {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            // 本人卡的「我」角标占右上角 → 在线点让到角标左侧
            anchors.rightMargin: root.selfTagShift
            width: Math.round(SgsTheme.size("gapSm") * 1.4)
            height: width
            radius: width * 0.5
            color: root.online ? SgsTheme.color.semanticOnline : SgsTheme.color.semanticDisabled
        }
    }

    // 「我」角标（本人行：2dp 金框 + 角标）
    // ★位置：卡**右上角**（0.84,0.03,0.13,0.13），与踢人 ✕ 的命中区同槽。
    //   本人卡永不出踢人（kickBtn 只在非己座位），两者互斥，不会互相遮挡。
    Rectangle {
        visible: root.isSelf && !root.empty
        x: parent.width * 0.84
        y: parent.height * 0.03
        width: parent.width * 0.13
        height: parent.height * 0.13
        radius: SgsTheme.radius.pill
        color: SgsTheme.color.cinnabar
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.goldBright
        z: 6
        Text {
            anchors.centerIn: parent
            text: "我"
            color: SgsTheme.color.textMain
            font.pixelSize: SgsTheme.font.caption
        }
    }

    // ---- 头像区 (0.28,0.22,0.44,0.46)：方形 1:1 剪影 ----
    Item {
        id: avatarArea
        x: parent.width * 0.28
        y: parent.height * 0.22
        width: parent.width * 0.44
        height: parent.height * 0.46
        z: 2

        // 入座 scale 0.96→1（240ms）
        scale: 1.0
        transform: Scale {
            id: avatarScale
            origin.x: avatarArea.width / 2
            origin.y: avatarArea.height / 2
            xScale: 1.0
            yScale: 1.0
        }

        Rectangle {
            id: avatar
            readonly property real side: Math.min(avatarArea.width, avatarArea.height)
            anchors.centerIn: parent
            width: side
            height: side
            radius: SgsTheme.radius.sm
            color: SgsTheme.color.bgTable
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim

            // 人形剪影：头 + 半身（同源图形，空位/入座只差 opacity，240ms 翻亮）
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                y: parent.height * 0.18
                width: parent.width * 0.34
                height: width
                radius: width * 0.5
                color: SgsTheme.color.inkSilhouette
                opacity: root.empty ? 0.22 : 1.0
                Behavior on opacity { NumberAnimation { duration: 240 } }
            }
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: parent.height * 0.10
                width: parent.width * 0.56
                height: parent.height * 0.40
                radius: width * 0.45
                color: SgsTheme.color.inkSilhouette
                opacity: root.empty ? 0.22 : 1.0
                Behavior on opacity { NumberAnimation { duration: 240 } }
            }

            // 同 IP 朱砂条（叠在头像区上沿；players[].sameIpWith —— C-09 第 6 章驱动，
            // 字段缺席自动隐藏，不造假）
            Rectangle {
                visible: root.sameIpWith.length > 0
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: avatarArea.height * (0.10 / 0.46)      // 归一化 (…,0.10) 对头像区
                color: SgsTheme.color.cinnabar
                // 0.72 会让条上的「同 IP」字混进底色，抬到 0.9 保证可读
                opacity: 0.9
                Text {
                    anchors.centerIn: parent
                    text: "同 IP"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            // ReadySeal (0.50,0.56,0.22,0.12)：头像区右下「准」字印章（仅已准备）
            Rectangle {
                visible: !root.empty && root.ready
                x: avatar.width * 0.52
                y: avatar.height * 0.72
                width: avatar.width * 0.42
                height: avatar.height * 0.26
                radius: SgsTheme.radius.pill
                color: SgsTheme.color.cinnabar
                border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                border.color: SgsTheme.color.goldBright
                Text {
                    anchors.centerIn: parent
                    text: "准"
                    color: SgsTheme.color.textMain
                    font.pixelSize: SgsTheme.font.caption
                }
            }
        }
    }

    // ---- 昵称行 (0.03,0.70,0.94,0.12) ----
    Text {
        x: parent.width * 0.03
        y: parent.height * 0.70
        width: parent.width * 0.94
        height: parent.height * 0.12
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: Text.AlignHCenter
        text: root.empty ? "等待玩家"
                : Fmt.ellipsis(root.player.nickname ? root.player.nickname : "", 8)
        color: root.empty ? SgsTheme.color.textDim : SgsTheme.color.textMain
        font.pixelSize: SgsTheme.font.body
        elide: Text.ElideRight
        opacity: root.empty ? 0.8 : 1.0
        Behavior on opacity { NumberAnimation { duration: 240 } }   // 昵称淡入
    }

    // ---- 就绪行 (0.03,0.83,0.94,0.12) ----
    Text {
        visible: !root.empty
        x: parent.width * 0.03
        y: parent.height * 0.83
        width: parent.width * 0.94
        height: parent.height * 0.12
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: Text.AlignHCenter
        text: !root.online
            ? (root.offlineRemainingSec > 0
               ? "重连中 " + root.offlineRemainingSec + " s" : "离线")
            : (root.ready ? "已准备 ✓" : "未准备")
        // ★秒数只由下方 PrepareDeadlineBar 承担（4.5.4：就绪行只写「未准备 / 已准备 ✓」，
        //   倒计时条「显 N s」）。旧实现在就绪行又拼了一次「· N s」，同一张卡上出现两个
        //   相同的秒数，且两者纵向只差 0.07H，小卡上会挤成一行读不清。
        color: !root.online ? SgsTheme.color.textDim
            : (root.ready ? SgsTheme.color.goldBright : SgsTheme.color.textDanger)
        font.pixelSize: SgsTheme.font.caption
    }

    // ---- 倒计时条 PrepareDeadlineBar (0.03,0.955,0.94,0.025) ----
    // 收缩 + 显「N s」；已准备 / 归零 / 离座即清条；<25% 转朱砂（4.5.4 / 6.3.2）
    Item {
        visible: root.counting
        x: parent.width * 0.03
        y: parent.height * 0.90
        width: parent.width * 0.94
        height: parent.height * 0.06
        // ★6.3.2：条高 = clamp(0.02·cardH, 3, 5)dp，公式唯一实现在 js/layout.js。
        readonly property real barH: SgsTheme.dp(Layout.deadlineBarH(root.height))

        Text {
            anchors.right: parent.right
            anchors.top: parent.top
            text: Fmt.seconds(root.player.remainingMs)             // ★「N s」全场可见
            color: root.critical ? SgsTheme.color.textDanger : SgsTheme.color.textGold
            font.pixelSize: SgsTheme.font.caption
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: parent.barH
            color: SgsTheme.color.bgControl

            Rectangle {
                width: parent.width * root.deadlineRatio
                height: parent.height
                color: root.critical ? SgsTheme.color.semanticDanger : SgsTheme.color.gold
                // ★200ms 纯属性动画（3.7.4），与 C++ 侧唯一单调钟的 200ms 读数同频；
                //   reduceMotion 时直接终态，不做入场动效。
                Behavior on width {
                    enabled: !SgsTheme.reduceMotion
                    NumberAnimation { duration: 200 }
                }
            }
        }
    }

    // ---- 踢人按钮 (0.82,0.03,0.15,0.15)：仅房主·非己；命中区恒定 ≥24dp ----
    Rectangle {
        id: kickBtn
        visible: root.showKick && !root.empty
        x: parent.width * 0.82
        y: parent.height * 0.03
        width: parent.width * 0.15
        height: parent.width * 0.15
        radius: SgsTheme.radius.pill
        color: "transparent"
        border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: SgsTheme.color.semanticDanger
        z: 20                       // ★压过整卡 MouseArea，点击不被资料浮层抢走

        Text {
            anchors.centerIn: parent
            text: "✕"
            color: SgsTheme.color.textDanger
            font.pixelSize: SgsTheme.font.caption
        }
        MouseArea {
            // 命中区恒定 ≥24dp（负 margin 外扩），按下不缩尺寸
            anchors.fill: parent
            anchors.margins: -Math.max(0, (SgsTheme.dp(24) - kickBtn.width) / 2)
            cursorShape: Qt.PointingHandCursor
            onClicked: root.kickRequested()
        }
    }

    // ---- 整卡点击查资料（z 低于踢人按钮；空位不可点）----
    MouseArea {
        id: hoverArea
        anchors.fill: parent
        enabled: !root.empty
        hoverEnabled: true
        cursorShape: root.empty ? Qt.ArrowCursor : Qt.PointingHandCursor
        onClicked: root.profileRequested()
    }

    // 入座 240ms：scale 0.96→1（同源剪影翻亮走 Behavior）
    SequentialAnimation {
        id: joinPulse
        NumberAnimation {
            target: avatarScale; property: "xScale"
            from: 0.96; to: 1.0; duration: 240; easing.type: Easing.OutBack
        }
        NumberAnimation {
            target: avatarScale; property: "yScale"
            from: 0.96; to: 1.0; duration: 240; easing.type: Easing.OutBack
        }
    }
}
