// qml/panels/DialogLayer.qml —— 全局模态对话框层（UI 方案书 4.5：挂 main.qml 根部，z=50）
//
// ★唯一宿主：所有模态（确认 / 服务器增改 / 昵称 / 密码 / 建房 / 人机设置 / 查资料）
//   都在这里实例化，页面只管 AppUi.openDialog("Xxx", args)。
//   理由：4.5 全局约束 ③ —— Toast 与 Dialog 层不属于任何页面，页面切换不销毁。
import QtQuick 2.15
import Sgs.Theme 1.0
import Sgs.Ui 1.0
import "../dialogs"

Item {
    id: layer

    readonly property bool any: AppUi.dialogId !== ""

    // 模态遮罩：只压暗，不虚化（3.7.4 禁用 Blur）
    Rectangle {
        anchors.fill: parent
        visible: layer.any
        color: SgsTheme.color.overlayMask
        opacity: SgsTheme.alpha.overlayMask

        MouseArea {
            anchors.fill: parent
            // 吞掉穿透点击；资料浮层在 InfoCardLayer（z=25）自行处理点外关闭
            onClicked: { /* 模态遮罩只吞点击，不关闭 */ }
        }
    }

    // ★★每个对话框实例必须 anchors.fill 到本层：对话框根是裸 Item（无 implicitWidth /
    //   implicitHeight），不锚定就是 0×0。而框体在对话框内用 anchors.centerIn: parent，
    //   0×0 的父项会把框体中心钉在图层左上角 → 窗体只露出右下 1/4、其余被窗口裁掉
    //   （「点击添加服务器，窗体跑到左上角并被截断」就是这一处）。
    //   ★不要在对话框内部改成 anchors.fill: parent —— 那会把框体撑满整层，
    //   模态框就不再是"内容大小 + 居中"。
    Item {
        anchors.fill: parent
        anchors.margins: SgsTheme.size("gapXl")

        ConfirmDialog     { anchors.fill: parent; visible: AppUi.dialogId === "Confirm";       args: AppUi.dialogArgs }
        ServerEditDialog  { anchors.fill: parent; visible: AppUi.dialogId === "ServerEdit";    args: AppUi.dialogArgs }
        NicknameDialog    { anchors.fill: parent; visible: AppUi.dialogId === "Nickname";      args: AppUi.dialogArgs }
        PasswordDialog    { anchors.fill: parent; visible: AppUi.dialogId === "Password";      args: AppUi.dialogArgs }
        CreateRoomDialog  { anchors.fill: parent; visible: AppUi.dialogId === "CreateRoom";    args: AppUi.dialogArgs }
        PveSetupDialog    { anchors.fill: parent; visible: AppUi.dialogId === "PveSetup";      args: AppUi.dialogArgs }
        VolumeDialog      { anchors.fill: parent; visible: AppUi.dialogId === "Volume";        args: AppUi.dialogArgs }
        PackPanelDialog   { anchors.fill: parent; visible: AppUi.dialogId === "PackPanel";     args: AppUi.dialogArgs }
        ReplaySelectDialog{ anchors.fill: parent; visible: AppUi.dialogId === "ReplaySelect";  args: AppUi.dialogArgs }
        // ★PlayerInfoCard 已移入 InfoCardLayer（z=25 非模态资料浮层，4.5.5 层级表），
        //   不再走本层的模态遮罩（原实现会压暗全屏并吞掉其它座位的 hover）。
    }
}
