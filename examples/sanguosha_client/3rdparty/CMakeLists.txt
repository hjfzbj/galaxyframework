# examples/sanguosha_client/3rdparty/CMakeLists.txt（方案书 2.6.3：add_subdirectory(3rdparty)）
#
# 本目录只放**源码内嵌**的第三方（方案书 2.5 三级选型 T3）：
#   · zlib（madler/zlib v1.3.1，inflate + crc32 + deflate 核心子集）
#   · framework_pb（框架内置消息 0x0000–0x0FFF 的手写编解码，纯 C++17 自包含）
#
# ★硬约束：不引用框架 third_party/、不 find_package 系统 zlib 包 —— 客户端要能
#   完全独立构建（方案书 12.7 / T3）。缺失即 FATAL_ERROR，禁止静默回落系统库。

# ---- zlib ----
#   ★为什么不能用 Qt 的 qCompress 替代：框架出站压缩是 gzip（RFC1952，
#     src/net/compression.cpp 用 deflateInit2(..., 15+16, ...)），
#     而 qCompress 产出 zlib 封装（RFC1950），两者字节头不同、不互通。
#     Qt 生态承担的是 QtCore/QtNetwork/QtWebSockets（事件循环/传输/WS）。
#   升级方式：替换 3rdparty/zlib/ 下同名文件即可（保持 ZLIB_VERSION 一致）。
file(GLOB SGS_ZLIB_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/zlib/*.c)
if(NOT SGS_ZLIB_SRCS)
    message(FATAL_ERROR
        "3rdparty/zlib is empty: place official madler/zlib sources there "
        "(adler32.c compress.c crc32.c deflate.c inflate.c infback.c inffast.c inftrees.c "
        "trees.c uncompr.c zutil.c + headers). System ZLIB is NOT allowed (T3).")
endif()
add_library(sgs_zlib STATIC ${SGS_ZLIB_SRCS})
target_include_directories(sgs_zlib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/zlib)
message(STATUS "[sgs_client] zlib: source-embedded (3rdparty/zlib)")

# ---- framework_pb ----
#   ★方案书 12.7 ②：框架内置消息的手写编解码薄封装。
#     纯 C++17 自包含（不依赖 Qt / protozero），构建期零 protoc、不链接 protobuf 运行时。
#     消息号与字段号以 proto/framework/*.proto 为唯一权威。
file(GLOB FRAMEWORK_PB_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/framework_pb/*.cpp)
if(NOT FRAMEWORK_PB_SRCS)
    message(FATAL_ERROR "3rdparty/framework_pb is empty (framework message codec missing)")
endif()
add_library(framework_pb STATIC ${FRAMEWORK_PB_SRCS})
target_include_directories(framework_pb PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/framework_pb)
message(STATUS "[sgs_client] framework_pb: hand-written codec (3rdparty/framework_pb)")
