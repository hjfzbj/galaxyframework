// src/plugin_internal.hpp
//
// 插件业务层内部共享声明（方案书 2.4：src/ 是唯一引用 galaxy_plugin.h 的目录）。
//
// 本头文件只做三件事：
//   ① 保存框架 API 表指针 g_api_（全局唯一，init 内赋值、shutdown 内清空）；
//   ② 提供统一前缀 [sgs] 的日志封装（方案书 3.2 第 4 条）；
//   ③ 提供跨模块复用的小工具（galaxy_malloc 分配的字符串/字节缓冲）。
//
// 【C ABI 异常红线（方案书 2.5 第 8 条）】
//   本插件所有被框架回调的函数（钩子 / handler / 定时器）都是 extern "C" 边界，
//   任何 C++ 异常都不得越过该边界——否则框架侧无 catch，进程直接终止。
//   因此日志封装与工具函数一律 noexcept，内部不抛异常。

#ifndef SGS_PLUGIN_INTERNAL_HPP
#define SGS_PLUGIN_INTERNAL_HPP

#include "galaxy_plugin.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace sgs_plugin {

// ---------------------------------------------------------------------------
// ① 框架 API 表
// ---------------------------------------------------------------------------
// 由 galaxy_plugin_init 赋值，galaxy_plugin_shutdown 置空。
// 方案书 2.5：禁止用 shared_ptr/unique_ptr 包装，禁止 delete；
// 框架持有其生命周期，插件只保存裸指针。
extern const GalaxyAPI* g_api_;

// ---------------------------------------------------------------------------
// ② 日志封装：统一前缀 "[sgs]"
// ---------------------------------------------------------------------------
// ★框架 log 签名为 `void (*log)(int32_t level, const char* message)`：
//   只有两个参数、不支持 printf 变参，必须先把消息格式化成字符串再传 c_str()。
// ★级别：DEBUG=0 / INFO=1 / WARN=2 / ERROR=3 / FATAL=4。
//   FATAL 会 flush 后 std::abort()（退出码 134）终止进程，仅用于 fail-fast；
//   "严重但继续服务"一律用 ERROR(3)。
enum class LogLevel : int32_t {
    Debug = GALAXY_LOG_DEBUG,
    Info  = GALAXY_LOG_INFO,
    Warn  = GALAXY_LOG_WARN,
    Error = GALAXY_LOG_ERROR,
    Fatal = GALAXY_LOG_FATAL,
};

// 带 [sgs] 前缀的格式化日志。格式串语法同 printf。
// would_log 预检：避免高频路径上无谓的字符串格式化开销。
template <typename... Args>
inline void logf(LogLevel level, const char* fmt, Args&&... args) noexcept {
    const int32_t lv = static_cast<int32_t>(level);
    if (g_api_ == nullptr) {
        return;
    }
    if (g_api_->would_log != nullptr && g_api_->would_log(lv) == 0) {
        return;  // 该级别不会被记录，跳过格式化
    }
    char msg[512];
    // 前缀固定 "[sgs] "，其后拼接调用方消息。
    const int prefix_len = std::snprintf(msg, sizeof(msg), "[sgs] ");
    if (prefix_len < 0 || prefix_len >= static_cast<int>(sizeof(msg))) {
        return;
    }
    const size_t avail = sizeof(msg) - static_cast<size_t>(prefix_len);
    // 零参数时把 fmt 当作普通字符串（"%s"）处理：
    // 直接把 fmt 交给 snprintf 会触发 GCC 的 -Wformat-security
    // （"format not a string literal and no format arguments"），
    // 而本工程要求零警告。
    int n = 0;
    if constexpr (sizeof...(Args) == 0) {
        n = std::snprintf(msg + prefix_len, avail, "%s", fmt);
    } else {
        n = std::snprintf(msg + prefix_len, avail, fmt,
                          static_cast<Args&&>(args)...);
    }
    if (n < 0) {
        return;
    }
    // snprintf 以 '\0' 结尾，超长时静默截断（不追求完整，避免栈溢出）。
    g_api_->log(lv, msg);
}

// 便捷别名（语义与级别一一对应，禁止把 Fatal 当作"记完继续跑"）。
template <typename... Args>
inline void log_debug(const char* fmt, Args&&... args) noexcept {
    logf(LogLevel::Debug, fmt, static_cast<Args&&>(args)...);
}
template <typename... Args>
inline void log_info(const char* fmt, Args&&... args) noexcept {
    logf(LogLevel::Info, fmt, static_cast<Args&&>(args)...);
}
template <typename... Args>
inline void log_warn(const char* fmt, Args&&... args) noexcept {
    logf(LogLevel::Warn, fmt, static_cast<Args&&>(args)...);
}
template <typename... Args>
inline void log_error(const char* fmt, Args&&... args) noexcept {
    logf(LogLevel::Error, fmt, static_cast<Args&&>(args)...);
}
// fail-fast：调用后进程终止（框架 flush + std::abort，退出码 134）。
template <typename... Args>
inline void log_fatal(const char* fmt, Args&&... args) noexcept {
    logf(LogLevel::Fatal, fmt, static_cast<Args&&>(args)...);
}

// ---------------------------------------------------------------------------
// ③ 缓冲区工具（所有权移交框架，必须用 galaxy_malloc 分配）
// ---------------------------------------------------------------------------
// 框架对插件返回的 GalaxyBuffer / char* 一律用 galaxy_free 释放（方案书 2.5）；
// 用 new[]/malloc 会跨模块分配器不匹配，属内存破坏级错误。
inline GalaxyBuffer make_buffer(const void* data, int32_t len) noexcept {
    GalaxyBuffer b{nullptr, 0};
    if (g_api_ == nullptr || data == nullptr || len <= 0) {
        return b;
    }
    void* p = g_api_->galaxy_malloc(static_cast<size_t>(len));
    if (p == nullptr) {
        return b;
    }
    std::memcpy(p, data, static_cast<size_t>(len));
    b.data = static_cast<uint8_t*>(p);
    b.length = len;
    return b;
}

// std::string → GalaxyBuffer（不含结尾 '\0'）。
inline GalaxyBuffer make_buffer(const std::string& s) noexcept {
    return make_buffer(s.data(), static_cast<int32_t>(s.size()));
}

// 空响应（= 不回包 / 不成局，语义取决于具体回调）。
inline GalaxyBuffer make_empty_buffer() noexcept {
    return GalaxyBuffer{nullptr, 0};
}

// std::string → galaxy_malloc 分配的 C 串（含结尾 '\0'），框架用 galaxy_free 释放。
inline char* dup_cstr(const std::string& s) noexcept {
    if (g_api_ == nullptr) {
        return nullptr;
    }
    const size_t n = s.size() + 1;
    char* p = static_cast<char*>(g_api_->galaxy_malloc(n));
    if (p == nullptr) {
        return nullptr;
    }
    std::memcpy(p, s.c_str(), n);
    return p;
}

// ---------------------------------------------------------------------------
// ④ C ABI 异常边界保护宏（★方案书 2.5 第 9 条红线，全工程强制）
// ---------------------------------------------------------------------------
// 插件 .so 通过 C 函数表被框架回调，框架侧无 catch：任何 C++ 异常越过该
// 边界即 std::terminate（进程崩溃）。而插件入口大多标了 noexcept——异常
// 抛出时是**直接 terminate**，比跨越 C ABI 更致命。故每个入口外层必须包
// try/catch（noexcept 只作二道防线，语义是"绝不外泄"，不等于"内部不 catch"）。
//
// 用法：成对包裹整个函数体（不要求缩进，宏自带大括号闭合）。
//
//   GalaxyBuffer handle_x(...) noexcept {
//       SGS_TRY
//       ...业务代码...
//       SGS_CATCH_BUFFER("handle_x")
//   }
//
// 各收尾宏的"安全默认返回值"统一按 fail-closed 选取（见各宏注释），
// 且**一律记 ERROR**（异常属严重事件，不可用 DEBUG/WARN 掩盖）。
#define SGS_TRY try {
#define SGS_CATCH(tag, fallback)                                            \
    } catch (const std::exception& e) {                                      \
        log_error("%s: std::exception -> %s", tag, e.what());                \
        return fallback;                                                     \
    } catch (...) {                                                          \
        log_error("%s: unknown exception", tag);                             \
        return fallback;                                                     \
    }
// void 钩子（无返回值）：记录后直接返回。
#define SGS_CATCH_VOID(tag)                                                  \
    } catch (const std::exception& e) {                                      \
        log_error("%s: std::exception -> %s", tag, e.what());                \
        return;                                                              \
    } catch (...) {                                                          \
        log_error("%s: unknown exception", tag);                             \
        return;                                                              \
    }
// 消息 handler：返回空 buffer = 不回包（客户端超时）。宁可不回包也不能崩进程。
#define SGS_CATCH_BUFFER(tag) SGS_CATCH(tag, make_empty_buffer())
// 门禁类钩子（返回 int32_t）：fail-closed 取 0 = 拒绝。
//   例外：onBeforePlayerLeaveRoom 必须取 1 —— 拒绝会让玩家被卡在房间里。
#define SGS_CATCH_REJECT(tag) SGS_CATCH(tag, 0)
#define SGS_CATCH_ALLOW(tag)  SGS_CATCH(tag, 1)
// 返回 char*（onChatMessage / onMatchCriteriaExpand）：返回 nullptr =
// 交给框架默认行为（放行 / match all），绝不可返回未分配的内存。
#define SGS_CATCH_CSTR(tag) SGS_CATCH(tag, nullptr)
// galaxy_plugin_init：返回 nullptr → 框架报"failed to load plugin"并终止启动。
#define SGS_CATCH_HOOKS(tag) SGS_CATCH(tag, nullptr)

}  // namespace sgs_plugin

#endif  // SGS_PLUGIN_INTERNAL_HPP
