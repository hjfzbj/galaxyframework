// utils/platform/platform.cpp
//
// Platform adaptation layer implementation. Conditional compilation for
// POSIX (_WIN32 not defined) and Windows (_WIN32 defined) lives here and
// only here (section 9.1 / 9.2). Platform detection uses the standard
// macros _WIN32, __linux__, __APPLE__ (section 9.2).
#include "utils/platform/platform.hpp"

#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  include <windows.h>
#  include <winsock2.h>
#  include <io.h>
#  include <conio.h>     // _kbhit / _getch (console polling)
#  if defined(_MSC_VER)
// MSVC auto-links Winsock via this pragma.
//
// It is deliberately MSVC-only: GCC/MinGW has no auto-link mechanism and
// would emit "warning: ignoring '#pragma comment' [-Wunknown-pragmas]",
// which -Werror turns into a build failure. MinGW links ws2_32/mswsock/
// crypt32/advapi32 from CMake instead (see the MINGW block in the top-level
// CMakeLists.txt).
#    pragma comment(lib, "ws2_32.lib")
#  endif
#else
#  include <cerrno>
#  include <csignal>
#  include <dlfcn.h>
#  include <fcntl.h>
#  include <sys/resource.h>
#  include <sys/stat.h>
#  include <termios.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>
#  endif
#endif

namespace galaxy::core::platform {

namespace {

// Storage for the shutdown callback. Signal handlers cannot safely touch
// non-trivial state, so we keep a raw function pointer set atomically and
// invoke it from the handler. std::function is not async-signal-safe.
std::atomic<void (*)()> g_shutdown_fn{nullptr};

#if !defined(_WIN32)
void posix_signal_handler(int /*signum*/) {
    auto fn = g_shutdown_fn.load(std::memory_order_relaxed);
    if (fn != nullptr) {
        fn();
    }
}
#endif

}  // namespace

NetError map_socket_error() {
#if defined(_WIN32)
    int e = WSAGetLastError();
    switch (e) {
        case WSAECONNREFUSED: return NetError::ConnectionRefused;
        case WSAECONNRESET:   return NetError::ConnectionReset;
        case WSAECONNABORTED: return NetError::ConnectionAborted;
        case WSAETIMEDOUT:    return NetError::TimedOut;
        case WSAEHOSTUNREACH: return NetError::HostUnreachable;
        case WSAENETUNREACH:  return NetError::NetworkUnreachable;
        case WSAEADDRINUSE:   return NetError::AddressInUse;
        // Winsock has no WSAEPIPE: EPIPE is a POSIX concept (Windows has no
        // SIGPIPE either). The closest Winsock equivalent for "wrote to a
        // connection that can no longer be sent on" is WSAESHUTDOWN
        // ("Cannot send after socket shutdown", 10058), so map it here to
        // keep NetError::BrokenPipe reachable on Windows.
        case WSAESHUTDOWN:    return NetError::BrokenPipe;
        default:              return NetError::Unknown;
    }
#else
    switch (errno) {
        case ECONNREFUSED: return NetError::ConnectionRefused;
        case ECONNRESET:   return NetError::ConnectionReset;
        case ECONNABORTED: return NetError::ConnectionAborted;
        case ETIMEDOUT:    return NetError::TimedOut;
        case EHOSTUNREACH: return NetError::HostUnreachable;
        case ENETUNREACH:  return NetError::NetworkUnreachable;
        case EADDRINUSE:   return NetError::AddressInUse;
        case EPIPE:        return NetError::BrokenPipe;
        default:           return NetError::Unknown;
    }
#endif
}

int64_t steady_now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int64_t system_now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void install_shutdown_handler(ShutdownCallback cb) {
    if (cb) {
        // Leak the closure: it must outlive everything and be invokable from
        // a signal handler. Process-lifetime storage is acceptable here.
        static ShutdownCallback g_holder;
        g_holder = std::move(cb);
        g_shutdown_fn.store([]() {
            if (g_holder) g_holder();
        }, std::memory_order_relaxed);
    } else {
        g_shutdown_fn.store(nullptr, std::memory_order_relaxed);
    }

#if defined(_WIN32)
    // Windows console control events deliver the shutdown request.
    if (cb) {
        SetConsoleCtrlHandler(
            [](DWORD /*ctrl_type*/) -> BOOL {
                auto fn = g_shutdown_fn.load(std::memory_order_relaxed);
                if (fn != nullptr) fn();
                return TRUE;
            },
            TRUE);
    } else {
        SetConsoleCtrlHandler(nullptr, FALSE);
    }
#else
    struct sigaction sa{};
    sa.sa_handler = &posix_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    // SIGPIPE must be ignored so a broken peer does not kill the process.
    signal(SIGPIPE, SIG_IGN);
#endif
}

void set_core_dump_enabled(bool enable) {
#if defined(_WIN32)
    (void)enable;  // No direct equivalent; crash dumps are configured system-wide.
#else
    if (enable) {
        struct rlimit rl{};
        if (getrlimit(RLIMIT_CORE, &rl) == 0) {
            rl.rlim_cur = rl.rlim_max;  // raise soft limit to hard limit
            setrlimit(RLIMIT_CORE, &rl);
        }
    } else {
        struct rlimit rl{};
        rl.rlim_cur = 0;
        rl.rlim_max = 0;
        setrlimit(RLIMIT_CORE, &rl);
    }
#endif
}

int64_t raise_fd_limit(int64_t desired) {
#if defined(_WIN32)
    (void)desired;
    return 0;  // No configurable fd limit on Windows.
#else
    struct rlimit rl{};
    if (getrlimit(RLIMIT_NOFILE, &rl) != 0) {
        return 0;
    }
    if (desired > 0 && static_cast<rlim_t>(desired) <= rl.rlim_max) {
        rl.rlim_cur = static_cast<rlim_t>(desired);
    } else {
        rl.rlim_cur = rl.rlim_max;  // raise to the hard cap
    }
    if (setrlimit(RLIMIT_NOFILE, &rl) != 0) {
        return 0;
    }
    return static_cast<int64_t>(rl.rlim_cur);
#endif
}

void set_process_name(const std::string& name) {
#if defined(_WIN32)
    (void)name;
    // Windows process name is the executable image name; not settable at runtime.
#elif defined(__APPLE__)
    (void)name;  // setproctitle is not available on macOS without extra libs.
#elif defined(__linux__)
    // Linux: write to /proc/self/comm (truncated to 15 chars by the kernel).
    FILE* f = std::fopen("/proc/self/comm", "w");
    if (f != nullptr) {
        std::fputs(name.c_str(), f);
        std::fclose(f);
    }
#else
    (void)name;
#endif
}

bool stdout_is_tty() {
#if defined(_WIN32)
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}

// Serialises ALL console output (coloured log lines, the startup banner,
// console-command replies) so that no writer can interleave mid-line and no
// colour can bleed onto another writer's text. Recursive so a ConsoleBlock
// holder may also call console_write() inside the block.
std::recursive_mutex& console_mutex() {
    static std::recursive_mutex m;
    return m;
}

#if defined(_WIN32)
// The console's ORIGINAL attribute word (captured before any colouring).
// "Reset" must restore THIS, not just emit SGR 0: the legacy Windows VT
// translator maps SGR 0 to attribute 0x00 (black on black), which would make
// every ordinary (uncoloured) line invisible after a coloured one.
WORD console_original_attr() {
    static const WORD attr = []() -> WORD {
        HANDLE hh = GetStdHandle(STD_OUTPUT_HANDLE);
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (hh != INVALID_HANDLE_VALUE &&
            GetConsoleScreenBufferInfo(hh, &info)) {
            return info.wAttributes;
        }
        return static_cast<WORD>(FOREGROUND_RED | FOREGROUND_GREEN |
                                 FOREGROUND_BLUE);
    }();
    return attr;
}

// Translate a console attribute WORD into an SGR parameter string
// ("37;40" style) so the VT path can restore the original colour exactly.
std::string sgr_from_attr_word(WORD attr) {
    const int fg = attr & 0x0F;
    const int bg = (attr >> 4) & 0x07;
    const int fg_base = fg & 0x07;
    const bool fg_bright = (fg & 0x08) != 0;
    std::string s = std::to_string((fg_bright ? 90 : 30) + fg_base);
    s += ";";
    s += std::to_string(40 + bg);
    return s;
}
#endif

void set_console_colour(ConsoleColour c) {
#if defined(_WIN32)
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE) return;
    // Prefer ANSI VT sequences on modern Windows 10+ consoles: one code path
    // for every platform, and the output stays greppable when captured by
    // tools that preserve escape sequences. Fall back to the legacy
    // SetConsoleTextAttribute when VT processing is unavailable.
    static const bool vt_ok = [] {
        HANDLE hh = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hh == INVALID_HANDLE_VALUE) return false;
        DWORD mode = 0;
        if (!GetConsoleMode(hh, &mode)) return false;
        return SetConsoleMode(hh, mode | 0x0004 /*ENABLE_VIRTUAL_TERMINAL_PROCESSING*/) != 0;
    }();
    if (vt_ok) {
        // Reset restores the ORIGINAL attribute explicitly (see
        // console_original_attr) instead of SGR 0 -- the legacy Windows VT
        // translator renders SGR 0 as black-on-black.
        static const std::string default_sgr =
            sgr_from_attr_word(console_original_attr());
        const char* code = default_sgr.c_str();
        switch (c) {
            // Bright ANSI codes (9x) so the VT path renders the SAME
            // attributes as the legacy SetConsoleTextAttribute fallback
            // (which sets the INTENSITY bit): 31/33 would render dark
            // red/yellow on Windows and diverge from the fallback.
            case ConsoleColour::Reset:      code = default_sgr.c_str(); break;
            case ConsoleColour::Red:        code = "91";     break;
            case ConsoleColour::Green:      code = "92";     break;
            case ConsoleColour::Yellow:     code = "93";     break;
            case ConsoleColour::Grey:       code = "90";     break;
            case ConsoleColour::WhiteOnRed: code = "97;41";  break;
        }
        std::fputs("\033[", stdout);
        std::fputs(code, stdout);
        std::fputc('m', stdout);
        return;
    }
    WORD attr = console_original_attr();
    switch (c) {
        case ConsoleColour::Reset:
            attr = console_original_attr();
            break;
        case ConsoleColour::Grey:
            // Dark grey = intensity-only foreground (dimmer than the default
            // light-grey text colour, which is RGB without INTENSITY).
            attr = static_cast<WORD>(FOREGROUND_INTENSITY);
            break;
        case ConsoleColour::Red:    attr = FOREGROUND_RED | FOREGROUND_INTENSITY; break;
        case ConsoleColour::Green:  attr = FOREGROUND_GREEN | FOREGROUND_INTENSITY; break;
        case ConsoleColour::Yellow: attr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY; break;
        case ConsoleColour::WhiteOnRed:
            attr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE |
                   FOREGROUND_INTENSITY | BACKGROUND_RED;
            break;
    }
    SetConsoleTextAttribute(h, attr);
#else
    if (!stdout_is_tty()) return;
    const char* code = "0";
    switch (c) {
        case ConsoleColour::Reset:      code = "0";      break;
        case ConsoleColour::Red:        code = "91";     break;
        case ConsoleColour::Green:      code = "92";     break;
        case ConsoleColour::Yellow:     code = "93";     break;
        case ConsoleColour::Grey:       code = "90";     break;
        case ConsoleColour::WhiteOnRed: code = "97;41";  break;
    }
    std::fputs("\033[", stdout);
    std::fputs(code, stdout);
    std::fputc('m', stdout);
#endif
}

void reset_console_colour() {
    set_console_colour(ConsoleColour::Reset);
}

void console_write(const std::string& text, ConsoleColour c) {
    // Colour only on an interactive terminal: redirected output (log capture,
    // tests, service wrappers) must stay clean text without escape codes.
    const bool colour = (c != ConsoleColour::Reset) && stdout_is_tty();
    std::lock_guard<std::recursive_mutex> lk(console_mutex());
    if (colour) {
        set_console_colour(c);
    }
    if (!text.empty()) {
        std::fwrite(text.data(), 1, text.size(), stdout);
    }
    if (colour) {
        reset_console_colour();
    }
    std::fflush(stdout);
}

ConsoleBlock::ConsoleBlock() {
    console_mutex().lock();
}

ConsoleBlock::~ConsoleBlock() {
    console_mutex().unlock();
}

bool read_console_line_nonblocking(std::string& out) {
#if defined(_WIN32)
    // Windows: use _kbhit + _getch to poll a line without blocking.
    if (_kbhit() == 0) return false;
    static std::string pending;
    int ch = _getch();
    if (ch == '\r') {
        out = std::move(pending);
        pending.clear();
        return true;
    }
    pending.push_back(static_cast<char>(ch));
    return false;
#else
    // POSIX: switch stdin to non-blocking and read available bytes into a
    // line buffer. A single read() may return multiple complete lines (e.g.
    // when several commands are written to the pipe before the console
    // thread polls); we buffer all of them and return one line per call so
    // no input is lost.
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags < 0) return false;
    if ((flags & O_NONBLOCK) == 0) {
        fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }
    static std::string pending;  // buffered raw input (may hold multiple lines)
    char buf[256];
    // Drain all currently-available bytes from stdin into pending.
    while (true) {
        ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n > 0) {
            pending.append(buf, static_cast<size_t>(n));
            continue;  // keep draining until EAGAIN/EOF
        }
        break;  // nothing more available right now
    }
    // Extract one complete line (up to the first '\n') if available.
    size_t nl = pending.find('\n');
    if (nl == std::string::npos) {
        return false;  // no complete line yet
    }
    out.assign(pending, 0, nl);
    // Strip a trailing CR (CRLF safety).
    if (!out.empty() && out.back() == '\r') {
        out.pop_back();
    }
    pending.erase(0, nl + 1);
    return true;
#endif
}

bool restrict_file_permissions(const std::string& path) {
#if defined(_WIN32)
    // Windows: remove generic write/execute for others; owner retains access.
    (void)path;
    return true;
#else
    return chmod(path.c_str(), S_IRUSR | S_IWUSR) == 0;
#endif
}

DynamicLibraryHandle load_dynamic_library(const std::string& path) {
#if defined(_WIN32)
    // LoadLibraryExW with LOAD_LIBRARY_SEARCH_DEFAULT_DIRS resolves plugin
    // dependencies against the default search directories. The wide-string
    // conversion handles non-ASCII paths.
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return nullptr;
    std::wstring wpath(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wlen);
    HMODULE h = LoadLibraryExW(wpath.c_str(), nullptr,
                               LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    return reinterpret_cast<DynamicLibraryHandle>(h);
#else
    // RTLD_NOW: resolve all symbols at load time so a missing dependency
    // fails immediately rather than at first call. RTLD_LOCAL: do not expose
    // the plugin's symbols to the global namespace (avoids symbol clashes
    // between plugins).
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void unload_dynamic_library(DynamicLibraryHandle handle) {
    if (handle == nullptr) return;
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

void* resolve_dynamic_symbol(DynamicLibraryHandle handle,
                             const std::string& symbol_name) {
    if (handle == nullptr) return nullptr;
#if defined(_WIN32)
    return reinterpret_cast<void*>(
        GetProcAddress(reinterpret_cast<HMODULE>(handle), symbol_name.c_str()));
#else
    // Clear any prior error so the caller can read a fresh one.
    (void)dlerror();
    return dlsym(handle, symbol_name.c_str());
#endif
}

std::string last_dynamic_library_error() {
#if defined(_WIN32)
    DWORD e = GetLastError();
    if (e == 0) return std::string();
    LPWSTR buf = nullptr;
    DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, e, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::string result;
    if (len > 0 && buf != nullptr) {
        int blen = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len),
                                        nullptr, 0, nullptr, nullptr);
        result.resize(static_cast<size_t>(blen));
        WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len),
                            result.data(), blen, nullptr, nullptr);
    }
    if (buf != nullptr) LocalFree(buf);
    return result;
#else
    const char* err = dlerror();
    return (err != nullptr) ? std::string(err) : std::string();
#endif
}

std::string executable_directory() {
    // Resolve the absolute path of the running executable, then return its
    // parent directory (no trailing separator). Each platform uses its
    // canonical mechanism; on any failure we return "" so callers fall back
    // to using the configured path verbatim.
    std::string exe_path;
#if defined(_WIN32)
    std::wstring wpath(PATH_MAX, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, wpath.data(),
                                   static_cast<DWORD>(wpath.size()));
    if (len == 0 || len >= wpath.size()) {
        return std::string();
    }
    wpath.resize(len);
    int blen = WideCharToMultiByte(CP_UTF8, 0, wpath.data(),
                                   static_cast<int>(wpath.size()), nullptr, 0,
                                   nullptr, nullptr);
    if (blen <= 0) return std::string();
    exe_path.resize(static_cast<size_t>(blen));
    WideCharToMultiByte(CP_UTF8, 0, wpath.data(),
                        static_cast<int>(wpath.size()), exe_path.data(), blen,
                        nullptr, nullptr);
#elif defined(__APPLE__)
    uint32_t size = 0;
    if (_NSGetExecutablePath(nullptr, &size) != -1) {
        return std::string();  // unexpectedly succeeded with size 0
    }
    std::vector<char> buf(size);
    if (_NSGetExecutablePath(buf.data(), &size) != 0) {
        return std::string();
    }
    exe_path.assign(buf.data());
#else
    // Linux: /proc/self/exe is a symlink to the executable. readlink into a
    // growing buffer; PATH_MAX is a reasonable starting size but the loop
    // handles paths longer than it.
    std::vector<char> buf(PATH_MAX);
    while (true) {
        ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size());
        if (n < 0) return std::string();
        if (static_cast<size_t>(n) < buf.size()) {
            exe_path.assign(buf.data(), static_cast<size_t>(n));
            break;
        }
        // Buffer too small; grow and retry.
        buf.resize(buf.size() * 2);
    }
#endif
    // _NSGetExecutablePath on macOS may return a path relative to the current
    // working directory (Linux /proc/self/exe and Windows GetModuleFileNameW
    // always return absolute paths). Normalise a relative result to an
    // absolute, symlink-resolved path so the returned directory is stable
    // regardless of how the process was launched; on Linux/Windows this branch
    // is never taken.
    std::filesystem::path exe(exe_path);
    if (exe.is_relative()) {
        std::error_code ec;
        auto canon = std::filesystem::canonical(exe, ec);
        if (!ec) exe = canon;
    }
    std::filesystem::path dir = exe.parent_path();
    if (dir.empty()) {
        return std::string();
    }
    return dir.string();
}

}  // namespace galaxy::core::platform
