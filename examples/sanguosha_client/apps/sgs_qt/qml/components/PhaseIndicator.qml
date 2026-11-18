// qml/components/PhaseIndicator.qml —— 六段阶段指示（UI 方案书 3.2 F-30，零位图）
// 6 段进度条（准备/判定/摸牌/出牌/弃牌/结束），当前段高亮；SKIPPED=255 显示"跳过"。
import QtQuick 2.15
import Sgs.Theme 1.0

Item {
    id: root

    property int phaseId: -1          // sgs::Phase
    property int pixelSize: SgsTheme.font.caption
    property real segmentWidth: SgsTheme.size("gapLg")
    property real segmentHeight: Math.max(2, Math.round(SgsTheme.size("borderThick")))

    implicitWidth: row.implicitWidth + (skipped.visible ? SgsTheme.size("gapSm") + skipped.implicitWidth : 0)
    implicitHeight: Math.max(segmentHeight, label.implicitHeight)

    readonly property color phaseColor: {
        switch (phaseId) {
            case 0: return SgsTheme.color.phasePrepare;
            case 1: return SgsTheme.color.phaseJudge;
            case 2: return SgsTheme.color.phaseDraw;
            case 3: return SgsTheme.color.phasePlay;
            case 4: return SgsTheme.color.phaseDiscard;
            case 5: return SgsTheme.color.phaseEnd;
            default: return SgsTheme.color.goldDim;
        }
    }

    Row {
        id: row
        spacing: SgsTheme.size("gapXs")

        Repeater {
            model: SgsIcons.phaseCount

            Rectangle {
                width: root.segmentWidth
                height: root.segmentHeight
                radius: SgsTheme.radius.sm
                color: index === root.phaseId ? root.phaseColor : SgsTheme.color.goldDim
                opacity: index === root.phaseId ? 1.0 : 0.5
            }
        }

        Text {
            id: label
            anchors.verticalCenter: parent.verticalCenter
            visible: root.phaseId >= 0 && root.phaseId !== 255
            text: SgsIcons.phaseName(root.phaseId)
            // ★文字用主文字色：阶段色（phase.*）是**条**的语义色，直接当小字色只有
            //   2.0–3.0 对比度（朱红/深青在暗棕底上糊成一片），不适合承载文字。
            color: SgsTheme.color.textMain
            font.pixelSize: root.pixelSize
        }

        Text {
            id: skipped
            anchors.verticalCenter: parent.verticalCenter
            visible: root.phaseId === 255
            text: SgsIcons.phaseName(255)
            color: SgsTheme.color.textDim
            font.pixelSize: root.pixelSize
        }
    }
}
