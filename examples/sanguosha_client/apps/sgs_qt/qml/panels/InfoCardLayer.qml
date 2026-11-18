// qml/panels/InfoCardLayer.qml —— 资料浮层层（UI 方案书 4.5.5 层级表 z=25）
//
// ★HeroDetailCard / PlayerInfoCard 归本层：**非模态**资料浮层，
//   与 z=50 的模态对话框（DialogLayer）严格分开：
//   ① 不压暗全屏、不吞其它区域鼠标（"不拦截其它座位的 hover 切换"）；
//   ② 仅在触发时出现，点卡外或 ESC 关闭（4.5.4 / 8.2.5 浮层纪律）；
//   ③ 浮层内部 Flickable 吃滚动。
// ★第 8 章 8.2.5 已填充 HeroDetailCard（hover 武将详情）与 PlayerInfoCard 同层并存：
//   二者都由 AppUi 本地态驱动，同一时刻 HeroDetailCard 恒 ≤1 个（3.7.4）。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../dialogs"
import "../components"

Item {
    id: layer

    // 点外关闭：只在浮层打开时铺一层**透明**命中层（不压暗、不虚化）
    MouseArea {
        anchors.fill: parent
        enabled: AppUi.infoCardId !== ""
        onClicked: AppUi.closeInfoCard()
    }

    // ESC 关闭（4.5.4「点击卡外或 ESC 关闭」）
    Item {
        id: escCatcher
        anchors.fill: parent
        focus: AppUi.infoCardId !== ""
        Keys.onEscapePressed: AppUi.closeInfoCard()
    }

    // ★8.2.5 HeroDetailCard：挂在层根（不是带 margins 的 Item 内），
    //   x/y 直接用 AppUi.heroDetail 里的**窗口坐标**，才能做 stage 避让与边界翻转。
    HeroDetailCard {
        objectName: "sgs.heroDetailFloat"
        info: AppUi.heroDetail
        reduceMotion: SgsTheme.reduceMotion
    }

    Item {
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapXl")

        PlayerInfoCard {
            // ★2026-11-16 用户实测缺陷修复：此前未 anchors.fill，根 Item 是
            //   0×0 且落在 (0,0)——内部 GiltFrame{anchors.centerIn} 的高度被
            //   min(implicit, parent.height*0.8=0) 压成 0，表现为弹窗跑到左上角、
            //   无边框无背景、被屏幕截断。填满父级后 centerIn/dialogW 才有基准。
            anchors.fill: parent
            visible: AppUi.infoCardId === "PlayerInfoCard"
            args: AppUi.infoCardArgs
        }
    }
}
