// qml/controls/SgsTextField.qml —— 自绘输入框（UI 方案书 3.8.5 / 3.8.6 矩阵：输入框 = bg.control）
//
// ★为什么不用 QtQuick.Controls 的 TextField：默认样式会露出系统蓝高亮与灰底方角
//   （3.8.5「无原生 Qt 默认样式外露」）。这里用 Rectangle + TextInput 自绘，
//   只保留输入能力，样式全部走主题令牌。
// ★焦点态用 2dp gold.bright 描边（与 3.8.6「选中行 2dp gold.bright」同一口径）。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    // ★text 直接别名到 TextInput.text：避免 "property string text" + 双向同步
    //   造成的绑定循环告警（编辑器里改字 → 写回 root.text → 再刷新 TextInput）。
    property alias  text: field.text
    property string placeholder: ""
    property bool   echoPassword: false
    property int    maxLength: 64
    property alias  input: field
    property bool   invalid: false
    // ★2026-11-13：Tab 键切换聚焦（行业标准表单）。指向下一个可获得焦点的 Item：
    //   下一个输入框请用 `xxx.input`（TextInput 本体），按钮 / 复选框直接指组件本身。
    //   焦点实际落在内部 TextInput，所以 KeyNavigation 必须挂在 field 上而不是 root 上。
    property Item   tabNext: null

    signal accepted()
    signal edited()

    implicitWidth: SgsTheme.size("gapXl") * 12
    implicitHeight: SgsTheme.font.body * 3

    readonly property bool focused: field.activeFocus
    // ★2026-11-16：补 hover 态（行业标准输入框 hover 提亮描边，指针即反馈）。
    //   用 HoverHandler 而非 MouseArea——后者会吞掉 TextInput 的点击聚焦。
    readonly property bool hovered: hoverProbe.hovered
    HoverHandler { id: hoverProbe }

    Rectangle {
        id: back
        anchors.fill: parent
        color: SgsTheme.color.bgControl
        radius: SgsTheme.radius.sm
        border.width: root.focused || root.invalid
                      ? Math.max(1, Math.round(SgsTheme.size("borderThick")))
                      : Math.max(1, Math.round(SgsTheme.size("borderThin")))
        border.color: root.invalid ? SgsTheme.color.semanticDanger
                    : (root.focused ? SgsTheme.color.goldBright
                    : (root.hovered ? SgsTheme.color.gold : SgsTheme.color.goldDim))
        Behavior on border.color { ColorAnimation { duration: 120 } }
    }

    // hover 微亮层（0.06，不与焦点金亮抢层级）
    Rectangle {
        anchors.fill: back
        radius: back.radius
        color: SgsTheme.color.goldBright
        opacity: (root.hovered && !root.focused && !root.invalid) ? 0.06 : 0.0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }

    TextInput {
        id: field
        anchors.fill: parent
        anchors.leftMargin: SgsTheme.size("gapMd")
        anchors.rightMargin: SgsTheme.size("gapMd")
        verticalAlignment: TextInput.AlignVCenter
        color: SgsTheme.color.textMain
        font.pixelSize: SgsTheme.font.body
        selectByMouse: true
        selectionColor: SgsTheme.color.goldDim
        selectedTextColor: SgsTheme.color.textMain
        echoMode: root.echoPassword ? TextInput.Password : TextInput.Normal
        maximumLength: root.maxLength
        activeFocusOnTab: true
        KeyNavigation.tab: root.tabNext
        onTextChanged: root.edited()
        onAccepted: root.accepted()

        Text {
            anchors.fill: parent
            verticalAlignment: Text.AlignVCenter
            visible: field.text.length === 0
            text: root.placeholder
            color: SgsTheme.color.textDim
            font.pixelSize: SgsTheme.font.body
            elide: Text.ElideRight
        }
    }
}
