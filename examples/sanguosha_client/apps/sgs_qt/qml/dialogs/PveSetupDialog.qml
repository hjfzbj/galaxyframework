// qml/dialogs/PveSetupDialog.qml —— 人机对战设置（UI 方案书 7.1.2，★单机专属）
//
// ★六类控件（7.1.2 表）：
//   对局：人数下拉 / 出牌时长下拉        —— 由 0x1040 的 min/max 与 mode_ui.json 共同约束
//   用将：武将包多选（复选格）            —— 包清单 = 服务端 hero_packs ∩ 本地 pack 标识
//   用牌：卡牌包多选（复选格）            —— 包清单 = 服务端 card_packs ∩ 本地已部署包
//   点将：单选（搜索 + 列表 + 「不指定」）  —— hover 显技能说明（复用 heroInfo/heroSkills）
//   禁将：多选（上限 8）                 —— 禁用后候选池剩余 ≥ 人数，否则禁止保存
//   底部：保存 / 取消
// ★★红线（6.1.0 / 7.1.2）：对话框内**不出现**积分 / 等级 / 准入 / 防作弊 / VIP / AI 难度 /
//   身份配比任何控件。积分任何场次都不暴露给用户修改。
// ★保存落**用户态**（SgsPvePrefs → AppConfigLocation/pve.json），不写源码树、不写安装根；
//   保存后立刻刷新模式卡副标题（AppUi.pveConfigSummary）。
// ★S-16 未部署时：不做假入口——所有选项照常保存到本地、下一局自动生效，
//   并在底部标注「服务端能力未回显时以本地设置为准」。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root
    property var args: ({})

    // ---------------- 编辑副本（保存前不动全局） ----------------
    property int    seatCount: 5
    property int    playTimeSec: 30
    property var    heroPacks: []        // 选中的武将包 id
    property var    cardPacks: []        // 选中的卡牌包 id
    property var    bannedHeroes: []     // 禁将 id（≤ 8）
    property string preferredHero: ""    // 点将 id，"" = 不指定
    property string hoverHeroId: ""      // 7.1.2：点将摘要 hover 显技能 desc 的目标武将
    property string validationError: ""

    // ★#192：点将 / 禁将的武将选择子弹窗（本层叠加，不走 DialogLayer）
    property bool   pickerOpen: false
    property string pickerMode: "pick"

    // ---------------- 数据 ----------------
    property var    catalog: []          // heroCatalog()：id/name/kingdomName/maxHp/lord/pack
    property var    heroPackOptions: []  // [{id,label}]
    property var    cardPackOptions: []  // [{id,label}]
    property string packSource: "local"  // server / local（6.3.1 来源标注）
    property bool   modeInfoArrived: false

    readonly property int seatMin: 3
    readonly property int seatMax: 8
    readonly property int timeMin: 15
    readonly property int timeMax: 90
    readonly property int banLimit: 8
    // 「候选池剩余 ≥ 人数」——禁将校验的判据（7.1.2）
    readonly property int poolLeft: Math.max(0, root.catalog.length - root.bannedHeroes.length)

    // ---------------- 工具 ----------------
    function indexOfStr(arr, id) {
        for (var i = 0; i < arr.length; ++i)
            if (String(arr[i]) === String(id)) return i;
        return -1;
    }
    function containsStr(arr, id) { return root.indexOfStr(arr, id) >= 0; }

    // 切换一个 id 的选中态（返回**新数组**：QML 直接改 var 数组不会触发绑定刷新）
    function withToggled(arr, id) {
        var out = [];
        var had = false;
        for (var i = 0; i < arr.length; ++i) {
            if (String(arr[i]) === String(id)) had = true;
            else out.push(String(arr[i]));
        }
        if (!had) out.push(String(id));
        return out;
    }

    function heroName(id) {
        for (var i = 0; i < root.catalog.length; ++i)
            if (String(root.catalog[i].id) === String(id)) return String(root.catalog[i].name);
        return String(id);
    }

    // 7.1.2：hover 技能说明文本（数据源 heroInfo/heroSkills，与 HeroDetailCard 同源，8.2.5）
    function skillDescText(id) {
        if (!id || String(id).length === 0) return "";
        var skills = gameClient.heroSkills(String(id)) || [];
        if (skills.length === 0) return root.heroName(id) + "：暂无技能数据";
        var parts = [];
        for (var i = 0; i < skills.length; ++i) {
            var s = skills[i] || ({});
            var tag = s.lord === true ? "（主公技）" : (s.locked === true ? "（锁定技）" : "");
            parts.push(String(s.name || "") + tag + "：" + String(s.desc || ""));
        }
        return root.heroName(id) + " —— " + parts.join("；");
    }

    // ★把已保存值收敛到候选列表里：用户态可能是旧版本存下的 40s，而当前选项是
    //   15/30/45/60/75/90 —— 不收敛的话下拉会停在第一项（显示 15 却是 40，实测踩到）。
    function snapTo(items, v) {
        if (!items || items.length === 0) return Number(v);
        var best = Number(items[0]);
        var bestDiff = Math.abs(best - Number(v));
        for (var i = 1; i < items.length; ++i) {
            var d = Math.abs(Number(items[i]) - Number(v));
            if (d < bestDiff) { bestDiff = d; best = Number(items[i]); }
        }
        return best;
    }

    // 包清单：服务端下发的可用包 ∩ 本地实际部署的包（7.1.2 取交集的要求）
    function buildPackOptions(modes) {
        var pve = null;
        var pveId = root.modeIdOfPve();
        for (var i = 0; i < modes.length; ++i)
            if (String(modes[i].mode_id) === pveId) pve = modes[i];
        var cfg = (pve && pve.default_cfg) ? pve.default_cfg : ({});
        var srvHero = cfg.hero_packs ? cfg.hero_packs : [];
        var srvCard = cfg.card_packs ? cfg.card_packs : [];
        var localHero = String(gameClient.heroPackId());
        root.packSource = (srvHero.length > 0 || srvCard.length > 0) ? "server" : "local";

        // —— 武将包 ——（本地只有一个已加载包，必须与它相等才算"已部署"）
        var hp = [];
        for (var j = 0; j < srvHero.length; ++j) {
            var hid = String(srvHero[j]);
            if (localHero.length > 0 && hid !== localHero) continue;
            hp.push({ id: hid, label: AppUi.packLabel(hid) });
        }
        if (hp.length === 0 && localHero.length > 0)
            hp.push({ id: localHero, label: AppUi.packLabel(localHero) });

        // —— 卡牌包 ——（用 cardCountOfPack 探测本地是否真有卡；0 张的包不展示）
        var cp = [];
        var probe = srvCard.length > 0 ? srvCard : ["standard", "standard_ex"];
        for (var k = 0; k < probe.length; ++k) {
            var cid = String(probe[k]);
            if (gameClient.cardCountOfPack(cid) <= 0) continue;
            cp.push({ id: cid, label: AppUi.packLabel(cid) });
        }
        root.heroPackOptions = hp;
        root.cardPackOptions = cp;

        // 已保存的选择做交集；交集为空（首次启动/包被下线）→ 默认全选，保证"至少 1 个"
        root.heroPacks = root.intersectOrAll(root.heroPacks, hp);
        root.cardPacks = root.intersectOrAll(root.cardPacks, cp);
    }

    function intersectOrAll(saved, opts) {
        var ids = [];
        for (var i = 0; i < opts.length; ++i) ids.push(String(opts[i].id));
        var out = [];
        for (var j = 0; j < saved.length; ++j)
            if (root.containsStr(ids, saved[j])) out.push(String(saved[j]));
        if (out.length === 0) out = ids.slice();
        return out;
    }

    // ---------------- 交互 ----------------
    function toggleHeroPack(id) { root.heroPacks = root.withToggled(root.heroPacks, id); }
    function toggleCardPack(id) { root.cardPacks = root.withToggled(root.cardPacks, id); }

    function toggleBan(id) {
        var had = root.containsStr(root.bannedHeroes, id);
        if (!had && root.bannedHeroes.length >= root.banLimit) {
            AppUi.toast("禁将最多 " + root.banLimit + " 名");
            return;
        }
        var next = root.withToggled(root.bannedHeroes, id);
        root.bannedHeroes = next;
        // 点将不能同时被禁：自动清除并明确提示（7.1.2）
        if (had === false && String(root.preferredHero) === String(id)) {
            root.preferredHero = "";
            AppUi.toast("「" + root.heroName(id) + "」已被禁，点将已自动取消");
        }
        root.validationError = "";
    }

    function setPreferred(id) {
        // ★#192：点将交互已迁到 HeroPicker 弹窗，本函数保留为「外部直达设置」的
        //   兼容入口（当前仅受禁将互斥约束），弹窗内的选择走 applyPickerResult。
        if (root.containsStr(root.bannedHeroes, id)) {
            root.preferredHero = "";
            AppUi.toast("该武将在禁将列表中，无法点将");
            return;
        }
        root.preferredHero = (String(root.preferredHero) === String(id)) ? "" : String(id);
        root.validationError = "";
    }

    // ★#192：打开武将选择子弹窗（pick = 单选 / ban = 多选 + 包级全选反选）
    function openPicker(mode) {
        if (!root.exposes(mode === "ban" ? "banHero" : "pickHero")) return;
        root.pickerMode = String(mode);
        root.pickerOpen = true;
    }

    // 弹窗回写：点将 / 禁将互斥由弹窗内保证，这里只做落地与兜底
    function applyPickerResult(result) {
        if (!result) return;
        if (result.banned !== undefined) root.bannedHeroes = result.banned;
        if (result.preferred !== undefined) root.preferredHero = String(result.preferred);
        if (root.preferredHero.length > 0
                && root.containsStr(root.bannedHeroes, root.preferredHero)) {
            root.preferredHero = "";
        }
        root.validationError = "";
        root.pickerOpen = false;
    }

    function validate() {
        if (root.heroPacks.length === 0) { root.validationError = "至少选择 1 个武将包"; return false; }
        if (root.cardPacks.length === 0) { root.validationError = "至少选择 1 个卡牌包"; return false; }
        if (root.bannedHeroes.length > root.banLimit) {
            root.validationError = "禁将最多 " + root.banLimit + " 名"; return false;
        }
        if (root.poolLeft < root.seatCount) {
            root.validationError = "禁将过多：候选池剩余 " + root.poolLeft
                                 + " 名，少于人数 " + root.seatCount + "，请减少禁将";
            return false;
        }
        root.validationError = "";
        return true;
    }

    function save() {
        if (!root.validate()) return;
        var cfg = {
            seatCount: Number(root.seatCount),
            playTimeSec: Number(root.playTimeSec),
            heroPacks: root.heroPacks.slice(),
            cardPacks: root.cardPacks.slice(),
            bannedHeroes: root.bannedHeroes.slice(),
            preferredHero: String(root.preferredHero)
        };
        // ★落用户态；失败必须明说，不能假装保存成功（V7-6 判据）
        if (!SgsPvePrefs.save(cfg)) {
            root.validationError = "保存失败：用户态配置目录不可写（" + SgsPvePrefs.configPath() + "）";
            return;
        }
        AppUi.applyPveConfig(cfg);
        AppUi.pvePrefsLoaded = true;
        AppUi.toast("已保存，下一局生效");
        AppUi.closeDialog();
    }

    onVisibleChanged: if (root.visible) { root.pickerOpen = false; }

    Component.onCompleted: {
        // 初值取「本局生效值」（AppUi 已由首页从用户态灌入）
        // ★人数 / 时长要先收敛到当前选项，否则会"显示 15 实际 40"（控件与数据不一致）
        root.seatCount = root.snapTo(SgsModeUiPolicy.seatOptions(root.modeIdOfPve()),
                                     AppUi.pveSeatCount);
        root.playTimeSec = root.snapTo(SgsModeUiPolicy.timeOptions(root.modeIdOfPve()),
                                       AppUi.pvePlayTimeSec);
        root.heroPacks = (AppUi.pveHeroPacks || []).slice();
        root.cardPacks = (AppUi.pveCardPacks || []).slice();
        root.bannedHeroes = (AppUi.pveBannedHeroes || []).slice();
        root.preferredHero = String(AppUi.pvePreferredHero);
        root.catalog = gameClient.heroCatalog() || [];
        // 先用本地镜像建一份（离线/未登录也能操作），服务端回了再按交集重算
        root.buildPackOptions([]);
        gameClient.getModeInfo();
    }

    Connections {
        target: gameClient
        function onModeInfoReceived(ok, code, list) {
            if (!ok) return;
            root.modeInfoArrived = true;
            root.buildPackOptions(list || []);
        }
    }

    // ================= 面板 =================
    GiltFrame {
        anchors.centerIn: parent
        width: Layout.dialogW(parent.width)
        height: Math.min(title.implicitHeight + body.contentHeight + btnRow.implicitHeight
                         + SgsTheme.size("gapXl") * 2, parent.height * 0.94)
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapMd")
            text: "人机对战设置"
        }

        // ★固定在面板底部：内容再多也不把按钮滚出视野（"控件显示不完整"的根因修复）
        Row {
            id: btnRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapLg")
            GiltButton { text: "保存"; onClicked: root.save() }
            GiltButton { text: "取消"; primary: false; onClicked: AppUi.closeDialog() }
        }

        // ★内容超高的对话框一律内部滚动：1024×640 下六类控件放不进一屏（不滚动就会被
        //   窗口裁掉按钮，这正是上一轮「弹窗被屏幕截断」的同类缺陷）。
        Flickable {
            id: body
            anchors.top: title.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: btnRow.top
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.bottomMargin: SgsTheme.size("gapSm")
            contentHeight: col.implicitHeight + SgsTheme.size("gapMd")
            clip: true
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: col
                x: SgsTheme.size("gapLg")
                y: SgsTheme.size("gapSm")
                width: body.width - SgsTheme.size("gapLg") * 2 - SgsTheme.size("scrollBarW")
                spacing: SgsTheme.size("gapMd")

                // ---------------- 对局 ----------------
                SectionLabel {
                    text: "对局"; font.pixelSize: SgsTheme.font.card
                    visible: root.exposes("seatCount") || root.exposes("playTimeSec")
                }

                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    visible: root.exposes("seatCount")
                    Text {
                        id: seatLabel
                        anchors.verticalCenter: parent.verticalCenter
                        text: "人数"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    SgsComboBox {
                        id: cbSeat
                        // ★宽度按标签实际宽度扣减：写死 60dp 时"出牌时长"四个字会压到下拉框上
                        width: parent.width - seatLabel.width - parent.spacing
                        items: SgsModeUiPolicy.seatOptions(root.modeIdOfPve())
                        currentIndex: Math.max(0, root.indexOfStr(items, root.seatCount))
                        onActivated: root.seatCount = Number(items[Math.max(0, currentIndex)])
                    }
                }
                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    visible: root.exposes("playTimeSec")
                    Text {
                        id: timeLabel
                        anchors.verticalCenter: parent.verticalCenter
                        text: "出牌时长"
                        color: SgsTheme.color.textMain
                        font.pixelSize: SgsTheme.font.caption
                    }
                    SgsComboBox {
                        id: cbTime
                        width: parent.width - timeLabel.width - parent.spacing
                        items: SgsModeUiPolicy.timeOptions(root.modeIdOfPve())
                        currentIndex: Math.max(0, root.indexOfStr(items, root.playTimeSec))
                        onActivated: root.playTimeSec = Number(items[Math.max(0, currentIndex)])
                    }
                }

                // ---------------- 用将 ----------------
                SectionLabel {
                    text: "用将"; font.pixelSize: SgsTheme.font.card
                    visible: root.exposes("heroPacks")
                }
                Flow {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    visible: root.exposes("heroPacks")
                    Repeater {
                        model: root.heroPackOptions
                        delegate: SgsCheckBox {
                            text: String(modelData.label)
                            checked: root.containsStr(root.heroPacks, modelData.id)
                            onToggled: root.toggleHeroPack(modelData.id)
                        }
                    }
                }

                // ---------------- 用牌 ----------------
                SectionLabel {
                    text: "用牌"; font.pixelSize: SgsTheme.font.card
                    visible: root.exposes("cardPacks")
                }
                Flow {
                    width: parent.width
                    spacing: SgsTheme.size("gapMd")
                    visible: root.exposes("cardPacks")
                    Repeater {
                        model: root.cardPackOptions
                        delegate: SgsCheckBox {
                            text: String(modelData.label)
                            checked: root.containsStr(root.cardPacks, modelData.id)
                            onToggled: root.toggleCardPack(modelData.id)
                        }
                    }
                }

                // ---------------- 点将（★#192：按钮 → 武将选择弹窗） ----------------
                SectionLabel {
                    text: "点将"; font.pixelSize: SgsTheme.font.card
                    visible: root.exposes("pickHero")
                }
                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapSm")
                    visible: root.exposes("pickHero")

                    Item {
                        id: pickSummaryBox
                        width: parent.width - pickBtn.width - parent.spacing
                        height: pickSummary.implicitHeight

                        Text {
                            id: pickSummary
                            width: parent.width
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.preferredHero.length > 0
                                  ? "已点将：" + root.heroName(root.preferredHero)
                                  : "点将：不指定（随机候选）"
                            color: root.preferredHero.length > 0 ? SgsTheme.color.textGold
                                                                  : SgsTheme.color.textDim
                            font.pixelSize: SgsTheme.font.caption
                            elide: Text.ElideRight
                        }
                        // 7.1.2：摘要行 hover 显中文技能 desc（heroInfo/heroSkills 同源，8.2.5）
                        MouseArea {
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: root.preferredHero.length > 0
                            cursorShape: Qt.PointingHandCursor
                            onEntered: root.hoverHeroId = String(root.preferredHero)
                            onExited: if (root.hoverHeroId === String(root.preferredHero))
                                          root.hoverHeroId = ""
                        }
                    }
                    GiltButton {
                        id: pickBtn
                        text: root.preferredHero.length > 0 ? "更换" : "选择武将"
                        primary: false
                        pixelSize: SgsTheme.font.caption
                        onClicked: root.openPicker("pick")
                    }
                }

                // ---------------- 7.1.2：hover 技能说明（点将摘要 / 候选悬停详情） ----------------
                // 复用 heroInfo/heroSkills 数据源（G-12，与 HeroDetailCard 同源）；
                // 文字行数不定高，随内容自增，零新增弹层、零位图。
                Text {
                    width: parent.width
                    visible: root.exposes("pickHero") && root.hoverHeroId.length > 0
                    wrapMode: Text.WordWrap
                    text: root.skillDescText(root.hoverHeroId)
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                    lineHeight: 1.3
                }

                // ---------------- 禁将（★#192：按钮 → 多选弹窗，包级全选/反选） ----------------
                SectionLabel {
                    text: "禁将"; font.pixelSize: SgsTheme.font.card
                    visible: root.exposes("banHero")
                }
                Row {
                    width: parent.width
                    spacing: SgsTheme.size("gapSm")
                    visible: root.exposes("banHero")

                    Text {
                        id: banSummary
                        width: parent.width - banBtn.width - parent.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.bannedHeroes.length > 0
                              ? ("已禁 " + root.bannedHeroes.length + " / " + root.banLimit + " 名")
                              : "禁将：未禁用"
                        color: root.bannedHeroes.length > 0 ? SgsTheme.color.textMain
                                                            : SgsTheme.color.textDim
                        font.pixelSize: SgsTheme.font.caption
                        elide: Text.ElideRight
                        wrapMode: Text.NoWrap
                    }
                    GiltButton {
                        id: banBtn
                        text: root.bannedHeroes.length > 0 ? "调整禁将" : "选择禁将"
                        primary: false
                        pixelSize: SgsTheme.font.caption
                        onClicked: root.openPicker("ban")
                    }
                }
                // 已禁 chip 行：点一下即移除（避免"禁了却找不到在哪取消"）
                Flow {
                    width: parent.width
                    spacing: SgsTheme.size("gapSm")
                    visible: root.exposes("banHero") && root.bannedHeroes.length > 0
                    Repeater {
                        model: root.bannedHeroes
                        delegate: Rectangle {
                            width: banChipText.implicitWidth + SgsTheme.size("gapMd") * 2
                            height: SgsTheme.font.body * 1.7
                            radius: SgsTheme.radius.sm
                            color: SgsTheme.color.bgControl
                            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
                            border.color: SgsTheme.color.goldDim
                            Text {
                                id: banChipText
                                anchors.centerIn: parent
                                text: root.heroName(modelData) + "  ✕"
                                color: SgsTheme.color.textMain
                                font.pixelSize: SgsTheme.font.caption
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.toggleBan(modelData)
                            }
                        }
                    }
                }
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    visible: root.exposes("banHero")
                    text: "已禁 " + root.bannedHeroes.length + " / " + root.banLimit
                          + " · 候选池剩余 " + root.poolLeft + " 名（需 ≥ 人数 " + root.seatCount + "）"
                    color: root.poolLeft < root.seatCount ? SgsTheme.color.textDanger
                                                          : SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }

                // ---------------- 校验 / 来源提示 ----------------
                Text {
                    width: parent.width
                    visible: root.validationError.length > 0
                    wrapMode: Text.WordWrap
                    text: root.validationError
                    color: SgsTheme.color.textDanger
                    font.pixelSize: SgsTheme.font.caption
                    font.bold: true
                }
                Text {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: root.packSource === "server"
                          ? "包清单来源：服务器 0x1040 下发（已与本地部署取交集）"
                          : "包清单来源：本地镜像（服务端未下发 0x1040 包清单，按 6.3.1 降级）"
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                }

                // ★底部按钮**不在这里**：它固定在面板底部（不随内容滚动），
                //   否则 1024×640 下要滚到底才能点「保存」（V7-2 明确要求无截断）。
            }
        }

        // ★滚动条必须放在 Flickable **之外**：Flickable 的直接子项会被 reparent 到
        //   contentItem，锚 parent.top/bottom 会得到"内容全高"并随内容滚走（实测不可见）。
        SgsScrollBar {
            flickable: body
            vertical: true
            anchors.right: body.right
            anchors.top: body.top
            anchors.bottom: body.bottom
            // ★必须留在面板**内侧**：负 margin 会被 GiltFrame.clipContent 裁掉（实测不可见）
            anchors.rightMargin: SgsTheme.size("gapXs")
        }
    }

    // ★#192：武将选择子弹窗（点将 / 禁将）。叠在本对话框之上、同为模态；
    //   不进 DialogLayer —— 因为 DialogLayer 同一时刻只挂一个 dialogId，而这里
    //   需要「设置弹窗 + 武将弹窗」两层共存，用户取消后回到原设置界面且编辑副本不丢。
    HeroPicker {
        anchors.fill: parent
        visible: root.pickerOpen
        args: ({
            mode: root.pickerMode,
            catalog: root.catalog,
            heroPacks: root.heroPacks,
            preferred: root.preferredHero,
            selected: root.bannedHeroes,
            banLimit: root.banLimit,
            seatCount: root.seatCount
        })
        onAccepted: function (result) { root.applyPickerResult(result); }
        onCancelled: root.pickerOpen = false
    }

    // 7.1.2：本对话框只服务人机对战；模式 id 由白名单推导（第 13 章 EXP-08：
    //   结构性判据 = 非 placeholder 且未暴露 roomName），QML 不再写死 mode_id。
    function modeIdOfPve() { return SgsModeUiPolicy.defaultPveModeId(); }
    // 6.1.0：白名单机制唯一入口（与 CreateRoomDialog 同款），禁止堆 mode_id 分支。
    // PVE 六类控件逐项按 exposed 显隐——部署侧从白名单裁掉哪键，这里就少哪块。
    function exposes(key) { return SgsModeUiPolicy.exposes(root.modeIdOfPve(), key); }
}
