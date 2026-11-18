# modules/replay —— 录像录制/回放（sgsr v2）
# ★核心格式为纯 C++17（零 Qt 依赖），可在无 Qt 环境编译与验证。
cmake_minimum_required(VERSION 3.16)
project(replay LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)

find_package(Qt5 5.15.2 REQUIRED COMPONENTS Core)

file(GLOB_RECURSE REPLAY_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(replay STATIC ${REPLAY_SRCS})
target_include_directories(replay PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(replay PUBLIC sgs_zlib)
