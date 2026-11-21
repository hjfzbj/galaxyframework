# -*- coding: utf-8 -*-
"""S10 第 12 章 L1 静态验收：录像回放（F-49 / 12.1…12.3 / 12.5）。

用法：python tests/check_s10_ch12.py
退出码：0 = 全绿；1 = 有 FAIL。

判据纪律（与第 2…11 章同口径）：
  · 只扫源码文本，不链接 C++、不起服务端（方案书 14.1 L1 定义）；
  · 断言语义「源—果配对」：既查实现处，也查唯一调用方；
  · 反向断言与正向断言并列；
  · 判定"不得出现"类规则前先去掉注释。
"""
import io
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(CLIENT))
APP = os.path.join(CLIENT, "apps", "sgs_qt")
QML = os.path.join(APP, "qml")
DOC = os.path.join(CLIENT, "docs", "S10_ch12_测试与验收.md")

REPLAY = os.path.join(QML, "pages", "ReplayPage.qml")
GAMEPAGE = os.path.join(QML, "pages", "GamePage.qml")
SELECT = os.path.join(QML, "dialogs", "ReplaySelectDialog.qml")
APPUI = os.path.join(QML, "state", "AppUi.qml")
MAINCPP = os.path.join(APP, "main.cpp")
APPCMAKE = os.path.join(APP, "CMakeLists.txt")
TOPCMAKE = os.path.join(CLIENT, "CMakeLists.txt")
TOOLCMAKE = os.path.join(CLIENT, "tools", "sgs_replay_viewer", "CMakeLists.txt")
GCH = os.path.join(CLIENT, "modules", "game", "include", "game_client.h")
GCR = os.path.join(CLIENT, "modules", "game", "src", "game_client_replay.cpp")
GCC = os.path.join(CLIENT, "modules", "game", "src", "game_client.cpp")
FMT = os.path.join(CLIENT, "modules", "replay", "include", "replay", "sgsr_format.h")


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def section(self, title):
        print("\n== %s ==" % title)

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            print("  [PASS] %s" % name)
        else:
            self.failed += 1
            print("  [FAIL] %s  %s" % (name, detail))


def read(path):
    with io.open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def exists(path):
    return os.path.isfile(path)


def strip_comments(text):
    """去 // 行注释与 /* */ 块注释；`://` 不算注释。"""
    out = []
    i, n = 0, len(text)
    in_block = False
    while i < n:
        if in_block:
            j = text.find("*/", i)
            if j < 0:
                break
            i = j + 2
            in_block = False
            continue
        if text.startswith("/*", i):
            in_block = True
            i += 2
            continue
        if text.startswith("//", i) and not text.startswith("://", i - 1):
            j = text.find("\n", i)
            if j < 0:
                break
            i = j
            continue
        out.append(text[i])
        i += 1
    return "".join(out)


def main():
    c = Checker()
    missing = [p for p in (REPLAY, GAMEPAGE, SELECT, APPUI, MAINCPP, APPCMAKE, TOPCMAKE,
                           TOOLCMAKE, GCH, GCR, GCC, FMT, DOC) if not exists(p)]
    if missing:
        print("缺少文件：")
        for p in missing:
            print("  - " + p)
        return 1

    rp = strip_comments(read(REPLAY))
    gpage = strip_comments(read(GAMEPAGE))
    sel = strip_comments(read(SELECT))
    appui = strip_comments(read(APPUI))
    maincpp = strip_comments(read(MAINCPP))
    appcmake = strip_comments(read(APPCMAKE))
    topcmake = strip_comments(read(TOPCMAKE))
    toolcmake = strip_comments(read(TOOLCMAKE))
    gch = strip_comments(read(GCH))
    gcr = strip_comments(read(GCR))
    gcc = strip_comments(read(GCC))
    doc = read(DOC)

    # ---------------------------------------------------------------- 目标与共享骨架
    c.section("C12-1a 独立可执行目标 / 单源复用")
    c.check("tools/sgs_replay_viewer/CMakeLists.txt 定义 sgs_replay_viewer",
            "add_executable(sgs_replay_viewer" in toolcmake)
    c.check("查看器复用 apps/sgs_qt/main.cpp（单源，不复制启动骨架）",
            "apps/sgs_qt/main.cpp" in toolcmake)
    c.check("查看器定义 SGS_REPLAY_VIEWER 编译宏",
            "SGS_REPLAY_VIEWER=1" in toolcmake)
    c.check("查看器安装到 bin",
            "install(TARGETS sgs_replay_viewer" in toolcmake and "bin" in toolcmake)
    c.check("顶层 CMake 在 sgs_qt 之后加入查看器子目录",
            "add_subdirectory(apps/sgs_qt)" in topcmake
            and "add_subdirectory(tools/sgs_replay_viewer)" in topcmake
            and topcmake.index("add_subdirectory(apps/sgs_qt)")
            < topcmake.index("add_subdirectory(tools/sgs_replay_viewer)"))
    c.check("apps/sgs_qt 抽出 OBJECT 库 sgs_qt_support 供双目标共享",
            "add_library(sgs_qt_support OBJECT" in appcmake
            and "target_link_libraries(sgs_qt PRIVATE sgs_qt_support)" in appcmake)

    # ---------------------------------------------------------------- main.cpp 启动口
    c.section("C12-1b 启动入口与验收通道")
    c.check("查看器模式强制默认回放页",
            "SGS_REPLAY_VIEWER" in maincpp
            and "pages/ReplayPage.qml" in maincpp)
    c.check("--replay <file> 传入上下文属性 startupReplayFile",
            '"startupReplayFile"' in maincpp and '"--replay"' in maincpp)
    c.check("提供 --replay-dump 无窗口验收通道",
            '"--replay-dump"' in maincpp)
    c.check("--replay-dump 输出逐帧对拍统计（frames/mismatch/first_bad/turns）",
            all(k in maincpp for k in ('replay.frames=', 'replay.mismatch=',
                                       'replay.first_bad=', 'replay.turns=')))
    c.check("--replay-dump 失败退出码区分 版本=3 / CRC=2 / 其它=1",
            "? 3" in maincpp and "? 2" in maincpp)

    # ---------------------------------------------------------------- GameClient API
    c.section("C12-1c GameClient 回放 API")
    for api in ("openReplay", "closeReplay", "replayStep", "replaySeekFrame",
                "replaySeekTurn", "replayPlay", "replayPause", "replaySetSpeed",
                "exportReplayJson"):
        c.check("Q_INVOKABLE %s 已声明" % api,
                ("Q_INVOKABLE bool " + api in gch)
                or ("Q_INVOKABLE void " + api in gch)
                or ("Q_INVOKABLE QString " + api in gch),
                "缺失 " + api)
    for prop in ("replayActive", "replayFrameCount", "replayFrameIndex",
                 "replayPlaying", "replaySpeed", "replayFinished",
                 "replayError", "replayErrorCode", "replayTurns",
                 "replayMismatchCount", "replayFirstBadFrame"):
        c.check("Q_PROPERTY %s 已暴露" % prop, ("Q_PROPERTY" in gch and prop in gch))
    c.check("回放不写录像：openRecorder 有 replayActive_ 守卫",
            "void GameClient::openRecorder()" in gcc
            and gcc.index("void GameClient::openRecorder()") < gcc.index("if (replayActive_) return;", gcc.index("void GameClient::openRecorder()")))
    c.check("回放不写录像：recordFrame 有 replayActive_ 守卫",
            "void GameClient::recordFrame(" in gcc
            and "replayActive_" in gcc[gcc.index("void GameClient::recordFrame("):
                                        gcc.index("void GameClient::recordFrame(") + 600])
    c.check("seek 时抑制 eventPushed（不重放特效）",
            "if (!replaySilent_) emit eventPushed" in gcc)

    # ---------------------------------------------------------------- 判定顺序/失败路径
    c.section("C12-1d 打开顺序与失败路径（禁止假通过）")
    vi = gcr.find("client_version != curClient")
    ci = gcr.find("verify_crc")
    c.check("三版本门禁在 CRC 之前判定", vi >= 0 and ci >= 0 and vi < ci,
            "version@%d crc@%d" % (vi, ci))
    c.check("版本不符提示升级（中文）", "请升级客户端" in gcr)
    c.check("CRC 失败单独错误码（2）", "replaySetError(2" in gcr)
    c.check("版本门禁单独错误码（3）", "replaySetError(3" in gcr)
    c.check("0 帧判失败", "frames.empty()" in gcr and "空录像" in gcr)
    c.check("逐帧 state_fp 对拍",
            "lastStateFp_ = state_->fingerprint64()" in gcr
            and "lastStateFp_ != f.state_fp" in gcr)
    c.check("失配立即中止并保留 seq/期望/实际",
            "期望 fp=" in gcr and "实际 fp=" in gcr and "seq=" in gcr)
    c.check("失配时停止播放（replaySetError 内 replayPlaying_=false）",
            "replayPlaying_ = false" in gcr)
    c.check("跳转回退时重建 GameState 后从头重放",
            "*state_ = sgs::GameState()" in gcr and "replayResetState" in gcr)
    c.check("跳转与顺序播放共用 replayApplyFrame", gcr.count("replayApplyFrame(") >= 3)
    c.check("回合索引来自 TurnChangeEvt",
            "EventType::TurnChange" in gcr and "turnFrames" in gcr)
    c.check("导出 JSON 含 header/turns/frames/footer",
            all(k in gcr for k in ('"header"', '"turns"', '"frames"', '"footer"')))
    c.check("录像格式头声明 fp 与帧结构（契约引用）",
            "state_fp" in read(FMT) and "next_frame" in read(FMT))

    # ---------------------------------------------------------------- QML 表现层
    c.section("C12-1e 回放页控件（12.1）")
    c.check("复用 GamePage（不重画四区）", 'source: "GamePage.qml"' in rp)
    c.check("数据源 = gameClient.replayActive", "replaySourceReady: gameClient.replayActive" in rp)
    c.check("播放/暂停接 replayPlay/replayPause",
            "replayPlay()" in rp and "replayPause()" in rp)
    c.check("单步接 replayStep", "replayStep(1)" in rp)
    c.check("五档倍速含 0.5 与 8", "0.5" in rp and "8.0" in rp and "speedSteps" in rp)
    c.check("倍速调用 replaySetSpeed", "replaySetSpeed(" in rp)
    c.check("回合跳转接 replaySeekTurn", "replaySeekTurn(" in rp)
    c.check("进度条按 帧/总帧 计算",
            "frameIndex + 1" in rp and "frameCount" in rp)
    c.check("进度条可拖动定位（复用 replaySeekFrame）",
            'objectName: "sgs.replay.progressSeek"' in rp
            and "gameClient.replaySeekFrame(" in rp
            and "onReleased" in rp)
    c.check("错误条显示 replayError", 'objectName: "sgs.replay.error"' in rp
            and "gameClient.replayError" in rp)
    c.check("导出战报接 exportReplayJson", "exportReplayJson(" in rp)
    c.check("回放结束浮层调用 finishReplay", "finishReplay()" in rp and "onReplayFinishedChanged" in rp)
    c.check("返回时关闭回放并复位 replayMode",
            "closeReplay()" in rp and "AppUi.replayMode = false" in rp)

    c.section("C12-1f M8-20：回放模式与 Ask 屏蔽")
    c.check("ReplayPage 完成时置 AppUi.replayMode = true",
            "AppUi.replayMode = true" in rp)
    c.check("ReplaySelectDialog 进回放前置 replayMode = true",
            "AppUi.replayMode = true" in sel
            and sel.index("AppUi.replayMode = true") < sel.index("openSubPage(Route.PAGES.replay)"))
    c.check("AppUi.resetLocalState 复位 replayMode",
            "resetLocalState" in appui and "root.replayMode = false" in appui)
    c.check("回放页保留 Ask 兜底遮挡层", "replayAskShield" in rp)
    c.check("回放页不含 Ask 应答按钮（无 submitAnswer）",
            "submitAnswer" not in rp)
    c.check("回放页不使用 Layout.fillWidth（未导入 Layouts 会告警）",
            "Layout.fillWidth" not in rp)
    c.check("回放默认静音：事件音效/台词在 replayMode 下关闭",
            "audioEnabled: !AppUi.replayMode" in gpage)
    c.check("回放默认静音：playUiSfx 在 replayMode 下直接返回",
            "function playUiSfx(kind)" in gpage
            and gpage.index("if (AppUi.replayMode) return;",
                            gpage.index("function playUiSfx(kind)"))
            < gpage.index("AudioMap.uiSfx(kind)", gpage.index("function playUiSfx(kind)")))
    c.check("回放控制条配色 = bg.panel（3.8.6 矩阵）",
            'objectName: "sgs.replayBar"' in rp
            and "color: SgsTheme.color.bgPanel" in rp)

    c.section("C12-1g 打开任意路径录像")
    c.check("录像列表支持输入完整路径", "openPath" in sel and "openReplay(" in sel)

    # ---------------------------------------------------------------- 文档
    c.section("C12-10 测试与验收文档")
    c.check("文档存在且自动/手动分列",
            "自动测试" in doc and "手动测试" in doc)
    c.check("含过关标准", "过关标准" in doc)
    c.check("自动项编号 C12-", "C12-" in doc)
    c.check("手动项编号 M12-", "M12-" in doc)

    print("\n------ 汇总 ------")
    print("PASS=%d FAIL=%d" % (c.passed, c.failed))
    return 0 if c.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
