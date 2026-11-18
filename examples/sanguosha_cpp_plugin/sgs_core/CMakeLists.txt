# sgs_core/CMakeLists.txt —— 独立可构建的静态库目标（方案书 2.4 ③）
#
# 本目录是**双端共享的唯一规则库**：服务端插件（examples/sanguosha_cpp_plugin/）
# 与客户端（examples/sanguosha_client/）各自 add_subdirectory(sgs_core)，共用
# 同一份源码；整体复制本目录即可独立编译（客户端侧由 tools/sync_sgs_core.sh
# 单向同步，**禁止就地修改客户端副本**，也不得反向同步）。
#
# ★红线（方案书 2.4 ③「独立可构建的硬约束」）：
#   本文件中**禁止出现 ${PROJECT_SOURCE_DIR} 或任何依赖上层工程的变量**——
#   所有路径必须用 ${CMAKE_CURRENT_SOURCE_DIR} 相对本目录书写，保证整体复制
#   sgs_core/ 后能直接编译。
#
# ★依赖红线（方案书 2.4 ③）：sgs_core **不依赖 Qt / protobuf C++ 运行时 /
#   Boost / 框架 SDK**。允许且仅允许三项源码内嵌的第三方（方案书 2.5 A 表）：
#     · nlohmann/json（L1，官方发布版单头文件 json.hpp，MIT）
#     · protozero（L2，header-only，BSD-2-Clause）
#     · Brad Conte sha256（L2，public domain，sha256.c/.h）
#   三者均随本目录整体分发，复制即可编译。
#
# ★★测试纪律（红线）：本目录**不允许任何白盒单元测试**（不得出现 tests/
#   目录与 test 目标）。规则正确性的验收走黑盒端到端协议用例、对局事件序列
#   比对与录像回放，以及人工源码审查（见方案书 8.13 的替代验证路径）。
#
# 独立构建样例：
#   cmake -S sgs_core -B /tmp/build-sgs-core && cmake --build /tmp/build-sgs-core

cmake_minimum_required(VERSION 3.16)

# ★必须带 C：sha256 是 C 源码（protozero 为 header-only，无需编译）。
project(sgs_core LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ★插件为 MODULE 库，嵌入的第三方源码必须 PIC，否则链接报 "recompile with -fPIC"。
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# 规则库实现（GLOB_RECURSE 已递归 src/ 的子目录，如 src/proto/）。
file(GLOB_RECURSE SGS_CORE_SRCS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

# 第三方源码：sha256 为 C 源码需编译；protozero / nlohmann 为 header-only。
file(GLOB SGS_THIRD_PARTY_SRCS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sha256/*.c")

add_library(sgs_core STATIC ${SGS_CORE_SRCS} ${SGS_THIRD_PARTY_SRCS})

# 对外头文件前缀 sgs/（#include "sgs/version.h"）。
target_include_directories(sgs_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include")

# 第三方头按原路径引用（#include "nlohmann/json.hpp" / "protozero/pbf_reader.hpp"），
# 一律以 SYSTEM 方式暴露：nlohmann/json 在 -Wall -Wextra -Wpedantic 下会产出
# 模板实例化警告，本工程要求零警告，故抑制第三方头自身的告警（不抑制本工程源码）。
# ★同一目录不要既 non-SYSTEM 又 SYSTEM 地登记两次（会被去重成一次，结果不确定）。
target_include_directories(sgs_core SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/protozero")

# 隐藏可见性：sgs_core 静态链进插件 .so 后，若其符号可见会污染导出符号表
# （实测导出 6 个而非 2 个），并可能与其他插件的同名符号互相顶替。
set_target_properties(sgs_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
