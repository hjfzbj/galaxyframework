# libs/galaxy_client_sdk —— 客户端通信 SDK（target 名固定 gcsdk，方案书 12.7）
#
# ★与具体游戏无关：只依赖 QtCore/QtNetwork/QtWebSockets + zlib(inflate) + protozero。
# ★不包含任何三国杀业务；游戏消息（0x1000+）由 modules/game 处理。
cmake_minimum_required(VERSION 3.16)
project(gcsdk LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)

find_package(Qt5 5.15.2 REQUIRED COMPONENTS Core Network WebSockets)

file(GLOB_RECURSE GCSDK_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
# ★★同上：GalaxySession 的头文件在 include/、实现在 src/，不列入头文件就不会生成 moc
file(GLOB_RECURSE GCSDK_HDRS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h)
add_library(gcsdk STATIC ${GCSDK_SRCS} ${GCSDK_HDRS})
set_target_properties(gcsdk PROPERTIES AUTOMOC ON AUTOMOC_PATH_PREFIX ON)

# ★P-1：SDK 与业务解耦（用户明确要求：SDK 纯粹与服务端框架对接，类似 Nakama 各语言 SDK）。
#   此前多挂了 sgs_core 的三条 include 路径，而本 SDK **一个 sgs_core 头文件都不包含**
#   （已全仓扫描确认：sanguosha|sgs_|hero|pve|score|identity 零命中）。
#   挂上即构成构建层耦合：牵出独立建仓后 sgs_core 缺失会直接配置失败，
#   且让"SDK 与业务无关"在观感上不成立。故删除，只保留自身 include。
target_include_directories(gcsdk PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_link_libraries(gcsdk PUBLIC Qt5::Core Qt5::Network Qt5::WebSockets sgs_zlib framework_pb)
