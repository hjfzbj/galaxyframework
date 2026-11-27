// qml/controls/GiltIconButton.qml —— 圆形自绘图标按钮（UI 方案书 6.1.1，零位图）
//
// ★右上功能按钮与各页菜单栏的唯一实现：录像 / 公告 / 排行 / 音量 / 设置 / 返回 /
//   搜索 / 聊天 / home / collapse / skin。
//   图标全部用 QtQuick.Shapes 的路径画简单几何，零位图、零 Unicode 假图标、不做假立绘。
// ★四态（3.8.5 / 8.8.1 同一套纪律）：
//   默认双线金边；hover 金边 opacity 0.7→1.0 + 指针形状（120ms 纯属性动画）；
//   按下明度 −8% 且**尺寸与命中区恒定**（不缩图标）；选中 2dp gold.bright 描边
//   + 底部 3dp 朱砂条；键盘焦点金虚线外框。
// ★★2026-11-16 第五轮用户定稿（凌驾 2026-11-13「hover 只上浮不挂气泡」旧规）：
//   ① **删除 hover 上浮**（Translate y:-4dp）——菜单栏贴窗口顶，上浮直接撞顶；
//   ② hover **必须有文字提示（tooltip）**：SgsTooltip 挂到 window.contentItem
//      顶层（z=60），不再挂在按钮自身视觉层（旧版被父级 clip 切掉半截字的根因）；
//      300ms 悬停延迟防扫过闪现；title = text（无障碍名称同源）。
// ★hover 只改视觉层属性，MouseArea 留在 root 上：命中区恒定、不抖 hover。
import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Shapes 1.15
import Sgs.Theme 1.0
import Sgs.Core 1.0
import "../js/audio_map.js" as AudioMap

Item {
    id: root

    property string iconId: ""                 // replay / announce / rank / volume / settings / back
    property string text: ""                   // tooltip / 无障碍名称
    property bool selected: false
    property bool pressed: false               // 外部可驱动；内部与鼠标按下取或
    property bool focused: root.activeFocus    // 键盘焦点（或用 activeFocus）
    // ★统一菜单栏图标按钮尺寸：全站只用 iconBtn 一个令牌（2026-11-22）
    property int size: SgsTheme.size("iconBtn")
    // ★10.5 B1：图标按钮与文字按钮共用同一个语义键表（audio_map.js::uiSfxMap）
    property string sfxKind: "click"

    signal clicked()

    function playSfx() {
        if (!root.enabled) return;
        var a = AudioMap.uiSfx(root.sfxKind);
        if (a) SgsAudio.play(a.id, a.group);
    }

    width: root.size
    height: root.size
    opacity: enabled ? 1.0 : SgsTheme.alpha.disabled
    activeFocusOnTab: true

    readonly property bool hovered: hit.containsMouse
    readonly property bool down: root.pressed || hit.pressed

    // 无障碍：text 同时作为读屏名称与描述
    Accessible.role: Accessible.Button
    Accessible.name: root.text
    Accessible.description: root.text
    Keys.onReturnPressed: if (root.enabled) { root.playSfx(); root.clicked(); }
    Keys.onSpacePressed: if (root.enabled) { root.playSfx(); root.clicked(); }

    // ======================= 视觉层（★#190：hover 禁上浮——菜单栏贴顶会撞） =======================
    Item {
        id: visual
        anchors.fill: parent

        // 暗棕圆底
        Rectangle {
            id: body
            anchors.fill: parent
            radius: width * 0.5
            color: SgsTheme.color.bgPanel
        }

        // 双线金边：外 2dp gold（opacity 0.7→1.0，120ms）+ 内 1dp gold.dim
        Rectangle {
            id: edgeOuter
            anchors.fill: parent
            radius: width * 0.5
            color: "transparent"
            border.width: Math.max(1, Math.round(SgsTheme.dp(2)))
            border.color: SgsTheme.color.gold
            opacity: (root.hovered && root.enabled) ? 1.0 : 0.7
            Behavior on opacity { NumberAnimation { duration: 120 } }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: Math.max(1, Math.round(SgsTheme.dp(2)))
            radius: width * 0.5
            color: "transparent"
            border.width: Math.max(1, Math.round(SgsTheme.size("borderThin")))
            border.color: SgsTheme.color.goldDim
        }

        // 按下：明度 −8%（只叠暗层，不改尺寸 / 命中区）
        Rectangle {
            anchors.fill: body
            radius: body.radius
            color: SgsTheme.color.overlayDark
            opacity: root.down ? 0.08 : 0.0
        }

        // 选中：2dp gold.bright 金描边
        Rectangle {
            visible: root.selected
            anchors.fill: parent
            radius: width * 0.5
            color: "transparent"
            border.width: Math.max(2, Math.round(SgsTheme.dp(2)))
            border.color: SgsTheme.color.goldBright
        }
        // 选中：底部 3dp 朱砂条（收进圆内，不溢出圆形轮廓）
        Rectangle {
            visible: root.selected
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: root.size * 0.16
            width: root.size * 0.46
            height: Math.max(2, Math.round(SgsTheme.dp(3)))
            radius: height * 0.5
            color: SgsTheme.color.cinnabar
        }

        // ======================= 自绘图标（Shape 路径） =======================
        Item {
            id: iconBox
            anchors.centerIn: parent
            width: root.size * 0.58
            height: root.size * 0.58

            // 录像：外圆环 + 播放三角
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "replay"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.4))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.82
                    startY: iconBox.height * 0.50
                    PathAngleArc {
                        centerX: iconBox.width * 0.50
                        centerY: iconBox.height * 0.50
                        radiusX: iconBox.width * 0.32
                        radiusY: iconBox.height * 0.32
                        startAngle: 0
                        sweepAngle: 360
                    }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.44
                    startY: iconBox.height * 0.36
                    PathLine { x: iconBox.width * 0.44; y: iconBox.height * 0.64 }
                    PathLine { x: iconBox.width * 0.70; y: iconBox.height * 0.50 }
                }
            }

            // 公告：卷轴方框 + 三行文字线
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "announce"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.4))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    joinStyle: ShapePath.MiterJoin
                    startX: iconBox.width * 0.26
                    startY: iconBox.height * 0.20
                    PathLine { x: iconBox.width * 0.74; y: iconBox.height * 0.20 }
                    PathLine { x: iconBox.width * 0.74; y: iconBox.height * 0.80 }
                    PathLine { x: iconBox.width * 0.26; y: iconBox.height * 0.80 }
                    PathLine { x: iconBox.width * 0.26; y: iconBox.height * 0.20 }
                }
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.2))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.36
                    startY: iconBox.height * 0.38
                    PathLine { x: iconBox.width * 0.64; y: iconBox.height * 0.38 }
                    PathMove { x: iconBox.width * 0.36; y: iconBox.height * 0.52 }
                    PathLine { x: iconBox.width * 0.64; y: iconBox.height * 0.52 }
                    PathMove { x: iconBox.width * 0.36; y: iconBox.height * 0.66 }
                    PathLine { x: iconBox.width * 0.54; y: iconBox.height * 0.66 }
                }
            }

            // 排行：三根高低不同的名次柱 + 基线
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "rank"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.2))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    startX: iconBox.width * 0.18
                    startY: iconBox.height * 0.80
                    PathLine { x: iconBox.width * 0.82; y: iconBox.height * 0.80 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.24; startY: iconBox.height * 0.80
                    PathLine { x: iconBox.width * 0.24; y: iconBox.height * 0.52 }
                    PathLine { x: iconBox.width * 0.40; y: iconBox.height * 0.52 }
                    PathLine { x: iconBox.width * 0.40; y: iconBox.height * 0.80 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.43; startY: iconBox.height * 0.80
                    PathLine { x: iconBox.width * 0.43; y: iconBox.height * 0.30 }
                    PathLine { x: iconBox.width * 0.59; y: iconBox.height * 0.30 }
                    PathLine { x: iconBox.width * 0.59; y: iconBox.height * 0.80 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.62; startY: iconBox.height * 0.80
                    PathLine { x: iconBox.width * 0.62; y: iconBox.height * 0.42 }
                    PathLine { x: iconBox.width * 0.78; y: iconBox.height * 0.42 }
                    PathLine { x: iconBox.width * 0.78; y: iconBox.height * 0.80 }
                }
            }

            // 音量：喇叭多边形 + 两段声波弧
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "volume"
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.16; startY: iconBox.height * 0.42
                    PathLine { x: iconBox.width * 0.32; y: iconBox.height * 0.42 }
                    PathLine { x: iconBox.width * 0.50; y: iconBox.height * 0.26 }
                    PathLine { x: iconBox.width * 0.50; y: iconBox.height * 0.74 }
                    PathLine { x: iconBox.width * 0.32; y: iconBox.height * 0.58 }
                    PathLine { x: iconBox.width * 0.16; y: iconBox.height * 0.58 }
                }
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.3))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.50
                    startY: iconBox.height * 0.37
                    PathAngleArc {
                        centerX: iconBox.width * 0.50
                        centerY: iconBox.height * 0.50
                        radiusX: iconBox.width * 0.13
                        radiusY: iconBox.height * 0.13
                        startAngle: -90
                        sweepAngle: 180
                    }
                }
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.3))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.50
                    startY: iconBox.height * 0.26
                    PathAngleArc {
                        centerX: iconBox.width * 0.50
                        centerY: iconBox.height * 0.50
                        radiusX: iconBox.width * 0.24
                        radiusY: iconBox.height * 0.24
                        startAngle: -90
                        sweepAngle: 180
                    }
                }
            }

            // 设置：三条滑轨 + 三枚滑钮
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "settings"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.4))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.20; startY: iconBox.height * 0.30
                    PathLine { x: iconBox.width * 0.80; y: iconBox.height * 0.30 }
                    PathMove { x: iconBox.width * 0.20; y: iconBox.height * 0.50 }
                    PathLine { x: iconBox.width * 0.80; y: iconBox.height * 0.50 }
                    PathMove { x: iconBox.width * 0.20; y: iconBox.height * 0.70 }
                    PathLine { x: iconBox.width * 0.80; y: iconBox.height * 0.70 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.44; startY: iconBox.height * 0.30
                    PathAngleArc {
                        centerX: iconBox.width * 0.38; centerY: iconBox.height * 0.30
                        radiusX: iconBox.width * 0.06; radiusY: iconBox.height * 0.06
                        startAngle: 0; sweepAngle: 360
                    }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.68; startY: iconBox.height * 0.50
                    PathAngleArc {
                        centerX: iconBox.width * 0.62; centerY: iconBox.height * 0.50
                        radiusX: iconBox.width * 0.06; radiusY: iconBox.height * 0.06
                        startAngle: 0; sweepAngle: 360
                    }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.51; startY: iconBox.height * 0.70
                    PathAngleArc {
                        centerX: iconBox.width * 0.45; centerY: iconBox.height * 0.70
                        radiusX: iconBox.width * 0.06; radiusY: iconBox.height * 0.06
                        startAngle: 0; sweepAngle: 360
                    }
                }
            }

            // 搜索：放大镜圆环 + 斜柄（2026-11-13 大厅精确查询改图标按钮）
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "search"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.4))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    startX: iconBox.width * 0.64; startY: iconBox.height * 0.64
                    PathAngleArc {
                        centerX: iconBox.width * 0.44
                        centerY: iconBox.height * 0.44
                        radiusX: iconBox.width * 0.24
                        radiusY: iconBox.height * 0.24
                        startAngle: 0
                        sweepAngle: 360
                    }
                }
                ShapePath {
                    strokeWidth: Math.max(2, SgsTheme.dp(2))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.62; startY: iconBox.height * 0.62
                    PathLine { x: iconBox.width * 0.84; y: iconBox.height * 0.84 }
                }
            }

            // 聊天：气泡 + 尾部尖角 + 三个点（世界聊天行业标准图标）
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "chat"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.4))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    joinStyle: ShapePath.MiterJoin
                    startX: iconBox.width * 0.16; startY: iconBox.height * 0.22
                    PathLine { x: iconBox.width * 0.84; y: iconBox.height * 0.22 }
                    PathLine { x: iconBox.width * 0.84; y: iconBox.height * 0.66 }
                    PathLine { x: iconBox.width * 0.40; y: iconBox.height * 0.66 }
                    PathLine { x: iconBox.width * 0.24; y: iconBox.height * 0.84 }
                    PathLine { x: iconBox.width * 0.24; y: iconBox.height * 0.66 }
                    PathLine { x: iconBox.width * 0.16; y: iconBox.height * 0.66 }
                    PathLine { x: iconBox.width * 0.16; y: iconBox.height * 0.22 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.34; startY: iconBox.height * 0.42
                    PathAngleArc { centerX: iconBox.width * 0.36; centerY: iconBox.height * 0.44; radiusX: iconBox.width * 0.035; radiusY: iconBox.height * 0.035; startAngle: 0; sweepAngle: 360 }
                    PathMove { x: iconBox.width * 0.50; y: iconBox.height * 0.42 }
                    PathAngleArc { centerX: iconBox.width * 0.52; centerY: iconBox.height * 0.44; radiusX: iconBox.width * 0.035; radiusY: iconBox.height * 0.035; startAngle: 0; sweepAngle: 360 }
                    PathMove { x: iconBox.width * 0.66; y: iconBox.height * 0.42 }
                    PathAngleArc { centerX: iconBox.width * 0.68; centerY: iconBox.height * 0.44; radiusX: iconBox.width * 0.035; radiusY: iconBox.height * 0.035; startAngle: 0; sweepAngle: 360 }
                }
            }

            // 首页：屋檐 + 墙体（大厅窄标题栏「返回首页」）
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "home"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.4))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    joinStyle: ShapePath.MiterJoin
                    startX: iconBox.width * 0.12; startY: iconBox.height * 0.50
                    PathLine { x: iconBox.width * 0.50; y: iconBox.height * 0.18 }
                    PathLine { x: iconBox.width * 0.88; y: iconBox.height * 0.50 }
                    PathMove { x: iconBox.width * 0.24; y: iconBox.height * 0.44 }
                    PathLine { x: iconBox.width * 0.24; y: iconBox.height * 0.82 }
                    PathLine { x: iconBox.width * 0.76; y: iconBox.height * 0.82 }
                    PathLine { x: iconBox.width * 0.76; y: iconBox.height * 0.44 }
                }
            }

            // 向下箭头：聊天弹窗右上角「收起」
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "collapse"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.6))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    joinStyle: ShapePath.RoundJoin
                    startX: iconBox.width * 0.26; startY: iconBox.height * 0.40
                    PathLine { x: iconBox.width * 0.50; y: iconBox.height * 0.64 }
                    PathLine { x: iconBox.width * 0.74; y: iconBox.height * 0.40 }
                }
            }

            // 返回：细线左向箭头（chevron + 横杆，行业标准 linear arrow-left）
            // ★2026-11-22：由实心粗箭头改为 1.8dp 圆头线性图标，视觉重量与其它线性图标一致
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "back"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.8))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    joinStyle: ShapePath.RoundJoin
                    startX: iconBox.width * 0.66; startY: iconBox.height * 0.26
                    PathLine { x: iconBox.width * 0.40; y: iconBox.height * 0.50 }
                    PathLine { x: iconBox.width * 0.66; y: iconBox.height * 0.74 }
                    PathMove { x: iconBox.width * 0.40; y: iconBox.height * 0.50 }
                    PathLine { x: iconBox.width * 0.84; y: iconBox.height * 0.50 }
                }
            }

            // 皮肤：斜杆画笔 + 笔头（GamePage 菜单栏「皮肤」入口）
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "skin"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.6))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.30; startY: iconBox.height * 0.72
                    PathLine { x: iconBox.width * 0.62; y: iconBox.height * 0.34 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.58; startY: iconBox.height * 0.22
                    PathLine { x: iconBox.width * 0.82; y: iconBox.height * 0.30 }
                    PathLine { x: iconBox.width * 0.68; y: iconBox.height * 0.46 }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.22; startY: iconBox.height * 0.80
                    PathLine { x: iconBox.width * 0.38; y: iconBox.height * 0.62 }
                    PathLine { x: iconBox.width * 0.46; y: iconBox.height * 0.70 }
                    PathLine { x: iconBox.width * 0.30; y: iconBox.height * 0.88 }
                }
            }

            // 刷新：圆弧箭头（公告 / 排行页头「刷新」）
            Shape {
                anchors.fill: iconBox
                visible: root.iconId === "refresh"
                ShapePath {
                    strokeWidth: Math.max(1, SgsTheme.dp(1.6))
                    strokeColor: SgsTheme.color.goldBright
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    startX: iconBox.width * 0.72; startY: iconBox.height * 0.36
                    PathAngleArc {
                        centerX: iconBox.width * 0.50
                        centerY: iconBox.height * 0.50
                        radiusX: iconBox.width * 0.28
                        radiusY: iconBox.height * 0.28
                        startAngle: -30
                        sweepAngle: 280
                    }
                }
                ShapePath {
                    strokeWidth: 0
                    fillColor: SgsTheme.color.goldBright
                    startX: iconBox.width * 0.66; startY: iconBox.height * 0.16
                    PathLine { x: iconBox.width * 0.84; y: iconBox.height * 0.34 }
                    PathLine { x: iconBox.width * 0.62; y: iconBox.height * 0.42 }
                }
            }
        }

        // 键盘焦点：金虚线圆环（Canvas 自绘，零位图；不用 >6 项静态 Repeater）
        Canvas {
            anchors.fill: parent
            anchors.margins: -SgsTheme.dp(8)
            visible: root.focused
            onPaint: {
                var ctx = getContext("2d");
                ctx.clearRect(0, 0, width, height);
                var lw = Math.max(2, Math.round(SgsTheme.dp(2)));
                var rad = root.size * 0.5 + SgsTheme.dp(4);
                ctx.strokeStyle = SgsTheme.color.goldBright;
                ctx.lineWidth = lw;
                ctx.setLineDash([4, 4]);
                ctx.beginPath();
                ctx.arc(width * 0.5, height * 0.5, rad, 0, Math.PI * 2);
                ctx.stroke();
            }
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            onVisibleChanged: if (visible) requestPaint()
        }
    }

    // 命中区固定在 root：hover 只改视觉层属性，命中区恒定
    MouseArea {
        id: hit
        anchors.fill: parent
        hoverEnabled: true
        enabled: root.enabled
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: if (root.enabled) { root.playSfx(); root.clicked(); }
        onContainsMouseChanged: {
            // ★#190：hover 300ms 后才出文字提示（防扫过闪现），离开立即收
            if (containsMouse && root.enabled && root.text.length > 0) {
                tipDelay.restart();
            } else {
                tipDelay.stop();
                tip.shown = false;
            }
        }
    }

    // ======================= hover 文字提示（★#190 第五轮定稿） =======================
    // 挂 window.contentItem 顶层（z=60）：不被按钮组 / 标题栏 clip 裁切
    // （2026-11-13「漏出半截字」的根因就是挂进按钮视觉层被父级 clip）。
    Timer {
        id: tipDelay
        interval: 300
        onTriggered: tip.shown = true
    }
    // ★2026-11-22 修复「提示文字跑到左上角」：
    //   旧写法在对象声明期求值 `root.Window.window`（此时恒为 null），
    //   parent 被绑定成 root.parent；随后 QML 引擎把声明子项自动挂到按钮上并**断开该绑定**，
    //   提示条从此以按钮自身为坐标系 → x/y 被钳到 (0,0)，出现在按钮/窗口左上。
    //   改为：先不设 parent，等窗口就绪后**命令式**挂到 contentItem，并在每次显示前校正。
    function attachOverlay() {
        var w = root.Window.window;
        if (!w) return;
        if (tip.parent !== w.contentItem) tip.parent = w.contentItem;
        // ★重挂父项后几何/坐标系才稳定，等本轮事件处理完再按 contentItem 重算一次
        Qt.callLater(tip.reposition);
    }
    Component.onCompleted: attachOverlay()
    onWindowChanged: attachOverlay()

    // 窗口尺寸变化同样重算（防止缩窗后提示跑到边缘外）
    Connections {
        target: root.Window.window
        ignoreUnknownSignals: true
        function onWidthChanged() { if (tip.shown) tip.reposition() }
        function onHeightChanged() { if (tip.shown) tip.reposition() }
    }

    SgsTooltip {
        id: tip
        anchorItem: root
        title: root.text
        shown: false
        onShownChanged: if (shown) root.attachOverlay()
    }
}
