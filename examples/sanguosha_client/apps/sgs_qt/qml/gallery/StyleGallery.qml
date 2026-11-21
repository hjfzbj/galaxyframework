// qml/gallery/StyleGallery.qml —— 第 3 章设计系统展厅（验收载体，非业务页面）
//
// 用途：3.10 的 V3-2 / V3-6 / V3-11 / V3-20 需要"看得见"的证据。
//   ★它不是 15 个业务页面之一，也不属于 4.3 的路由；第 4 章接入真实路由后，
//     本展厅保留为开发者自检页（DEVELOPER_NOTES 记录入口方式）。
// ★本文件同样受红线约束：零 #RRGGBB、零像素字号字面量、零位图图标、零 Glow/Shader。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
// 目录 import：controls / components / fx 三个子目录的类型（Qt 5.15 目录导入）
import "../controls"
import "../components"
import "../fx"

Item {
    id: root

    property string sectionTitle: ""

    InkScene {
        anchors.fill: parent
        seed: 1
        calligraphyText: "墨"
    }

    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapLg")
        contentWidth: width
        contentHeight: content.implicitHeight + SgsTheme.size("gapXl")
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: content
            width: flick.width - SgsTheme.size("gapLg")
            spacing: SgsTheme.size("gapLg")

            // ================= 标题 + 主题切换 =================
            Item {
                width: parent.width
                height: Math.max(plaque.implicitHeight, themeRow.height)

                PlaqueTitle {
                    id: plaque
                    text: "设计系统展厅"
                    anchors.left: parent.left
                }

                Row {
                    id: themeRow
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: SgsTheme.size("gapMd")

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "主题包"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.body
                    }
                    SgsComboBox {
                        width: SgsTheme.size("gapXl") * 7
                        items: SgsTheme.availableThemes
                        currentIndex: Math.max(0, SgsTheme.availableThemes.indexOf(SgsTheme.themeName))
                        onActivated: SgsTheme.loadTheme(String(items[index]))
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "减少动效"
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.body
                    }
                    SgsSwitch {
                        anchors.verticalCenter: parent.verticalCenter
                        checked: SgsTheme.reduceMotion
                        onToggled: SgsTheme.reduceMotion = checked
                    }
                }
            }

            // ================= 1. 国风构件 + 通用控件 =================
            GiltFrame {
                width: parent.width
                height: controls.implicitHeight + SgsTheme.size("gapLg") * 2

                Column {
                    id: controls
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    SectionLabel { text: "3.8.8 国风构件 / 3.8.5 通用控件" }

                    Flow {
                        width: parent.width
                        spacing: SgsTheme.size("gapMd")

                        GiltButton { text: "主操作" ; primary: true }
                        GiltButton { text: "次操作"; primary: false }
                        GiltButton { text: "离开"; danger: true }
                        GiltButton { text: "禁用态"; primary: true; enabled: false }

                        SealTag { text: "推荐" }
                        SgsCheckBox { text: "已勾选"; checked: true }
                        SgsCheckBox { text: "未勾选"; checked: false }
                        SgsRadioButton { text: "单选 A"; checked: true }
                        SgsRadioButton { text: "单选 B"; checked: false }
                        SgsSwitch { checked: true }
                        SgsComboBox { width: SgsTheme.size("gapXl") * 7; items: ["身份场", "人机", "竞技场"] }
                        SgsBusyIndicator { running: true }
                    }

                    SgsTabBar {
                        width: parent.width
                        tabs: ["房间", "世界", "战报"]
                        currentIndex: 0
                        unread: [true, false, false]
                    }

                    // 3.8.5 Tooltip / 抽屉：勾选即演示（V3-20 第 9 / 10 项的可目视入口）
                    Row {
                        spacing: SgsTheme.size("gapXl")

                        SgsCheckBox {
                            id: tipSwitch
                            text: "显示 Tooltip（技能描述）"
                            checked: false
                        }
                        SgsCheckBox {
                            id: drawerSwitch
                            text: "展开抽屉（模式大厅世界聊天）"
                            checked: false
                        }
                    }
                }
            }

            // ================= 2. 血条 / 倒计时 / 阶段 =================
            GiltFrame {
                width: parent.width
                height: vitals.implicitHeight + SgsTheme.size("gapLg") * 2

                Column {
                    id: vitals
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    SectionLabel { text: "3.2 HpBar（★按 maxHp 动态格数，禁止写死 4）/ CountdownBar / PhaseIndicator" }

                    Row {
                        spacing: SgsTheme.size("gapXl")
                        Text { text: "3 血"; color: SgsTheme.color.textDim; font.pixelSize: SgsTheme.font.caption }
                        HpBar { anchors.verticalCenter: parent.verticalCenter; maxHp: 3; hp: 2 }
                        Text { text: "5 血"; color: SgsTheme.color.textDim; font.pixelSize: SgsTheme.font.caption }
                        HpBar { anchors.verticalCenter: parent.verticalCenter; maxHp: 5; hp: 4; armor: 1 }
                        Text { text: "8 血"; color: SgsTheme.color.textDim; font.pixelSize: SgsTheme.font.caption }
                        HpBar { anchors.verticalCenter: parent.verticalCenter; maxHp: 8; hp: 8 }
                    }

                    Row {
                        spacing: SgsTheme.size("gapLg")
                        Text { text: "倒计时"; color: SgsTheme.color.textDim; font.pixelSize: SgsTheme.font.caption }
                        CountdownBar {
                            width: SgsTheme.size("gapXl") * 10
                            anchors.verticalCenter: parent.verticalCenter
                            totalMs: 15000; remainingMs: 11000
                        }
                        CountdownBar {
                            width: SgsTheme.size("gapXl") * 10
                            anchors.verticalCenter: parent.verticalCenter
                            totalMs: 15000; remainingMs: 2000
                        }
                    }

                    Row {
                        spacing: SgsTheme.size("gapLg")
                        Text { text: "座位条"; color: SgsTheme.color.textDim; font.pixelSize: SgsTheme.font.caption }
                        SeatTimerBar {
                            width: SgsTheme.size("gapXl") * 8
                            anchors.verticalCenter: parent.verticalCenter
                            totalMs: 15000; remainingMs: 9000; authoritative: true; hostHeight: 1080
                        }
                        SeatTimerBar {
                            width: SgsTheme.size("gapXl") * 8
                            anchors.verticalCenter: parent.verticalCenter
                            totalMs: 15000; remainingMs: 3000; authoritative: false; hostHeight: 1080
                        }
                    }

                    Row {
                        spacing: SgsTheme.size("gapLg")
                        Text { text: "阶段"; color: SgsTheme.color.textDim; font.pixelSize: SgsTheme.font.caption }
                        PhaseIndicator { anchors.verticalCenter: parent.verticalCenter; phaseId: 3 }
                        PhaseIndicator { anchors.verticalCenter: parent.verticalCenter; phaseId: 255 }
                    }
                }
            }

            // ================= 3. 卡牌 =================
            GiltFrame {
                width: parent.width
                height: cards.implicitHeight + SgsTheme.size("gapLg") * 2

                Column {
                    id: cards
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    SectionLabel { text: "3.8.2 CardFrame（缺图兜底形态）/ CardBack / SuitRankTag" }

                    Row {
                        spacing: SgsTheme.size("gapLg")

                        CardFrame {
                            anchors.verticalCenter: parent.verticalCenter
                            nameCn: "杀"; suit: 0; rank: 7; cardType: 0
                        }
                        CardFrame {
                            anchors.verticalCenter: parent.verticalCenter
                            nameCn: "无懈可击"; suit: 1; rank: 12; cardType: 2
                        }
                        CardFrame {
                            anchors.verticalCenter: parent.verticalCenter
                            nameCn: "诸葛连弩"; suit: 2; rank: 1; cardType: 3; weaponRange: 1
                        }
                        CardFrame {
                            anchors.verticalCenter: parent.verticalCenter
                            nameCn: "杀"; suit: 3; rank: 13; cardType: 0; selectable: false
                        }
                        CardBack { anchors.verticalCenter: parent.verticalCenter }

                        Column {
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: SgsTheme.size("gapSm")
                            SuitRankTag { suit: 0; rank: 11 }
                            SuitRankTag { suit: 1; rank: 1 }
                            SuitRankTag { suit: 2; rank: 13 }
                            SuitRankTag { suit: 3; rank: 10 }
                        }
                    }
                }
            }

            // ================= 4. 座位与状态 =================
            GiltFrame {
                width: parent.width
                height: seats.implicitHeight + SgsTheme.size("gapLg") * 2

                Column {
                    id: seats
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    // ★窄窗口（1024×640）下必须换行，否则标题会被右边缘裁掉（V3-18）
                    SectionLabel {
                        text: "3.5 HeroSilhouette（缺图占位）/ RoleBadge / JudgeMark / EquipSlotView / StatusMarks / TurnRing / TargetHighlight"
                        width: parent.width
                        wrapMode: Text.WordWrap
                    }

                    // ★每类构件单独一块展示区，不硬塞进座位卡：
                    //   座位卡（seatW×seatH）在真实对局里只放 身份 + 血条 + 判定（8.2），
                    //   装备区与状态标记各自有独立位置，挤在一起会导致目视验收误判为"重叠"。
                    Flow {
                        width: parent.width
                        spacing: SgsTheme.size("gapXl")

                        // ① 缺图占位：HeroSilhouette 常驻底层 + Image 覆盖（全透明即透出剪影）
                        Item {
                            width: SgsTheme.size("heroW")
                            height: Math.round(width / SgsTheme.ratio.hero)

                            HeroSilhouette {
                                anchors.fill: parent
                                heroName: "曹操"
                                kingdom: 2
                            }
                            Image {
                                anchors.fill: parent
                                cache: false
                                fillMode: Image.PreserveAspectFit
                                source: "image://sgs/hero/caocao@standard"
                            }
                            TurnRing { active: true }
                        }

                        // ② 座位卡：身份 + 血条 + 判定（含合法目标高亮）
                        Item {
                            width: SgsTheme.size("seatW")
                            height: SgsTheme.size("seatH")

                            GiltFrame {
                                anchors.fill: parent

                                Column {
                                    anchors.fill: parent
                                    anchors.margins: SgsTheme.size("gapSm")
                                    spacing: SgsTheme.size("gapXs")

                                    Row {
                                        spacing: SgsTheme.size("gapXs")
                                        RoleBadge { role: 0 }
                                        RoleBadge { role: 2 }
                                        RoleBadge { role: 3 }
                                        RoleBadge { role: 255 }
                                    }
                                    HpBar { maxHp: 4; hp: 3 }
                                    Row {
                                        spacing: SgsTheme.size("gapXs")
                                        JudgeMark { nameCn: "乐不思蜀"; cardType: 1 }
                                        JudgeMark { nameCn: "闪电"; cardType: 1 }
                                    }
                                    StatusMarks { tied: true; trustee: true; fled: false }
                                }
                            }
                            TargetHighlight { highlight: true }
                        }

                        // ③ 装备区五槽（独立展示，武器显「范围 N」）
                        Column {
                            spacing: SgsTheme.size("gapSm")

                            Text {
                                text: "EquipSlotView（5 槽：武/防/−1/+1/宝）"
                                color: SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
                            }
                            EquipSlotView {
                                slots: [
                                    { slotLabel: "武", nameCn: "青龙偃月刀", cardType: 3, range: 3 },
                                    { slotLabel: "防", nameCn: "八卦阵", cardType: 4 },
                                    { slotLabel: "−", nameCn: "赤兔", cardType: 5 },
                                    { slotLabel: "+" },
                                    { slotLabel: "宝" }
                                ]
                            }
                        }

                        // ④ 阶段文字（双层描边：fx.gold 外 / 暗棕内）+ 冲击缩放
                        Column {
                            spacing: SgsTheme.size("gapSm")

                            Text {
                                text: "PhaseGlowLabel（双层描边 + 呼吸 2 次）"
                                color: SgsTheme.color.textDim
                                font.pixelSize: SgsTheme.font.caption
                            }
                            PhaseGlowLabel {
                                text: "出牌阶段"
                                stageId: 3
                                myTurn: true
                            }
                            PhaseGlowLabel {
                                text: "判定阶段"
                                stageId: 1
                                myTurn: false
                            }
                        }
                    }
                }
            }

            // ================= 5. 文字特效（3.7.1 廉价手段白名单）=================
            GiltFrame {
                width: parent.width
                height: fxSection.implicitHeight + SgsTheme.size("gapLg") * 2

                Column {
                    id: fxSection
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")

                    SectionLabel {
                        text: "3.7 FontFx：七种手段全部属性动画（impact / slide / floatUp / wave / flip / glowBreath / overlay），零位图 · 零 Shader · 零 layer FBO"
                        width: parent.width
                        wrapMode: Text.WordWrap
                    }

                    Row {
                        spacing: SgsTheme.size("gapMd")

                        GiltButton { text: "杀 · impact"; primary: true; onClicked: fxImpact.play() }
                        GiltButton { text: "闪 · slide"; primary: false; onClicked: fxSlide.play() }
                        GiltButton { text: "桃 · floatUp"; primary: false; onClicked: fxFloat.play() }
                        GiltButton { text: "丈八 · wave"; primary: false; onClicked: fxWave.play() }
                        GiltButton { text: "判定 · flip"; primary: false; onClicked: fxFlip.play() }
                        GiltButton { text: "技能 · glowBreath"; primary: false; onClicked: fxGlow.play() }
                        GiltButton { text: "无懈 · overlay"; primary: false; onClicked: fxVeil.play() }
                    }

                    // 七个等尺寸舞台，播放时页面不抖动
                    Row {
                        spacing: SgsTheme.size("gapLg")

                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxImpact
                                anchors.centerIn: parent
                                text: "杀"
                                colorScheme: "sha"
                                mode: "impact"
                            }
                        }
                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxSlide
                                anchors.centerIn: parent
                                text: "闪"
                                colorScheme: "shan"
                                mode: "slide"
                            }
                        }
                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxFloat
                                anchors.centerIn: parent
                                text: "+1"
                                colorScheme: "tao"
                                mode: "floatUp"
                            }
                        }
                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxWave
                                anchors.centerIn: parent
                                text: "丈八蛇矛"
                                colorScheme: "gold"
                                mode: "wave"
                            }
                        }
                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxFlip
                                anchors.centerIn: parent
                                text: "判"
                                colorScheme: "judge"
                                mode: "flip"
                            }
                        }
                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxGlow
                                anchors.centerIn: parent
                                text: "武圣"
                                colorScheme: "skill"
                                mode: "glowBreath"
                            }
                        }
                        Item {
                            width: SgsTheme.size("gapXl") * 5
                            height: SgsTheme.size("badgeSize") * 3
                            FontFx {
                                id: fxVeil
                                anchors.centerIn: parent
                                text: "无懈"
                                colorScheme: "wuxie"
                                mode: "overlay"
                                veilScheme: "gold"
                            }
                        }
                    }
                }
            }

            // ================= 6. 信息 =================
            GiltFrame {
                width: parent.width
                height: info.implicitHeight + SgsTheme.size("gapLg") * 2

                Column {
                    id: info
                    width: parent.width
                    spacing: SgsTheme.size("gapSm")

                    SectionLabel { text: "运行期信息（用于验收核对）" }
                    Text {
                        text: "协议占位 / 主题包：" + SgsTheme.themeName
                              + " / revision：" + SgsTheme.themeRevision
                              + " / 缩放因子：" + SgsTheme.scaleFactor.toFixed(2)
                              + " / reduceMotion：" + (SgsTheme.reduceMotion ? "开" : "关")
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                        wrapMode: Text.WordWrap
                        width: parent.width
                    }
                    Text {
                        text: "规则数据：" + (typeof gameDataReady !== "undefined" && gameDataReady ? "已加载" : "缺失（占位显示）")
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }
                    Text {
                        text: "卡牌音频是否命中用户文件：sfx_card_sha = "
                              + (SgsAudio.hasUserAudio("sfx_card_sha") ? "命中" : "未命中（走合成兜底）")
                        color: SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                    }

                    // 3.9.1 / 3.9.4：唯一播放入口的一次可感知反馈（V3-12 的听感入口）
                    Row {
                        spacing: SgsTheme.size("gapMd")

                        GiltButton {
                            text: "播放技能语音"
                            primary: false
                            onClicked: SgsAudio.play("skill_guanyu__wusheng_01", "VOICE")
                        }
                        GiltButton {
                            text: "播放 UI 点击音"
                            primary: false
                            onClicked: SgsAudio.play("sfx_ui_click", "SFX")
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: "字幕：" + (SgsAudio.subtitle.length > 0 ? SgsAudio.subtitle : "（无）")
                            color: SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                        }
                    }
                }
            }
        }
    }

    // 3.8.5 Tooltip：技能 / 卡牌描述共用，越界自动翻转
    SgsTooltip {
        id: tip
        z: 60
        shown: tipSwitch.checked
        anchorItem: tipSwitch
        title: "武圣"
        body: "你可以将一张红色牌当【杀】使用或打出。"
    }

    // 3.8.5 抽屉：展开 240ms；遮罩的 z 分层由调用方给（不覆盖房间列表浮层）
    SgsDrawer {
        id: drawer
        anchors.fill: parent
        z: 50
        opened: drawerSwitch.checked
        onOpenedChanged: drawerSwitch.checked = opened

        Column {
            spacing: SgsTheme.size("gapSm")

            SectionLabel { text: "世界聊天" }
            Text {
                text: "（抽屉内容区 · 第 5 章接入真实聊天）"
                color: SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.body
            }
        }
    }

    // 展厅自检：加载后把七种文字手段各播一次（★只播一次，不做常驻循环）。
    // 目的：`--dump-shot` 能在动画进行中取到 V3-21 的"看得见"证据。
    Timer {
        interval: 250
        running: true
        repeat: false
        onTriggered: {
            fxImpact.play();
            fxSlide.play();
            fxFloat.play();
            fxWave.play();
            fxFlip.play();
            fxGlow.play();
            fxVeil.play();
        }
    }

    SgsScrollBar {
        flickable: flick
        anchors.right: flick.right
        anchors.top: flick.top
        anchors.bottom: flick.bottom
    }
}
