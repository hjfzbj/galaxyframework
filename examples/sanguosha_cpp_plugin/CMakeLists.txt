# examples/sanguosha_cpp_plugin/CMakeLists.txt
#
# 三国杀卡牌游戏 —— 服务端插件工程（方案书 3. 阶段 S0）。
#
# 本工程是 examples/ 下的**独立 CMake 工程**（主框架不会 add_subdirectory 它），
# 只 include sdk/sdk-cpp/galaxy_plugin.h，**不链接框架**，不需要 CMAKE_PREFIX_PATH，
# 也不需要事先构建框架主工程（方案书 2.5 的 T2 完全独立编译）。
#
# 四条构建硬条件（方案书 3.2 第 1 条，缺一不可）：
#   ① SDK 头文件路径必须用 CMAKE_CURRENT_LIST_DIR 相对解析，
#      不能用 CMAKE_SOURCE_DIR（否则被别的工程 add_subdirectory 时路径错）；
#   ② 必须 include 框架 cmake/GalaxyPlatform.cmake 做 triplet 检测，
#      保证安装布局与主工程一致（install-debug/{triplet}/）；
#   ③ examples/ 工程豁免框架核心的 -Werror，只需 -Wall -Wextra -Wpedantic；
#   ④ MODULE 库要求整条依赖链 -fPIC，故全局开 CMAKE_POSITION_INDEPENDENT_CODE。
#
# 构建命令（方案书 2.6.1 阶段三/四，Windows 见 docs/S0_测试与验收.md）：
#   cmake -G Ninja -B examples/build-debug/sanguosha_cpp_plugin \
#         -S examples/sanguosha_cpp_plugin -DCMAKE_BUILD_TYPE=Debug
#   cmake --build examples/build-debug/sanguosha_cpp_plugin -j4
# 产物（编译目录内，直接取用即可）：
#        examples/build-debug/sanguosha_cpp_plugin/sanguosha_cpp_plugin.so（Linux）
#        examples/build-release/sanguosha_cpp_plugin/sanguosha_cpp_plugin.dll（Windows）
# 可选安装（本地部署时用，沙箱验证不需要）：
#   cmake --install examples/build-debug/sanguosha_cpp_plugin \
#         --prefix examples/install-debug
# 产物：examples/install-debug/sanguosha_cpp_plugin/{triplet}/plugins/
# 构建类型约定：Linux 用 Debug；Windows MSYS2 UCRT64 用 Release
#   （MinGW 无 ASAN 运行时，框架在 Debug+GNU 下会加 -fsanitize=address 导致链接失败）。
#   详见 docs/S0_测试与验收.md 第 0.4 / 11 节。

cmake_minimum_required(VERSION 3.20)

# ★必须带 C：需编译 sgs_core 内嵌的 sha256（C 源码）。
#   消息序列化已定型为 protozero（header-only，L2 选型，方案书 2.5 A 表），
#   ★不再引入 nanopb（其需 protoc 预生成 .pb.c，且 max_size 溢出会静默丢包）。
project(sanguosha_cpp_plugin LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ④ MODULE 库的整条依赖链都需要位置无关代码。
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ① SDK 头文件路径（相对本文件解析，不是 CMAKE_SOURCE_DIR）。
get_filename_component(_GALAXY_SDK_CPP_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../sdk/sdk-cpp" ABSOLUTE)

# ② triplet 检测（与主工程、third_party 共用同一份判定逻辑）。
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/GalaxyPlatform.cmake")
galaxy_detect_platform_triple(_GALAXY_TRIPLET)

# 共享规则库 sgs_core 的头文件根（本阶段只用到 version.h 与 nlohmann/json）。
get_filename_component(_SGS_CORE_INCLUDE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/sgs_core/include" ABSOLUTE)
get_filename_component(_SGS_CORE_THIRD_PARTY_DIR
    "${CMAKE_CURRENT_LIST_DIR}/sgs_core/third_party" ABSOLUTE)

# ④ 告警等级（examples 工程不启用框架的 -Werror；本工程要求零警告）。
#    变量化后同时应用到 sgs_core 与插件两个目标——两者都是本工程源码。
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    set(_SGS_WARN_OPTS -Wall -Wextra -Wpedantic)
elseif(MSVC)
    set(_SGS_WARN_OPTS /W4)
endif()

# 共享规则库 sgs_core（方案书 8.2：零框架头、零 I/O、可整体复制给客户端）。
# ★独立 CMake 工程（方案书 2.4 ③）：sgs_core/CMakeLists.txt 只依赖
#   ${CMAKE_CURRENT_SOURCE_DIR}，可整体复制后独立构建；客户端侧由
#   tools/sync_sgs_core.sh 单向同步（S9）。故此处用 add_subdirectory 引入，
#   **不再在本文件里直接 add_library(sgs_core)**。
add_subdirectory(sgs_core)

# ③ PIC（方案书 2.5）：sgs_core 被 MODULE 库链接，整条依赖链必须 -fPIC。
# ★隐藏可见性必须与插件一致：sgs_core 静态链进插件 .so 后，若其符号可见，
#   会从 .so 导出 sgs::* 等内部符号（实测 6 个导出而非 2 个），既污染符号表，
#   也可能与其他插件的同名符号互相顶替。
# ★告警选项同样施加到 sgs_core —— 它与插件同属本工程源码，同受"零警告"约束。
set_target_properties(sgs_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_STANDARD 17
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_compile_options(sgs_core PRIVATE ${_SGS_WARN_OPTS})

add_library(sanguosha_cpp_plugin MODULE
    src/plugin_main.cpp
    src/plugin_config.cpp
    src/codec/frame.cpp
    src/codec/versions.cpp    # S1：0x1008
    src/codec/account.cpp     # S2：0x1000 / 0x1002 / 0x1004
    src/codec/announce.cpp    # S3：0x1020 / 0x1022 编解码
    src/announcements.cpp     # S3：公告表（JSON 加载 + ISO8601 + revision）
    src/word_filter.cpp       # S2：敏感词（含 * 通配）
    src/nickname_registry.cpp # S2：昵称查重 + tsv 原子落盘
    src/player_profile.cpp    # S2：玩家档案 blob（重入幂等）
    src/codec/room.cpp        # S4：0x1040/0x1042/0x1046/0x1048 编解码
    src/room/room_ctx.cpp     # S4：RoomCtx + room_table()
    src/room/mode_registry.cpp# S4：玩法模式注册表
    src/room/config_loader.cpp# S4：两层房间配置加载与校验
    src/game/pve_session_ctx.cpp # S4：PVE 会话表（S4a 占位）
    src/codec/game.cpp        # S5.2：0x1100/0x1200 区编解码
    src/game/session.cpp      # S5.2：GameSession（8.11）
    src/game/trustee.cpp      # S5.5：简版托管策略（8.10，插件层不进 sgs_core）
    src/game/session_factory.cpp # S5.2：统一开局入口（7.6，唯一模式分支点）
    src/codec/leaderboard.cpp   # S7：0x1060/0x1062 编解码
    src/global_task_queue.cpp   # S7：room→global 延迟队列（★shutdown 必须 cancelTimer）
    src/leaderboard/score_engine.cpp        # S7：积分 delta 计算 + apply_score（绕 best policy）
    src/leaderboard/leaderboard_service.cpp # S7：建榜 / 0x1060 查询 / 快照 / 分片对账
    src/ai/data_loader.cpp    # S6：权重表 / 配合库加载（插件层做 I/O）
    src/ai/core/decider.cpp   # S6a：AI 决策器四层（纯逻辑，不接触框架）
    src/ai/core/conservative.cpp # S6a：保守档桥接（唯一实现仍在 src/game/trustee.cpp）
    src/ai/core/decide_with_budget.cpp # S6a：25ms 预算 + 三级降级的唯一实现
    src/ai/core/sim_game.cpp  # S6a：离线单局驱动内核（与在线共用同一份决策代码）
    src/ai/seat/ai_runtime.cpp # S6b：AI 运行时（进程级单例，只持有只读数据）
    src/ai/seat/ai_session.cpp # S6b：单场对局的 AI 实例（独立身份推测表，防跨房污染）
)

# ---------------------------------------------------------------------------
# ★S6a 离线压测可执行工具 `sgs_sim`（方案书 9.3 / 8.14 S6a 行）
#   · **独立可执行**：脱离服务器进程、不连网络、不经框架 SDK。
#   · 只链接 sgs_core + src/ai/core（纯逻辑）与保守档桥接，
#     ★不链接任何 galaxy 头文件，也不参与插件 .so 的导出符号表。
#   · 白盒禁令（1.5 第 5 条）：sgs_sim 的 main 只调 POD 进出的
#     `sgs_ai::run_one_game()`，不直接调 `AiDecider::decide()`。
#   · 可用 -DSGS_BUILD_SGS_SIM=OFF 关闭（例如只想要插件产物的打包场景）。
# ---------------------------------------------------------------------------
option(SGS_BUILD_SGS_SIM "Build offline AI soak-test tool sgs_sim" ON)
if(SGS_BUILD_SGS_SIM)
    add_executable(sgs_sim
        src/ai/sim/sgs_sim.cpp
        src/ai/data_loader.cpp
        src/ai/core/decider.cpp
        src/ai/core/conservative.cpp
        src/ai/core/decide_with_budget.cpp
        src/ai/core/sim_game.cpp
        src/game/trustee.cpp
    )
    target_link_libraries(sgs_sim PRIVATE sgs_core)
    target_include_directories(sgs_sim PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/src"
        "${_SGS_CORE_INCLUDE_DIR}")
    target_include_directories(sgs_sim SYSTEM PRIVATE
        "${_SGS_CORE_THIRD_PARTY_DIR}")
    target_compile_options(sgs_sim PRIVATE ${_SGS_WARN_OPTS})
    set_target_properties(sgs_sim PROPERTIES
        CXX_STANDARD 17
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    # ★本工程不提供任何 install() 规则（见文件末「★插件不安装」说明）。
endif()

# ---------------------------------------------------------------------------
# ★测试纪律（红线）：本工程**禁止白盒单元测试**——不提供任何链接 sgs_core
#   内部函数/类的 test 可执行目标，sgs_core/tests/ 目录不存在。
#   验收一律走黑盒：tests/ 下的 Python 端到端协议用例（起真实服务器、走
#   TCP/WS），黑盒测不到的部分按《S0_测试与验收.md》第 6 节做人工源码审查。
# ---------------------------------------------------------------------------
# 插件链接 sgs_core（静态库，PIC 已开）。
target_link_libraries(sanguosha_cpp_plugin PRIVATE sgs_core)

# src/ 为业务层源码根（#include "codec/frame.hpp" / "plugin_config.hpp" 均相对它）。
target_include_directories(sanguosha_cpp_plugin PRIVATE
    "${_GALAXY_SDK_CPP_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}/src"
    "${_SGS_CORE_INCLUDE_DIR}"
)

# 第三方源码以 SYSTEM 方式引入：nlohmann/json 在 -Wall -Wextra -Wpedantic 下
# 会产出模板实例化警告，本工程要求"零警告"，故抑制第三方头自身的告警
# （不抑制本工程源码）。
target_include_directories(sanguosha_cpp_plugin SYSTEM PRIVATE
    "${_SGS_CORE_THIRD_PARTY_DIR}"
)

# ③ 告警等级（沿用 ④ 定义的 _SGS_WARN_OPTS）。
target_compile_options(sanguosha_cpp_plugin PRIVATE ${_SGS_WARN_OPTS})

# MODULE 库在 UNIX 需要 -fPIC（Windows 由平台机制保证，MSVC 不用该选项）。
if(UNIX)
    target_compile_options(sanguosha_cpp_plugin PRIVATE -fPIC)
endif()

# 产物名必须为 sanguosha_cpp_plugin.so / .dll（不带 lib 前缀），
# 才能匹配 logic.path = "plugins/sanguosha_cpp_plugin<suffix>"。
# 隐藏符号可见性：只有两个 GALAXY_PLUGIN_EXPORT 入口对 dlsym 可见。
set_target_properties(sanguosha_cpp_plugin PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# ---------------------------------------------------------------------------
# ★插件不安装（用户红线）：本工程**只编译、不安装**。
#   本 CMakeLists.txt 刻意不提供任何 install() / install(TARGETS ...) 规则，
#   因此 `cmake --install examples/build-release/sanguosha_cpp_plugin ...`
#   不会落盘任何文件（直接失败或空操作）。
#   部署方式：把构建树产物**直接复制**到主工程运行时目录 ——
#     cp examples/build-release/sanguosha_cpp_plugin/sanguosha_cpp_plugin.dll \
#        install-release/windows-x64-mingw/plugins/
#   依据：总体方案书 2.6.1 阶段四 / 2.6.5 运行时布局。
#   ★禁止再往本文件加 install() 规则；`examples/install-release/` 下只应有
#     客户端安装根 `sanguosha_client/`，不得出现 `sanguosha_cpp_plugin/`。
# ---------------------------------------------------------------------------

message(STATUS "[sgs] plugin triplet = ${_GALAXY_TRIPLET}")
message(STATUS "[sgs] plugin is build-only, no install() rules (see docs 2.6.1 stage 4)")
