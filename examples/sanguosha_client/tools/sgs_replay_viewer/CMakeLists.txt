# tools/sgs_replay_viewer —— 录像回放查看器（UI 方案书第 12 章 F-49）
#
# ★独立可执行目标，但与 sgs_qt **共用同一份 main.cpp 与 QML 资源**：
#   main.cpp 以 -DSGS_REPLAY_VIEWER=1 编译，启动即进 ReplayPage；
#   支撑源与 qrc 来自 apps/sgs_qt 的 OBJECT 库 sgs_qt_support。
#   这样「回放画面 == 实时对局画面」由构建结构保证（同一组件树、同一主题、
#   同一 image provider），不是两份 QML 的人工同步。
#
# ★构建/安装目录一律由命令行 -B / --prefix 决定（总体方案书 2.6.1）。
cmake_minimum_required(VERSION 3.16)

# ★第 13 章：Mock 构建（SGS_QT_USE_MOCK=ON）是开发期假数据预览，
#   回放查看器依赖 GameClient 的真实回放 API，二者互斥 → Mock 构建不产出该目标。
if (SGS_QT_USE_MOCK)
    message(STATUS "[sgs_replay_viewer] skipped (SGS_QT_USE_MOCK=ON)")
    return()
endif()

add_executable(sgs_replay_viewer WIN32 ${CMAKE_SOURCE_DIR}/apps/sgs_qt/main.cpp)

target_compile_definitions(sgs_replay_viewer PRIVATE SGS_REPLAY_VIEWER=1)

if (SGS_QT_USE_MOCK)
    target_compile_definitions(sgs_replay_viewer PRIVATE SGS_QT_USE_MOCK)
endif()

target_link_libraries(sgs_replay_viewer PRIVATE
    sgs_qt_support
    game gcsdk sgs_core replay
    Qt5::Core Qt5::Network Qt5::WebSockets Qt5::Gui
    Qt5::Qml Qt5::Quick Qt5::Multimedia)

install(TARGETS sgs_replay_viewer RUNTIME DESTINATION bin)
