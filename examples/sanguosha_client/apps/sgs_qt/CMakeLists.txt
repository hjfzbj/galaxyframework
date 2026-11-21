# apps/sgs_qt —— Qt Quick GUI 客户端（S10 第 3 章：设计系统与自绘资源体系）
#
# ★构建/安装目录一律由命令行 -B / --prefix 决定（总体方案书 2.6.1），
#   本文件不出现任何构建树 / 安装树字面量。
# ★SGS_BUILD_QT_GUI=ON 时必须链接 Qt5::Multimedia：
#   SgsAudioProvider / SgsAudioFallback 的 QAudioOutput push PCM（UI 方案书 3.9.4）。
cmake_minimum_required(VERSION 3.16)
project(sgs_qt LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# ★4.2 Mock ↔ 真实切换（编译期）：ON 时 main.cpp 用 MockGameClient 换掉 GameClient，
#   **QML 侧零改动**（属性/信号/Q_INVOKABLE 同名，上下文属性名恒为 gameClient）。
#   ★只用于开发期验证构建（V4-1 的 Mock 冒烟）；正式 Release 不带该开关。
option(SGS_QT_USE_MOCK "use MockGameClient instead of GameClient (dev-only)" OFF)

find_package(Qt5 5.15.2 REQUIRED COMPONENTS
    Core Network WebSockets Gui Qml Quick Multimedia)

# ---- QML 与内嵌资源 ----
qt5_add_resources(QML_RES qml/qml.qrc)          # prefix "/qml"（S9-G02 依赖 qml/main.qml 路径）
qt5_add_resources(ART_RES resources/resources.qrc)  # prefix "/theme"（内置基线主题包）

# ---- 3.4 / 3.9 / 3.8.7 的 C++ 侧实现 ----
# ★第 12 章：把「B 侧支撑 + QML 资源」抽成 OBJECT 库，供两个可执行目标共用：
#   ① sgs_qt              正式客户端
#   ② sgs_replay_viewer   录像查看器（tools/sgs_replay_viewer）
#   两者用**同一份 main.cpp**（后者由 SGS_REPLAY_VIEWER 宏切换启动页），
#   因此「回放画面 == 实时对局画面」是结构性成立，而不是靠两份代码人工对齐。
#   ★用 OBJECT 库而不是 STATIC：目标文件直接进可执行文件，qrc 的静态注册器
#     不会被链接器丢弃，无需 Q_INIT_RESOURCE。
add_library(sgs_qt_support OBJECT
    art/SgsArtProvider.h        art/SgsArtProvider.cpp
    audio/SgsAudioProvider.h    audio/SgsAudioProvider.cpp
    audio/SgsAudioFallback.h    audio/SgsAudioFallback.cpp
    theme/SgsThemeStore.h       theme/SgsThemeStore.cpp
    fonts/SgsFonts.h            fonts/SgsFonts.cpp
    clock/SgsMonotonicClock.h   clock/SgsMonotonicClock.cpp
    config/SgsServerConfig.h    config/SgsServerConfig.cpp
    config/SgsModeUiPolicy.h    config/SgsModeUiPolicy.cpp
    config/SgsPvePrefs.h        config/SgsPvePrefs.cpp
    config/SgsLoginPrefs.h      config/SgsLoginPrefs.cpp
    config/SgsReplayCatalog.h   config/SgsReplayCatalog.cpp
    ${QML_RES}
    ${ART_RES})

target_include_directories(sgs_qt_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# AUTOMOC 需要 Qt 头文件路径与 moc 可执行文件（由导入目标提供）
# ★OBJECT 库也要拿到 game/gcsdk 的 include 目录（SgsServerConfig 等直接 include 其头文件）
target_link_libraries(sgs_qt_support PUBLIC
    game gcsdk sgs_core replay
    Qt5::Core Qt5::Gui Qt5::Qml Qt5::Quick
    Qt5::Network Qt5::WebSockets Qt5::Multimedia)

add_executable(sgs_qt WIN32 main.cpp)
target_link_libraries(sgs_qt PRIVATE sgs_qt_support)

if (SGS_QT_USE_MOCK)
    target_compile_definitions(sgs_qt PRIVATE SGS_QT_USE_MOCK)
    target_compile_definitions(sgs_qt_support PRIVATE SGS_QT_USE_MOCK)
endif()

target_link_libraries(sgs_qt PRIVATE
    game gcsdk sgs_core replay
    Qt5::Core Qt5::Network Qt5::WebSockets Qt5::Gui
    Qt5::Qml Qt5::Quick Qt5::Multimedia)
# ★不链接 Qt5::QuickControls2：全套控件由 qml/controls/* 自绘（UI 方案书 3.6 / 第 4 章），
#   QML 侧没有任何 `import QtQuick.Controls`，C++ 侧也不用 QQuickStyle。少这一条链
#   就去掉了 Qt5QuickControls2 / Qt5QuickTemplates2 两个 DLL 与 Controls.2/Templates.2
#   两个 QML 模块（含 4 套 style 插件）。改回链接会重新引入这些无用文件。

install(TARGETS sgs_qt RUNTIME DESTINATION bin)

# ---- 3.8.7 / 总体方案书 2.6.5：主题包随安装只读落盘 ----
#   源码树 resources/theme/ 是唯一核心源；改配色先改这里，再按 2.6.1 阶段五重新安装。
#   安装根 share/sanguosha/theme/ 为只读部署副本，禁止直接编辑。
#   ★SgsThemeStore 会按 SGS_ART_DIR/theme > 安装目录 theme > :/theme 逐层叠加，
#     所以"重新安装即可生效"，不需要重新编译（V3-25）。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources/theme/
        DESTINATION share/sanguosha/theme
        FILES_MATCHING PATTERN "*.json")

# ---- 3.4 / 3.9.2：用户资源随安装落到 share/sanguosha/{images,audio} ----
#   这两个目录默认只有 README.md（用户资源不在版本库），install(DIRECTORY) 对空目录
#   不报错；用户把图/音放到安装根对应位置即可生效，无需 SGS_ART_DIR、无需重编译。
#   ★查找优先级见 SgsArtProvider.h：SGS_ART_DIR > 安装目录 > :/art（内嵌）。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources/images/
        DESTINATION share/sanguosha/images
        OPTIONAL)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources/audio/
        DESTINATION share/sanguosha/audio
        OPTIONAL)
# ---- 2.6.5 / V4-29：字体是可选取用户资源，仍必须有 install 规则 ----
#   ★总体方案书 2.6.5 第 704/723 行明列 `share/sanguosha/fonts/`（可选、可整体缺失），
#     但「可整体缺失」指的是**内容**，不是「不写 install 规则」。旧实现漏了这条，
#     用户把 *.ttf/*.otf 放进 resources/fonts/ 后重新安装也不会随包分发。
#     只装字体文件，不把目录里的 README.md 当资源落盘。
#     ★CMake 语法：OPTIONAL 必须写在 FILES_MATCHING 之前（放其后 configure 直接报错）。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/
        DESTINATION share/sanguosha/fonts
        OPTIONAL
        FILES_MATCHING PATTERN "*.ttf" PATTERN "*.otf")

# ---- 4.5.1 / 5.1 / V4-29：服务器列表出厂基线随安装落盘 config/servers.json ----
#   ★安装根 config/servers.json 是**只读部署副本**：SgsServerConfig 只读它、
#     用户增改删一律写用户态 AppConfigLocation/servers.json（或 SGS_CONFIG_DIR），
#     因此"重新安装即恢复出厂、用户自定义不丢"（V4-26）。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources/config/
        DESTINATION config
        FILES_MATCHING PATTERN "*.json")

# ============================================================================
# Qt 运行时**按需**部署（禁用 windeployqt）
# ============================================================================
# ★为什么不用 windeployqt：它按"以后可能用到"部署，实测在本机给 bin/ 塞了
#   109 个 DLL / 104.7 MB，其中 qmltooling(11)、virtualkeyboard(6)、imageformats(12)、
#   Qt5Pdf / Qt5Svg / Qt5RemoteObjects / QtGraphicalEffects / Controls.2 的四套 style
#   本项目**永远不会加载**（零位图自绘、无视频、无调试器、无输入法面板）。
# ★下面三块是三份显式清单，加/删一行即可审；任何一项缺失或多余都由
#   tests/check_s10_ch4.py 的 D-01/D-02 静态核对（它用 objdump 重算闭包做双向比对）。
#   ① 可执行文件 DLL 闭包（objdump -p 递归，33 个）
#   ② 插件（platforms 3 + mediaservice 2）
#   ③ QML 模块（QtQuick.2 / QtQuick.Window.2 / QtQuick.Shapes / QtQml）
# ----------------------------------------------------------------------------

# Qt 的 bin 目录：由 Qt5::Core 的导入位置反推，不写死本机路径。
get_target_property(_sgs_qt_core_dll Qt5::Core IMPORTED_LOCATION_RELEASE)
if (NOT _sgs_qt_core_dll)
    get_target_property(_sgs_qt_core_dll Qt5::Core IMPORTED_LOCATION)
endif()
if (NOT _sgs_qt_core_dll)
    message(FATAL_ERROR "sgs_qt: cannot locate Qt5Core.dll; 无法按需部署 Qt 运行时")
endif()
get_filename_component(SGS_QT_BIN_DIR "${_sgs_qt_core_dll}" DIRECTORY)
# MSYS2 / 官方二进制包的固定布局：<prefix>/bin、<prefix>/share/qt5/{plugins,qml}
set(SGS_QT_PREFIX_DIR "${SGS_QT_BIN_DIR}/..")
set(SGS_QT_PLUGIN_DIR "${SGS_QT_PREFIX_DIR}/share/qt5/plugins")
set(SGS_QT_QML_DIR "${SGS_QT_PREFIX_DIR}/share/qt5/qml")

# ---- ① DLL 闭包 ----
# ★Qt5Widgets 看似多余，实为 dsengine.dll（QMediaPlayer 的 DirectShow 服务插件）的
#   传递依赖，删掉会导致 BGM/音效无声，故保留。
# ★libpng / freetype / harfbuzz 是 Qt5Gui 的硬依赖（PNG 编解码与字体栅格化内建在 Gui），
#   不是"imageformats 插件"带来的。
set(SGS_QT_RUNTIME_DLLS
    # Qt 本体
    Qt5Core.dll Qt5Gui.dll Qt5Qml.dll Qt5QmlModels.dll Qt5QmlWorkerScript.dll
    Qt5Quick.dll Qt5QuickShapes.dll Qt5Network.dll Qt5WebSockets.dll
    Qt5Multimedia.dll Qt5Widgets.dll
    # MinGW / UCRT 运行时
    libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll
    # Qt5Core
    libicudt78.dll libicuin78.dll libicuuc78.dll libpcre2-16-0.dll libpcre2-8-0.dll
    libdouble-conversion.dll libzstd.dll zlib1.dll
    # Qt5Gui（字体 + PNG）
    libfreetype-6.dll libharfbuzz-0.dll libgraphite2.dll libglib-2.0-0.dll
    libintl-8.dll libiconv-2.dll libpng16-16.dll libbz2-1.dll libbrotlidec.dll
    libbrotlicommon.dll libmd4c.dll)
foreach (_dll IN LISTS SGS_QT_RUNTIME_DLLS)
    install(FILES "${SGS_QT_BIN_DIR}/${_dll}" DESTINATION bin OPTIONAL)
endforeach()

# ---- ② 插件：只留真正会被加载的 ----
#   platforms：qwindows=正式运行；qminimal/qoffscreen=自动化脚本的无头渲染
#   mediaservice：dsengine=QMediaPlayer 的播放服务；qtmedia_audioengine=QAudioOutput
#   ★wmfengine 是 dsengine 的同位替代（Media Foundation），保留会给 dsengine 兜底，
#     但本机 dsengine 已覆盖全部在用音频格式，故不装（需要时加回一行）。
install(FILES
        "${SGS_QT_PLUGIN_DIR}/platforms/qwindows.dll"
        "${SGS_QT_PLUGIN_DIR}/platforms/qminimal.dll"
        "${SGS_QT_PLUGIN_DIR}/platforms/qoffscreen.dll"
        DESTINATION bin/platforms OPTIONAL)
install(FILES
        "${SGS_QT_PLUGIN_DIR}/mediaservice/dsengine.dll"
        "${SGS_QT_PLUGIN_DIR}/mediaservice/qtmedia_audioengine.dll"
        DESTINATION bin/mediaservice OPTIONAL)

# ---- ③ QML 模块：只留 QML 源码里真正 import 到的 ----
#   全仓 import 统计（tests/check_s10_ch4.py 的 D-03 守这一条）：
#     import QtQuick 2.15 / QtQuick.Window 2.15 / QtQuick.Shapes 1.15 / QtQml 2.15
#   → 对应 QtQuick.2、QtQuick/Window.2、QtQuick/Shapes、QtQml 根目录四个位置。
#   ★QtQuick/Controls.2、Templates.2、QtQml/Models.2、WorkerScript.2、RemoteObjects、
#     StateMachine、QtGraphicalEffects 一律不装（本项目一个都没 import）。
install(DIRECTORY "${SGS_QT_QML_DIR}/QtQuick.2"  DESTINATION bin/qml OPTIONAL)
install(DIRECTORY "${SGS_QT_QML_DIR}/QtQuick/Window.2" DESTINATION bin/qml/QtQuick OPTIONAL)
install(DIRECTORY "${SGS_QT_QML_DIR}/QtQuick/Shapes"   DESTINATION bin/qml/QtQuick OPTIONAL)
install(FILES
        "${SGS_QT_QML_DIR}/QtQml/qmldir"
        "${SGS_QT_QML_DIR}/QtQml/qmlplugin.dll"
        "${SGS_QT_QML_DIR}/QtQml/plugins.qmltypes"
        DESTINATION bin/qml/QtQml OPTIONAL)
