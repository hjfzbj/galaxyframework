// qml/ask/HeroPickPanel.qml —— AskType 17 HERO_PICK 的候选区组件（方案书 9.2 第 17 行 / 4.5.8）
//
// ★宿主是整页 HeroPickPage（选将发生在 GameStartPush 之前，对局页还没有数据），
//   本组件只负责「候选卡横排 + 选中上浮 + hover 技能全文」这一段，
//   页面侧继续承担倒计时 / 身份占位 / AI 座位条 / 确定按钮。
// ★下标语义（9.3 第 2 条白名单之一）：选中项 = hero_candidates 的**下标**，
//   禁止按武将名匹配（服务端候选顺序即下标顺序，名字可能重复 / 本地缺翻译）。
// ★本组件不筛候选、不判主公、不排序：candidates 原样来自 currentAsk.hero_candidates。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "../components"

Item {
    id: root

    property var candidates: []
    property int selected: -1
    // hover 中的武将 id（页面用它驱动技能全文面板）
    property string hoverHeroId: ""

    signal picked(int index)
    signal activated(int index)

    function heroIdAt(i) {
        return String(root.candidates[i] !== undefined ? root.candidates[i] : "");
    }

    // ★2026-11-22：候选卡改为**居中 Row**（选将候选恒为 3–5 张，无需滚动），
    //   卡片宽度按高度取 0.68 的牌面比例，不再被固定 heroW 挤成窄条。
    Row {
        id: cards
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        height: root.height
        spacing: SgsTheme.size("gapMd")

        Repeater {
            model: root.candidates

            delegate: GiltFrame {
                id: heroCard
                readonly property string hid: String(modelData)
                readonly property var info: gameClient.heroInfo(hid)
                readonly property var skills: gameClient.heroSkills(hid)
                readonly property real cardW: Math.max(
                    SgsTheme.size("heroW"),
                    Math.min(root.height * 0.68, SgsTheme.dp(210),
                             (root.width - SgsTheme.size("gapMd") * Math.max(0, root.candidates.length - 1)
                              - SgsTheme.size("gapLg") * 2) / Math.max(1, root.candidates.length)))
                width: cardW
                height: root.height
            // 选中：金框 + 上浮 8dp（4.5.8 交互）
            y: root.selected === index ? -SgsTheme.dp(8) : 0
            Behavior on y { NumberAnimation { duration: 120 } }
            outerColor: root.selected === index ? SgsTheme.color.goldBright
                                                : SgsTheme.color.gold
            innerColor: root.selected === index ? SgsTheme.color.gold
                                                : SgsTheme.color.goldDim
            opacity: root.selected === index ? 1.0 : 0.94

            Column {
                anchors.fill: parent
                anchors.bottomMargin: root.selected === index ? SgsTheme.dp(8) : 0
                spacing: SgsTheme.size("gapXs")

                // 武将图 / 缺图占位（3.5：浅底 + 暗黑人形，零位图依赖）
                Item {
                    width: parent.width
                    height: parent.height * 0.36

                    Image {
                        anchors.fill: parent
                        fillMode: Image.PreserveAspectFit
                        cache: false
                        source: "image://sgs/hero/" + heroCard.hid
                    }
                    HeroSilhouette {
                        anchors.fill: parent
                        heroName: ""
                        kingdom: -1
                        // provider 缺图返回 1×1 全透明 → 本层透出（3.4 兜底）
                    }
                }

                // 中文名 + 势力徽 + 勾玉上限（4.5.8 候选区三件套）
                // ★姓名独占一行并显式给宽：三件横排会溢出金框，且不设宽时 elide 永不触发。
                Column {
                    id: heroTitle
                    width: heroCard.width - SgsTheme.size("gapSm") * 2
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: SgsTheme.size("gapXs")
                    readonly property bool hasBadge: heroCard.info
                        && heroCard.info.kingdomName !== undefined
                        && String(heroCard.info.kingdomName).length > 0
                    readonly property bool hasHp: heroCard.info
                        && heroCard.info.maxHp !== undefined

                    Text {
                        width: parent.width
                        // ★13.1「新增武将」：界限突破等长名必须完整可辨，不能 elide 成「关羽…」。
                        //   单行内按宽度自动缩字号，最低到 caption；短名保持原字号。
                        height: SgsTheme.font.title * 1.5
                        horizontalAlignment: Text.AlignHCenter
                        text: String(heroCard.info && heroCard.info.name ? heroCard.info.name
                                 : (heroCard.hid.length > 0 ? heroCard.hid : "—"))
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.title
                        fontSizeMode: Text.Fit
                        minimumPixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                    Row {
                        visible: heroTitle.hasBadge || heroTitle.hasHp
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: SgsTheme.size("gapXs")
                        // 势力徽（kingdomName 缺席则不显，不造假）
                        Rectangle {
                            visible: heroTitle.hasBadge
                            anchors.verticalCenter: parent.verticalCenter
                            width: kingdomTxt.implicitWidth + SgsTheme.size("gapXs") * 2
                            height: kingdomTxt.implicitHeight + 2
                            radius: SgsTheme.radius.pill
                            color: SgsTheme.color.bgControl
                            border.width: 1
                            border.color: SgsTheme.color.goldDim
                            Text {
                                id: kingdomTxt
                                anchors.centerIn: parent
                                text: heroCard.info ? String(heroCard.info.kingdomName) : ""
                                color: SgsTheme.color.textGold
                                font.pixelSize: SgsTheme.font.caption
                            }
                        }
                        // 勾玉上限（maxHp 缺席不显）
                        Text {
                            visible: heroTitle.hasHp
                            anchors.verticalCenter: parent.verticalCenter
                            text: "勾玉 " + String(heroCard.info.maxHp)
                            color: SgsTheme.color.textDanger
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }
                }

                // 技能列表（中文 desc 摘要前 40 字；hover 展开全文）
                Text {
                    width: parent.width
                    // ★2026-11-22：技能区吃掉「图片 + 标题」之外的**全部剩余高度**，
                    //   不再固定 30% 把第二行正文拦腰裁断。
                    height: Math.max(SgsTheme.font.caption * 2.4,
                                     parent.height - parent.height * 0.36 - heroTitle.height
                                     - SgsTheme.size("gapXs") * 2)
                    clip: true
                    wrapMode: Text.WordWrap
                    elide: Text.ElideRight
                    text: {
                        var hs = heroCard.skills;
                        if (!hs || hs.length === 0) return "（技能数据未加载）";
                        var out = "";
                        for (var i = 0; i < hs.length; ++i) {
                            var d = String(hs[i].desc ? hs[i].desc : "");
                            if (cardMouse.containsMouse) {
                                out += String(hs[i].name ? hs[i].name : "") + "：" + d + "\n";
                            } else {
                                if (d.length > 40) d = d.substring(0, 40) + "…";
                                out += String(hs[i].name ? hs[i].name : "") + "：" + d + "\n";
                            }
                        }
                        return out;
                    }
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }
            }

            MouseArea {
                id: cardMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.picked(index)
                onDoubleClicked: root.activated(index)
                onContainsMouseChanged:
                    root.hoverHeroId = containsMouse ? heroCard.hid : "";
            }
            }
        }
    }
}
