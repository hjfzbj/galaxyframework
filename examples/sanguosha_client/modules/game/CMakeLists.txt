# modules/game —— 游戏业务层（GameClient / AutoPlayDriver / RoomFlowDriver）
# ★仅依赖 QtCore/Network/WebSockets：严禁 Gui/Quick/Widgets（方案书 12.4.1 红线 1）
cmake_minimum_required(VERSION 3.16)
project(game LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)

find_package(Qt5 5.15.2 REQUIRED COMPONENTS Core Network WebSockets)

file(GLOB_RECURSE GAME_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
# ★★必须把**头文件**也列入 target sources：头文件在 include/、源文件在 src/，
#   两者不同目录 —— AUTOMOC 默认只扫描"target sources 内的头"和"与 .cpp 同目录
#   的同名头"，跨目录的话 moc 根本不会生成，链接期表现为
#   undefined reference to `vtable for X` / `X::staticMetaObject` / `X::signal(...)`。
file(GLOB_RECURSE GAME_HDRS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h)
add_library(game STATIC ${GAME_SRCS} ${GAME_HDRS})
set_target_properties(game PROPERTIES AUTOMOC ON AUTOMOC_PATH_PREFIX ON)
target_include_directories(game PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/sgs_core/include)
target_link_libraries(game PUBLIC gcsdk sgs_core replay framework_pb Qt5::Core Qt5::Network Qt5::WebSockets)
