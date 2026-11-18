# apps/sgs_headless —— 无头客户端（QCoreApplication，零 GUI 依赖）
cmake_minimum_required(VERSION 3.16)
project(sgs_headless LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)

find_package(Qt5 5.15.2 REQUIRED COMPONENTS Core Network WebSockets)

add_executable(sgs_headless main.cpp)
target_link_libraries(sgs_headless PRIVATE game gcsdk sgs_core replay
                      Qt5::Core Qt5::Network Qt5::WebSockets)

# ★本地规则数据是硬依赖（sgs_core 零 I/O，由调用方读入）：
#   · heroes_standard.json —— --dump-heroes/--dump-skills（否则恒输出 0 行）；
#   · cards_standard.json  —— AutoPlayDriver 的 Query（否则无 CardSpec，合法走子全空）。
#   把源码树路径编进二进制作为兜底，保证从任意工作目录直接运行都能加载；
#   仍可用环境变量 SGS_HERO_DB / SGS_CARD_DB 覆盖（安装布局见 install）。
file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../sgs_core/data/heroes_standard.json"
     SGS_HERO_DB_FILE)
file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../sgs_core/data/cards_standard.json"
     SGS_CARD_DB_FILE)
target_compile_definitions(sgs_headless PRIVATE
    SGS_HERO_DB_PATH="${SGS_HERO_DB_FILE}"
    SGS_CARD_DB_PATH="${SGS_CARD_DB_FILE}")
install(FILES "${SGS_HERO_DB_FILE}" "${SGS_CARD_DB_FILE}" DESTINATION bin/data)

install(TARGETS sgs_headless RUNTIME DESTINATION bin)
