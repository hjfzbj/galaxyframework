// qml/ask/AskPanelBase.qml —— Ask 面板公共骨架（方案书 9.1 / 9.4）
//
// ★职责边界（9.3 红线）：只摆「提示语 + 已选计数 + 内容区」，
//   **不画确定 / 取消 / 结束出牌** —— 三者统一在用户区 PromptStrip（4.5.5 / 8.8.2），
//   否则同一个 Ask 会出现两组按钮（一处禁用一处可用）并违反 8.1.1。
// ★提示语一律经 i18n.js 映射：服务端下发的是英文内部 key（play_phase / guohe…），
//   禁止把 ask.prompt 直接绑到 Text.text（14.6 第 11 条）。
// ★标题行把「提示语 / 已选计数 / 嵌套深度」压成一行：浮层高只有 clamp(0.34·H,160,220)
//   （8.1.1），再单独占一行底栏会把内容区挤到只剩两行牌的高度（实测第三行被裁半个字）。
import QtQuick 2.15
import Sgs.Theme 1.0
import "../controls"
import "../js/i18n.js" as I18n
import "ask_answer.js" as AskAnswer

Item {
    id: root

    // 面板内容默认塞进 content 区（与 GiltFrame 同款 default property 写法）
    default property alias content: holder.data

    property var ask: ({})
    property var sel: ({})
    property var handSel: []
    property var handModel: null
    property bool timedOut: false
    // 面板自定义标题（默认取 i18n 的 prompt 文案）
    property string captionOverride: ""

    readonly property int askType: AskAnswer.typeOf(ask)
    readonly property var panelInfo: AskAnswer.panelFor(root.askType)
    readonly property int nested: AskAnswer.depth(ask)
    readonly property string caption: {
        if (root.captionOverride.length > 0) return root.captionOverride;
        var t = String(I18n.askPrompt(root.ask));
        return t.length > 0 ? t : "请按操作提示";
    }
    readonly property string progress: root.askType >= 0
        ? AskAnswer.progressText(root.ask, root.sel, root.handSel, root.handModel) : ""

    Column {
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapSm")
        spacing: SgsTheme.size("gapXs")

        // ---- 标题行：提示语 | 已选计数 | 嵌套深度徽标（9.3 第 7 条）----
        Item {
            width: parent.width
            height: SgsTheme.font.caption * 1.7

            Text {
                anchors.left: parent.left
                anchors.right: nestText.visible ? nestText.left : statText.left
                anchors.rightMargin: SgsTheme.size("gapSm")
                anchors.verticalCenter: parent.verticalCenter
                text: root.caption
                color: root.timedOut ? SgsTheme.color.textDanger : SgsTheme.color.textMain
                font.pixelSize: SgsTheme.font.title
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            // 9.4：超时说清「系统代答」；否则显示已选 / 上限（9.3 第 6 条的数量校验依据）
            Text {
                id: statText
                anchors.right: nestText.visible ? nestText.left : parent.right
                anchors.rightMargin: SgsTheme.size("gapSm")
                anchors.verticalCenter: parent.verticalCenter
                text: root.timedOut ? "已超时，系统代答" : root.progress
                color: root.timedOut ? SgsTheme.color.textDanger : SgsTheme.color.textDim
                font.pixelSize: SgsTheme.font.caption
            }

            // 9.3 第 7 条：depth>0 是嵌套询问 —— 只渲染**栈顶** Ask 并显式标出层级。
            //   不保留已失效的上层面板：服务端任何时刻只受理栈顶应答，
            //   留着旧面板会诱导玩家操作已经无效的选项。
            Text {
                id: nestText
                visible: root.nested > 0
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: "嵌套 " + root.nested
                color: SgsTheme.color.textGold
                font.pixelSize: SgsTheme.font.caption
            }
        }

        // ---- 内容区（各面板按 9.2 的交互要点自行渲染，超出即滚动）----
        Item {
            id: holder
            width: parent.width
            height: Math.max(0, parent.height - SgsTheme.font.caption * 1.7 - parent.spacing)
            clip: true
        }
    }
}
