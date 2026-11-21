# examples/sanguosha_client —— 三国杀客户端独立 CMake 工程（方案书 12.7 / 2.6.3）
#
# 三条构建原则：
#   ① 构建目录由命令行说了算（cmake -S . -B build-xxx），禁止写死
#   ② 安装前缀由命令行说了算（--install-prefix），禁止写死
#   ③ 与框架主工程完全解耦（不需要先构建框架、不需要 CMAKE_PREFIX_PATH）
#
# ★第四条（本次修正）：工程内**自带** sgs_core 源码副本，牵出独立建仓后仍能直接编译，
#   不依赖兄弟目录 examples/sanguosha_cpp_plugin/ 存在。
cmake_minimum_required(VERSION 3.16)      # Qt 5.15.2 官方最低要求；与 sgs_core 一致
project(sanguosha_client LANGUAGES CXX C) # ★带 C：zlib / sgs_core 内嵌 sha256 为 C 源码
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# ★方案书 2.6.3：AUTOMOC / AUTORCC 在**顶层**统一设置（Q_OBJECT 类遍布各子目录）
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(SGS_BUILD_QT_GUI "build Qt Quick GUI target (sgs_qt)" OFF)
option(SGS_BUILD_HEADLESS "build headless target (sgs_headless)" ON)

# ---- sgs_core：客户端工程内**自带副本**（方案书 2.4 ② / 2.6.3）----
#   ★方案书 2.6.3 的写法就是 add_subdirectory(sgs_core)，路径固定相对本目录，
#     不设 SGS_CORE_DIR 之类的可覆盖变量——客户端必须是**独立工程**：
#     牵出独立建仓后仍能直接编译，不能依赖兄弟目录 sanguosha_cpp_plugin/ 存在。
#   ★副本只读：由 tools/sync_sgs_core.sh 从插件侧**单向**同步（方案书 2.4 ④），
#     禁止就地修改客户端副本，也不得反向同步。
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/sgs_core/CMakeLists.txt")
    message(FATAL_ERROR
        "sgs_core/ not found under examples/sanguosha_client/. "
        "It is a read-only copy synced from "
        "examples/sanguosha_cpp_plugin/sgs_core by tools/sync_sgs_core.sh.")
endif()

# ---- Qt 5.15 LTS（版本锁定，禁止 Qt6）----
set(SGS_QT_MIN_VERSION 5.15.2)
find_package(Qt5 ${SGS_QT_MIN_VERSION} REQUIRED COMPONENTS Core Network WebSockets)
if(SGS_BUILD_QT_GUI)
    # ★UI 方案书 3.9.4 / 总体方案书 2.6.3：GUI 构建必须带 Multimedia
    #   （SgsAudioProvider 的 QAudioOutput push PCM 播放通道依赖它）；无头构建不含。
    find_package(Qt5 ${SGS_QT_MIN_VERSION} REQUIRED COMPONENTS
                 Gui Qml Quick QuickControls2 Multimedia)
endif()
if(Qt5_VERSION VERSION_LESS 5.15.2 OR NOT (Qt5_VERSION VERSION_LESS 6.0))
    message(FATAL_ERROR "Qt ${Qt5_VERSION} unsupported; require 5.15.x LTS (Qt6 API incompatible)")
endif()
message(STATUS "[sgs_client] Qt ${Qt5_VERSION}  sgs_core=./sgs_core (local copy)")

# ---- 3rdparty：zlib 源码子集 + framework_pb（方案书 2.6.3：add_subdirectory(3rdparty)）----
#   两者都是源码内嵌的静态库，随本工程编译；详见 3rdparty/CMakeLists.txt。
add_subdirectory(3rdparty)

add_subdirectory(sgs_core)                  # target: sgs_core（客户端副本，只读）
add_subdirectory(libs/galaxy_client_sdk)    # target: gcsdk
add_subdirectory(modules/game)              # target: game
add_subdirectory(modules/replay)            # target: replay
if(SGS_BUILD_HEADLESS)
    add_subdirectory(apps/sgs_headless)     # target: sgs_headless
endif()
if(SGS_BUILD_QT_GUI)
    add_subdirectory(apps/sgs_qt)           # target: sgs_qt
    # ★第 12 章 F-49：录像查看器独立可执行目标（复用 apps/sgs_qt 的
    #   main.cpp / QML 资源 / sgs_qt_support，必须在其后添加）
    add_subdirectory(tools/sgs_replay_viewer)  # target: sgs_replay_viewer
endif()

# ---- UI 方案书 2.3 第 1 条 / 总体方案书 2.6.5：五个规则 JSON 随安装只读落盘 ----
#   安装根 = 运行时根，程序在 bin/ 下由 sgs_find_data_file 按
#   exeDir/../share/sanguosha/data/ 命中；DESTINATION 一律相对，禁止写死安装根。
#   ★源码树 sgs_core/data/ 是唯一核心源，禁止直接编辑安装目录内副本。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/sgs_core/data/
        DESTINATION share/sanguosha/data
        FILES_MATCHING PATTERN "*.json")
