// qml/components/MyHeroFrame.qml —— 本人武将框（UI 方案书 8.2.2 / 8.2.3 / 8.11.4）
//
// ★与官方十周年一致、且**刻意不同于**他人 SeatUnit：本人的「势力 + 武将名」横排
//   在同一个 HeroNameTag 里，位于武将图片左上角、约一半漏出图片外；
//   他人的势力徽在图内左上、武将名在底部信息带。
// ★本人技能按钮**不在本框**（SkillRail 在 PlayStrip 右缘，4.5.5 / 8.10.2）。
// ★底部三行：勾玉（按 maxHp 动态格数）+ 护甲位 / 手牌 当前·上限 + 范围 + 需弃 M 张 /
//   扩展包预留位。手牌上限只认 gameClient.handLimitOf(mySeat)（G-17 权威值）。
// ★hover 复用 HeroDetailCard（8.2.5 / V8-47），数据只取公开信息。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../js/format.js" as Fmt

Item {
    id: root
    objectName: "sgs.myHeroFrame"

    property var self: ({})
    property int mySeat: -1
    property int lordSeat: -1
    property int handCount: 0
    property int handLimit: -1
    property int attackRange: -1
    property int needDiscard: 0          // currentAsk.min_choose（弃牌阶段）
    property bool reduceMotion: false
    property var skills: []
    signal hoverHero(var info)
    signal hoverLeft()

    readonly property string heroId: String(root.self && root.self.heroId ? root.self.heroId : "")
    readonly property string heroName: String(root.self && root.self.heroName
                                              ? root.self.heroName : root.heroId)
    readonly property string kingdomName: String(root.self && root.self.kingdomName
                                                  ? root.self.kingdomName : "?")
    readonly property int hp: root.self && root.self.hp !== undefined ? Number(root.self.hp) : 0
    readonly property int maxHp: root.self && root.self.maxHp !== undefined
                                 ? Number(root.self.maxHp) : 0
    readonly property int armor: root.self && root.self.armor !== undefined
                                 ? Number(root.self.armor) : 0
    readonly property bool isLord: root.lordSeat >= 0 && root.lordSeat === root.mySeat
    readonly property bool overLimit: root.handLimit >= 0 && root.handCount > root.handLimit
    readonly property real artH: root.height * 0.76
    readonly property real bandH: root.height - root.artH
    // 势力色（未知势力回落灰底，V8-13）
    readonly property color kingdomColor: {
        switch (root.kingdomName) {
        case "魏": return SgsTheme.color.kingdomWei;
        case "蜀": return SgsTheme.color.kingdomShu;
        case "吴": return SgsTheme.color.kingdomWu;
        case "群": return SgsTheme.color.kingdomQun;
        case "晋": return SgsTheme.color.kingdomJin;
        case "神": return SgsTheme.color.kingdomShen;
        default:   return SgsTheme.color.disabled;
        }
    }

    // ---- 武将图主体 (0,0,w,artH)；HeroNameTag 叠在其左上并溢出框外 ----
    Item {
        id: art
        x: 0; y: 0
        width: root.width; height: root.artH
        clip: true
        // ★3.5 兜底纪律①：QML 不写「资源是否存在」的分支。provider 缺图时返回
        //   1×1 全透明（Image.status 仍是 Ready），旧实现用 status 判显隐会把剪影
        //   一起藏掉，零资源下武将名 / 势力字全部丢失。改为「剪影常驻底层 + 图叠上层」，
        //   透明图自然透出剪影；3.4 已归一化到 ratio.hero，等比填满不留边。
        HeroSilhouette {
            anchors.fill: parent
            heroName: root.heroName
            kingdom: root.self && root.self.kingdom !== undefined
                     ? Number(root.self.kingdom) : -1
        }
        Image {
            anchors.fill: parent
            source: root.heroId.length > 0 ? "image://sgs/hero/" + root.heroId : ""
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            cache: false
        }
    }

    // ---- HeroNameTag：势力单字徽 + 书法武将名，左/上半漏出图片外 ----
    // ★宽度按内容自适应（8.2.2 的 0.78·w 是**上限**，不是定宽）：
    //   若按 0.78·w 画满，盒体右缘 = 0.68·w，会盖住右上角行的「N 号位」文字
    //   （实测「未」被压掉一半），与 8.2.2「与 HeroNameTag 分处左上 / 右上，不重叠」相悖。
    //   故 width = min(0.78·w, 内容宽)，内容宽再夹到 [0.42·w, 0.72·w]——
    //   0.72·w 保证右边界 ≤ 0.62·w（右上角行起点），彻底消除重叠。
    Rectangle {
        id: nameTag
        // ★用 TextMetrics 量宽而不是绑 nameText.implicitWidth：后者与 nameText.width
        //   （= 本盒宽 − 徽标）构成循环绑定，会抛 "Binding loop detected"，破坏零告警门禁。
        readonly property real tagBadgeW: Math.max(SgsTheme.dp(20), root.height * 0.13 * 0.85)
        readonly property real tagGap: SgsTheme.size("gapXs")
        readonly property real tagContentW: tagBadgeW + tagGap * 3 + nameMetrics.advanceWidth
        x: -root.width * 0.10
        y: -root.height * 0.05
        width: Math.max(root.width * 0.42,
                        Math.min(root.width * 0.78, Math.min(root.width * 0.72, tagContentW)))
        height: root.height * 0.13
        radius: SgsTheme.radius.sm
        color: SgsTheme.color.bgPanel
        border.width: 1
        border.color: SgsTheme.color.goldBright
        z: 3

        TextMetrics {
            id: nameMetrics
            font: nameText.font
            text: root.heroName.length > 0 ? root.heroName : "未选将"
        }
        Row {
            anchors.fill: parent
            anchors.margins: 1
            spacing: nameTag.tagGap
            Rectangle {
                id: nameBadge
                anchors.verticalCenter: parent.verticalCenter
                width: nameTag.tagBadgeW
                height: Math.min(parent.height, nameTag.tagBadgeW)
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
            Text {
                id: nameText
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(0, nameTag.width - nameBadge.width - nameTag.tagGap
                                   - SgsTheme.dp(4))
                elide: Text.ElideRight
                text: root.heroName.length > 0 ? root.heroName : "未选将"
                color: SgsTheme.color.goldBright
                font.pixelSize: SgsTheme.font.body
                font.bold: true
            }
        }
    }

    // ---- 右上角行：N 号位 + RoleBadge（本人恒显）+ 主公金「主」角标 ----
    // ★用 anchors 双向夹紧：身份徽 / 主公角标贴右缘，位次文字占剩余宽度并随字号自适应。
    //   原实现是固定 0.36·w 的 Row，内容超宽时身份徽会溢出框外（实测越界 6dp）并压住位次文字。
    Item {
        id: seatRow
        x: root.width * 0.62
        y: root.height * 0.02
        width: root.width * 0.36
        height: root.height * 0.11
        z: 3

        Row {
            id: seatBadges
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: parent.height
            spacing: SgsTheme.size("gapXs")

            RoleBadge {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(parent.height, SgsTheme.size("badgeSize"))
                height: width
                role: root.self && root.self.role !== undefined ? Number(root.self.role) : 255
                revealed: !!(root.self && root.self.role !== undefined
                             && Number(root.self.role) !== 255)
                badgeSize: width
            }
            Rectangle {
                visible: root.isLord
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(parent.height, SgsTheme.size("badgeSize"))
                height: width
                radius: SgsTheme.radius.sm
                color: "transparent"
                border.width: 1
                border.color: SgsTheme.color.goldBright
                Text {
                    anchors.centerIn: parent
                    text: "主"
                    color: SgsTheme.color.goldBright
                    font.pixelSize: SgsTheme.font.micro
                }
            }
        }

        Text {
            anchors.left: parent.left
            anchors.right: seatBadges.left
            anchors.rightMargin: SgsTheme.size("gapXs")
            anchors.verticalCenter: parent.verticalCenter
            text: root.mySeat >= 0 ? Fmt.cnSeat(root.mySeat + 1) : "未入座"
            color: SgsTheme.color.gold
            font.pixelSize: SgsTheme.font.caption
            horizontalAlignment: Text.AlignRight
            // 0.36·w − 徽标后的剩余宽度只有约 30dp，三位位次汉字必须靠 Fit 收字号
            fontSizeMode: Text.Fit
            minimumPixelSize: 8
        }
    }

    // ---- 状态标记行 ----
    StatusMarks {
        x: SgsTheme.dp(4)
        y: root.height * 0.16
        width: root.width * 0.62
        height: root.height * 0.09
        tied: root.self && root.self.chained === true
        flipped: root.self && root.self.flipped === true
        trustee: root.self && root.self.trustee === true
        offline: root.self && root.self.online === false
        fled: root.self && root.self.fled === true
        markSize: Math.max(SgsTheme.dp(12), root.height * 0.075)
    }

    // ---- 底部信息带三行 ----
    Rectangle {
        x: 0; y: root.artH
        width: root.width; height: root.bandH
        color: SgsTheme.color.bgBase2
        opacity: 0.94
        border.width: 1
        border.color: SgsTheme.color.goldDim

        Column {
            anchors.fill: parent
            anchors.margins: SgsTheme.size("gapXs")
            spacing: 1

            // 行 1：勾玉血槽 + 护甲预留位（按 maxHp 动态格数）
            HpBar {
                width: parent.width
                height: Math.max(SgsTheme.dp(14), parent.height * 0.32)
                hp: root.hp
                maxHp: root.maxHp
                armor: root.armor
                // 8.11.1：本人为主公时血槽整槽加金框
                isLord: root.isLord
                // 8.2.1：本人勾玉 16×16、间距 4dp（原 0.28·行高≈13dp / gapXs=2dp）
                unitSize: SgsTheme.dp(16)
                unitGap: SgsTheme.dp(4)
            }
            // ★#193（2026-11-16）：手牌计数（当前/上限/范围/需弃）已迁到**手牌区右侧**
            //   （playStrip 右上角），本框不再重复显示（用户定稿：手牌数量在手牌区右侧）。
            //   保留勾玉行与底部扩展包预留位。
        }
    }

    // ---- 8.2.5 hover 详情：本人框复用同一 HeroDetailCard ----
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
        onEntered: {
            if (root.reduceMotion) root.hoverHero(root.detailInfo());
            else hoverDelay.restart();
        }
        onExited: { hoverDelay.stop(); root.hoverLeft(); }
    }

    function detailInfo() {
        return {
            seat: root.mySeat,
            nickname: String(root.self && root.self.nickname ? root.self.nickname : "我"),
            heroId: root.heroId,
            heroName: root.heroName,
            kingdomName: root.kingdomName,
            hp: root.hp,
            maxHp: root.maxHp,
            handCount: root.handCount,
            phaseText: "",
            isLord: root.isLord,
            role: root.self && root.self.role !== undefined ? Number(root.self.role) : 255,
            skills: root.skills,
            anchor: root.mapToItem(null, 0, 0),
            size: Qt.size(root.width, root.height)
        };
    }
}
