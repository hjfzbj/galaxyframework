// qml/ask/AskPanelFactory.qml —— 9.2 面板工厂（F-35）
//
// ★按 currentAsk.type 分派到 9.2 表里的面板，**未登记类型一律落 GenericAskPanel**（F-39）。
//   映射表只有一处（ask_answer.js 的 PANELS），本文件不含 if/switch 分支 ——
//   以前把 type 写在 QML 的 if/else 里，加一个类型就要改页面（14.6 第 1 条红线）。
// ★type=17（选将）不走这里：宿主是整页 HeroPickPage（9.2 第 17 行 / 4.5.8）。
// ★面板只接属性入参、只发信号（14.6 第 13 条）：本工厂负责把宿主的 sel / handSel /
//   handModel 绑给面板，并把面板的点击信号转成宿主的统一回调。
import QtQuick 2.15
import "ask_answer.js" as AskAnswer

Item {
    id: root

    property var ask: ({})
    property var sel: ({})
    property var handSel: []
    property var handModel: null
    property bool timedOut: false

    signal submit(var answer)
    signal toggleIndex(int index)
    signal toggleCard(int optionIndex)
    signal toggleTarget(int seat)
    signal refuse()

    readonly property var panelInfo: AskAnswer.panelFor(AskAnswer.typeOf(root.ask))
    readonly property bool center: root.panelInfo.center
    readonly property string panelFile: root.panelInfo.file

    Loader {
        id: loader
        anchors.fill: parent
        // 只有「在中央浮层渲染」的类型才实例化面板（纯手牌类由 HandArea 承担选择）
        source: root.center ? root.panelFile : ""

        onLoaded: {
            // ★第 9 章 L2 取证：把「type → 实际面板 id/file」打到 stdout。
            //   只读诊断（SGS_DEBUG=1 / --debug），不改业务状态；脚本据此逐型断言，
            //   避免只看截图 MD5 时被时钟/倒计时噪声骗过（假绿）。
            if (typeof sgsDebug !== "undefined" && sgsDebug) {
                console.log("ask.panel type=" + AskAnswer.typeOf(root.ask)
                            + " id=" + root.panelInfo.id
                            + " file=" + root.panelInfo.file);
            }

            item.ask = Qt.binding(function () { return root.ask; });
            item.sel = Qt.binding(function () { return root.sel; });
            item.handSel = Qt.binding(function () { return root.handSel; });
            item.handModel = Qt.binding(function () { return root.handModel; });
            item.timedOut = Qt.binding(function () { return root.timedOut; });

            if (item.submit !== undefined)
                item.submit.connect(function (a) { root.submit(a); });
            if (item.toggleIndex !== undefined)
                item.toggleIndex.connect(function (i) { root.toggleIndex(i); });
            if (item.toggleCard !== undefined)
                item.toggleCard.connect(function (i) { root.toggleCard(i); });
            if (item.toggleTarget !== undefined)
                item.toggleTarget.connect(function (s) { root.toggleTarget(s); });
            if (item.refuse !== undefined)
                item.refuse.connect(function () { root.refuse(); });
        }
    }
}
