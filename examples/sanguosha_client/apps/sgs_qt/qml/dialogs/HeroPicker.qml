// qml/dialogs/HeroPicker.qml —— 武将选择弹窗（UI 方案书 7.1.2 点将/禁将，★#192 2026-11-16）
//
// ★用户定稿（五轮）：点将 / 禁将不再把全部武将铺在设置页里上下滚动 + 搜索，
//   而是**先弹武将选择对话框**：
//     · 左列 = 包名竖排 tab（按武将所属包分组）；
//     · 右列 = 该包的武将列表（可滚动、可搜索，搜索跨包）；
//     · 点将 = 单选（点行选中、再点取消）→ 「确定」回写；
//     · 禁将 = 多选（逐行勾选）+ **包级「全选 / 反选」** → 「确定」回写。
//
// ★本组件由 PveSetupDialog 以实例方式叠加（不进 DialogLayer）：
//   两个弹层可同时存在，编辑副本直接回写宿主属性，零新增全局状态。
//   回传走 accepted(result) / cancelled() 两个信号，宿主决定如何落地。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../controls"
import "../js/layout.js" as Layout

Item {
    id: root

    // { mode: "pick"|"ban", catalog: [], heroPacks: [], preferred: "",
    //   selected: [], banLimit: 8, seatCount: 5 }
    property var args: ({})

    // ★形态来源优先级：args.mode（真实调用）→ startupPickerMode（`--picker-mode`
    //   诊断开关，main.cpp 注入）→ 默认「点将」。typeof 守卫避免未注入时 ReferenceError。
    readonly property string mode: {
        var m = (root.args.mode !== undefined && String(root.args.mode).length > 0)
                ? String(root.args.mode)
                : (typeof startupPickerMode !== "undefined" ? String(startupPickerMode) : "");
        return m === "ban" ? "ban" : "pick";
    }
    readonly property bool isBan: root.mode === "ban"

    property var    catalog: []          // heroCatalog()：id/name/kingdomName/maxHp/lord/pack
    property var    activePacks: []      // 参与分组的包 id（来自设置页「用将」选择）
    property string preferred: ""        // pick 模式：当前选中 id
    property var    selected: []         // ban 模式：已勾选 id（编辑副本）
    property int    banLimit: 8
    property int    seatCount: 5
    property string query: ""
    property int    activePackIndex: 0
    property string hoverHeroId: ""

    readonly property int poolLeft: Math.max(0, root.catalog.length - root.selected.length)

    // ---------------------------------------------------------------- 分组 / 过滤
    function containsStr(arr, id) {
        if (!arr) return false;
        for (var i = 0; i < arr.length; ++i)
            if (String(arr[i]) === String(id)) return true;
        return false;
    }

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

    // ★按包分组：以 heroPackId 为分组键，包顺序按 catalog 首现顺序。
    //   activePacks 为空时展示全部包（离线/未选包也不至于空列表）。
    function buildGroups() {
        var order = [];
        var bucket = {};
        for (var i = 0; i < root.catalog.length; ++i) {
            var h = root.catalog[i] || ({});
            var p = String(h.pack !== undefined ? h.pack : "");
            if (root.activePacks.length > 0 && !root.containsStr(root.activePacks, p)) continue;
            if (bucket[p] === undefined) { bucket[p] = []; order.push(p); }
            bucket[p].push(h);
        }
        var out = [];
        for (var j = 0; j < order.length; ++j)
            out.push({ id: order[j], label: AppUi.packLabel(order[j]),
                       heroes: bucket[order[j]] });
        return out;
    }

    readonly property var groups: root.buildGroups()
    readonly property var curGroup: (root.activePackIndex >= 0
                                     && root.activePackIndex < root.groups.length)
                                    ? root.groups[root.activePackIndex] : null

    // 搜索非空 → 跨包过滤；否则只列当前包
    function visibleHeroes() {
        var key = String(root.query).replace(/\s+/g, "").toLowerCase();
        var src = (key.length > 0)
                  ? root.allHeroesFiltered(key)
                  : (root.curGroup ? root.curGroup.heroes : []);
        return src;
    }

    function allHeroesFiltered(key) {
        var out = [];
        for (var i = 0; i < root.catalog.length; ++i) {
            var h = root.catalog[i] || ({});
            var p = String(h.pack !== undefined ? h.pack : "");
            if (root.activePacks.length > 0 && !root.containsStr(root.activePacks, p)) continue;
            if (String(h.name).toLowerCase().indexOf(key) >= 0
                || String(h.id).toLowerCase().indexOf(key) >= 0
                || String(h.kingdomName).indexOf(key) >= 0) out.push(h);
        }
        return out;
    }

    readonly property var heroList: root.visibleHeroes()

    // 列表主体高度：整数行、有 hover 说明时再多留 3 行；与框高共用同一值避免循环依赖
    readonly property real bodyH: Math.max(
        SgsTheme.font.body * 8,
        Math.min(SgsTheme.font.body * 14,
                 root.heroList.length * SgsTheme.font.body * 1.9
                 + (root.hoverHeroId.length > 0 ? SgsTheme.font.body * 3 : 0)))

    function heroName(id) {
        for (var i = 0; i < root.catalog.length; ++i)
            if (String(root.catalog[i].id) === String(id)) return String(root.catalog[i].name);
        return String(id);
    }

    // 7.1.2：hover 技能说明（heroInfo/heroSkills 同源，8.2.5）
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

    // ---------------------------------------------------------------- 交互
    function pickRow(id) {
        if (root.isBan) return root.toggleBan(id);
        root.preferred = (String(root.preferred) === String(id)) ? "" : String(id);
    }

    function toggleBan(id) {
        var had = root.containsStr(root.selected, id);
        if (!had && root.selected.length >= root.banLimit) {
            AppUi.toast("禁将最多 " + root.banLimit + " 名");
            return;
        }
        root.selected = root.withToggled(root.selected, id);
    }

    // 包级全选：把当前包尚未勾选的武将补进去（受 banLimit 约束）
    function selectAllInPack() {
        if (!root.curGroup) return;
        var next = root.selected.slice();
        for (var i = 0; i < root.curGroup.heroes.length; ++i) {
            var id = String(root.curGroup.heroes[i].id);
            if (root.containsStr(next, id)) continue;
            if (next.length >= root.banLimit) { AppUi.toast("禁将最多 " + root.banLimit + " 名"); break; }
            next.push(id);
        }
        root.selected = next;
    }

    // 包级反选：当前包内已勾选的取消、未勾选的勾上（同样受 banLimit 约束）
    function invertPack() {
        if (!root.curGroup) return;
        var ids = [];
        for (var i = 0; i < root.curGroup.heroes.length; ++i)
            ids.push(String(root.curGroup.heroes[i].id));
        var outside = [];
        for (var j = 0; j < root.selected.length; ++j)
            if (!root.containsStr(ids, root.selected[j])) outside.push(String(root.selected[j]));
        var next = outside.slice();
        for (var k = 0; k < ids.length; ++k) {
            var inPack = root.containsStr(root.selected, ids[k]);
            if (inPack) continue;                       // 反选：原本选中的 → 取消（不加）
            if (next.length >= root.banLimit) { AppUi.toast("禁将最多 " + root.banLimit + " 名"); break; }
            next.push(ids[k]);
        }
        root.selected = next;
    }

    function confirm() {
        if (root.isBan && root.selected.length > root.banLimit) {
            AppUi.toast("禁将最多 " + root.banLimit + " 名");
            return;
        }
        if (root.isBan && (root.catalog.length - root.selected.length) < root.seatCount) {
            AppUi.toast("禁将过多：候选池剩余 " + Math.max(0, root.catalog.length - root.selected.length)
                        + " 名，少于人数 " + root.seatCount);
            return;
        }
        var result = { preferred: String(root.preferred), banned: root.selected.slice() };
        root.accepted(result);
    }

    signal accepted(var result)
    signal cancelled()

    // ★本组件以「常驻实例 + visible 切换」方式复用：args 每次打开都会换一份，
    //   所以初始化必须能被重复调用（Component.onCompleted 只会跑一次）。
    function loadArgs() {
        // ★args 缺 catalog 时回落 gameClient.heroCatalog()：既方便 `--page` 直接取证，
        //   也让「独立调用本弹窗」的场景永远有真实数据（不编造、不空列表）。
        root.catalog = (root.args.catalog && root.args.catalog.length > 0)
                       ? root.args.catalog : (gameClient.heroCatalog() || []);
        root.activePacks = root.args.heroPacks ? root.args.heroPacks.slice() : [];
        root.preferred = String(root.args.preferred !== undefined ? root.args.preferred : "");
        root.selected = root.args.selected ? root.args.selected.slice() : [];
        root.banLimit = Number(root.args.banLimit !== undefined ? root.args.banLimit : 8);
        root.seatCount = Number(root.args.seatCount !== undefined ? root.args.seatCount : 5);
        root.query = "";
        root.hoverHeroId = "";
        root.activePackIndex = 0;
        // ★诊断取证（仅 --page + --picker-mode ban，真实调用 args.mode 一定有值）：
        //   预置 3 名已禁，让「勾选行 + 已禁 N/8 + 全选/反选按钮」的形态可截图复核。
        //   ★必须整体赋值而非 push：var 属性原地改不 emit 变更，底部计数会停在 0。
        if (root.isBan && root.selected.length === 0 && root.args.mode === undefined
                && root.catalog.length > 0) {
            var preset = [];
            for (var k = 0; k < Math.min(3, root.catalog.length); ++k)
                preset.push(String(root.catalog[k].id));
            root.selected = preset;
        }
        // pick 模式预置：已点将的武将在其所属包里，切到那一页方便确认
        if (!root.isBan && root.preferred.length > 0) {
            for (var i = 0; i < root.groups.length; ++i) {
                var hs = root.groups[i].heroes;
                var hit = false;
                for (var j = 0; j < hs.length; ++j)
                    if (String(hs[j].id) === root.preferred) { hit = true; break; }
                if (hit) { root.activePackIndex = i; break; }
            }
        }
    }

    Component.onCompleted: root.loadArgs()
    onArgsChanged: root.loadArgs()
    onVisibleChanged: if (root.visible) root.loadArgs()

    // ================= 面板 =================
    // ★遮罩：本层叠在设置弹窗之上，压暗一点提示"当前操作在子弹窗里"，
    //   但**不吃**遮罩外的点击（用户必须显式「取消」才能回去，避免误丢选择）。
    Rectangle {
        anchors.fill: parent
        color: SgsTheme.color.overlayMask
        opacity: SgsTheme.alpha.overlayMask * 0.6
    }

    GiltFrame {
        anchors.centerIn: parent
        // ★比设置弹窗略窄：视觉上明确是"子弹窗"，且 1024×640 下两侧仍留边距
        width: Math.min(Layout.dialogW(parent.width), parent.width - SgsTheme.size("gapXl") * 2)
        height: Math.min(title.implicitHeight + headRow.implicitHeight + root.bodyH
                         + btnRow.implicitHeight + SgsTheme.size("gapLg") * 4,
                         parent.height * 0.92)
        clipContent: true

        PlaqueTitle {
            id: title
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: SgsTheme.size("gapMd")
            text: root.isBan ? "禁将" : "点将"
        }

        // 搜索行 + 包级批量操作（仅禁将）
        Row {
            id: headRow
            anchors.top: title.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            spacing: SgsTheme.size("gapSm")

            SgsTextField {
                id: search
                width: parent.width - (root.isBan ? (selAllBtn.width + invBtn.width
                                                     + parent.spacing * 2) : 0)
                height: SgsTheme.font.body * 2.4
                placeholder: root.isBan ? "搜索要禁用的武将（跨包）" : "搜索武将 / 势力（跨包）"
                onTextChanged: root.query = text
            }
            GiltButton {
                id: selAllBtn
                visible: root.isBan
                text: "全选本包"
                primary: false
                pixelSize: SgsTheme.font.caption
                onClicked: root.selectAllInPack()
            }
            GiltButton {
                id: invBtn
                visible: root.isBan
                text: "反选"
                primary: false
                pixelSize: SgsTheme.font.caption
                onClicked: root.invertPack()
            }
        }

        // 主体：左 = 包名竖排 tab，右 = 武将列表（+ hover 技能说明）
        Item {
            id: body
            anchors.top: headRow.bottom
            anchors.topMargin: SgsTheme.size("gapSm")
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: SgsTheme.size("gapLg")
            anchors.rightMargin: SgsTheme.size("gapLg")
            height: Math.max(SgsTheme.font.body * 8, root.bodyH)

            SgsTabRail {
                id: packRail
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: SgsTheme.size("gapXl") * 6
                items: {
                    var arr = [];
                    for (var i = 0; i < root.groups.length; ++i)
                        arr.push({ id: String(root.groups[i].id), label: String(root.groups[i].label) });
                    return arr;
                }
                currentId: (root.curGroup ? String(root.curGroup.id) : "")
                onActivated: {
                    for (var i = 0; i < root.groups.length; ++i)
                        if (String(root.groups[i].id) === String(tabId)) { root.activePackIndex = i; break; }
                    root.query = "";
                }
            }

            Item {
                id: rightPane
                anchors.left: packRail.right
                anchors.leftMargin: SgsTheme.size("gapMd")
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom

                ListView {
                    id: heroView
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: tipText.visible ? tipText.top : parent.bottom
                    anchors.bottomMargin: tipText.visible ? SgsTheme.size("gapSm") : 0
                    clip: true
                    model: root.heroList
                    boundsBehavior: Flickable.StopAtBounds
                    delegate: Rectangle {
                        id: rowItem
                        readonly property bool picked: root.isBan
                            ? root.containsStr(root.selected, String(modelData.id))
                            : (String(root.preferred) === String(modelData.id))
                        width: heroView.width - SgsTheme.size("scrollBarW")
                        height: SgsTheme.font.body * 1.9
                        color: rowItem.picked ? SgsTheme.color.bgControl : "transparent"

                        // 选中态左侧金条（与设置页原列表同款）
                        Rectangle {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: SgsTheme.size("gapXs")
                            height: parent.height * 0.6
                            color: SgsTheme.color.gold
                            visible: rowItem.picked
                        }
                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: SgsTheme.size("gapMd")
                            anchors.right: parent.right
                            anchors.rightMargin: SgsTheme.size("gapMd")
                            anchors.verticalCenter: parent.verticalCenter
                            text: (root.isBan ? (rowItem.picked ? "☑ " : "☐ ") : "")
                                  + String(modelData.name) + " · " + String(modelData.kingdomName)
                                  + " · " + String(modelData.maxHp) + " 血"
                                  + (modelData.lord === true ? " · 主公技" : "")
                            color: rowItem.picked ? SgsTheme.color.textGold : SgsTheme.color.textMain
                            font.pixelSize: SgsTheme.font.caption
                            elide: Text.ElideRight
                        }
                        MouseArea {
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.pickRow(String(modelData.id))
                            onEntered: root.hoverHeroId = String(modelData.id)
                            onExited: if (root.hoverHeroId === String(modelData.id))
                                          root.hoverHeroId = ""
                        }
                    }
                    SgsScrollBar {
                        flickable: heroView
                        vertical: true
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                    }
                }

                Text {
                    id: tipText
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    visible: root.hoverHeroId.length > 0
                    wrapMode: Text.WordWrap
                    maximumLineCount: 3
                    elide: Text.ElideRight
                    text: root.skillDescText(root.hoverHeroId)
                    color: SgsTheme.color.textDim
                    font.pixelSize: SgsTheme.font.caption
                    lineHeight: 1.25
                }
            }
        }

        // 底部：状态摘要（独立一行，窄视口自动省略）+ 确定/取消
        // ★必须两行：1024×640 下「状态文字 + 两枚按钮」同行会超出框宽，
        //   被 GiltFrame.clipContent 从两端裁掉（实测「已禁 3 / 8」左半与「取消」的「消」消失）。
        Column {
            id: btnRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: SgsTheme.size("gapMd")
            spacing: SgsTheme.size("gapSm")

            Text {
                width: Math.min(implicitWidth,
                                parent.parent.width - SgsTheme.size("gapLg") * 2)
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: root.isBan
                      ? ("已禁 " + root.selected.length + " / " + root.banLimit
                         + " · 候选池剩余 " + root.poolLeft + " 名（需 ≥ 人数 " + root.seatCount + "）")
                      : (root.preferred.length > 0
                         ? ("已点将：" + root.heroName(root.preferred))
                         : "点将：不指定（随机候选）")
                color: (root.isBan && root.poolLeft < root.seatCount)
                       ? SgsTheme.color.textDanger
                       : (root.preferred.length > 0 || (root.isBan && root.selected.length > 0)
                          ? SgsTheme.color.textGold : SgsTheme.color.textDim)
                font.pixelSize: SgsTheme.font.caption
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: SgsTheme.size("gapLg")
                GiltButton { text: "确定"; onClicked: root.confirm() }
                GiltButton { text: "取消"; primary: false; onClicked: root.cancelled() }
            }
        }
    }
}
