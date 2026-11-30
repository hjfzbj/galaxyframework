// utils/platform/platform.hpp
//
// Platform adaptation layer (section 9.1 of server_design.md).
//
// All POSIX-only and Win32-only system calls are confined to this module.
// Upper layers call these platform-agnostic interfaces and never touch
// platform-specific headers or errno/WSAGetLastError directly. Conditional
// compilation lives here only; core business code contains no #ifdef branches
// for platforms (section 9.2).
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace galaxy::core::platform {

// Standardised network error codes. Platform-specific socket errors are
// mapped to these by map_socket_error() (section 9.1: network error code
// abstraction). Upper layers use only this enum.
enum class NetError {
    Ok = 0,
    ConnectionRefused,
    ConnectionReset,
    ConnectionAborted,
    TimedOut,
    HostUnreachable,
    NetworkUnreachable,
    AddressInUse,
    BrokenPipe,
    Unknown,
};

// Map the current platform's last socket error to the standard enum.
// Must be called immediately after the failing call (it reads errno on
// POSIX or WSAGetLastError on Windows). Upper layers never call errno or
// WSAGetLastError directly (section 9.1).
NetError map_socket_error();

// High-resolution monotonic timestamp in milliseconds, suitable for elapsed
// time / timer logic. Backed by std::chrono::steady_clock (section 3.1).
int64_t steady_now_ms();

// Wall-clock timestamp in milliseconds since epoch, for display and database
// timestamps only (never for timer/timeout logic). Backed by
// std::chrono::system_clock (section 3.1).
int64_t system_now_ms();

// Process signal handling (section 9.1): POSIX SIGINT/SIGTERM and the Windows
// console-close event are unified into a single "shutdown request" callback.
// The callback is invoked from the signal context and must only set a flag /
// post a task; it must not touch framework data directly. Install with the
// desired handler; pass nullptr to uninstall.
using ShutdownCallback = std::function<void()>;
void install_shutdown_handler(ShutdownCallback cb);

// Core dump toggle (section 9.1). enable=true requests a core dump on crash
// where the platform supports it; enable=false disables it.
void set_core_dump_enabled(bool enable);

// Raise the maximum number of open file descriptors (section 9.1). Returns
// the new soft limit actually in effect, or 0 if the platform does not
// support raising it.
int64_t raise_fd_limit(int64_t desired);

// Set the process name as seen by tools like top/ps (section 9.1). Best-effort;
// no-op where the platform does not expose it.
void set_process_name(const std::string& name);

// Console colour output (section 9.1). ANSI on POSIX and on modern Windows
// terminals (VT processing is enabled on first use, with a
// SetConsoleTextAttribute fallback for legacy consoles). Colour helpers are
// optional and degrade to no colour when the stream is not a terminal.
//
// Colour policy (industry convention for server consoles): ordinary levels
// use the terminal's default colour; only WARN/ERROR/FATAL are highlighted.
enum class ConsoleColour {
    Reset,          // terminal default (ordinary output: DEBUG/INFO)
    Red,            // ERROR
    Green,          // reserved (not used by the default level mapping)
    Yellow,         // WARN
    Grey,           // dim/dark grey (DEBUG de-emphasis)
    WhiteOnRed,     // FATAL: bold white on red background
};
void set_console_colour(ConsoleColour c);
void reset_console_colour();

// Thread-safe atomic console write: sets the colour, writes `text` to stdout
// and restores the default colour in ONE critical section, so concurrent
// writers (log thread, console-command thread, banner) can never interleave
// mid-line or leak colour onto another writer's text. When stdout is not a
// TTY the text is written without any colour escape (safe for redirection).
// Colour is skipped entirely when stdout is not an interactive terminal.
void console_write(const std::string& text,
                   ConsoleColour c = ConsoleColour::Reset);

// RAII block lock for multi-statement console output (e.g. the console
// command handler, which prints with several printf calls). Holding this lock
// keeps the whole block atomic with respect to console_write() users (the
// log thread), so a block can never be split by interleaved log lines and no
// colour can bleed into the block. Recursive: code inside the block may also
// call console_write().
class ConsoleBlock {
public:
    ConsoleBlock();
    ~ConsoleBlock();
    ConsoleBlock(const ConsoleBlock&) = delete;
    ConsoleBlock& operator=(const ConsoleBlock&) = delete;
};

// Returns true if stdout is attached to an interactive terminal (used by the
// log console sink to decide whether to emit colour / whether non-blocking
// input makes sense).
bool stdout_is_tty();

// Non-blocking console input (section 9.1). Reads a line from stdin without
// blocking the caller's event loop. Returns true and fills `out` when a full
// line is available; returns false when no input is ready. Handles platform
// newline differences (CRLF on Windows). Used by the console thread.
bool read_console_line_nonblocking(std::string& out);

// File permission helpers (section 9.1). Restrict a file's permissions to
// owner-only read/write (0600 on POSIX). Used for sensitive files such as
// the database and log files. Returns true on success.
bool restrict_file_permissions(const std::string& path);

// ---- Dynamic library loading (section 9.1: dlopen/LoadLibrary confined to
// the platform layer). Upper layers use these opaque handles and the symbol
// resolver; no #ifdef for platform-specific dl headers in business code.
// -------------------------------------------------------------------------

// Opaque handle to a loaded shared library. nullptr denotes "not loaded".
using DynamicLibraryHandle = void*;

// Load a shared library by path. Returns nullptr on failure (the caller
// should log the platform error via last_dynamic_library_error()). The
// handle must be released via unload_dynamic_library().
DynamicLibraryHandle load_dynamic_library(const std::string& path);

// Unload a previously loaded library. Passing nullptr is a no-op.
void unload_dynamic_library(DynamicLibraryHandle handle);

// Resolve a symbol name in a loaded library. Returns nullptr if the symbol
// is not found.
void* resolve_dynamic_symbol(DynamicLibraryHandle handle,
                             const std::string& symbol_name);

// Returns a human-readable description of the last dynamic-library error
// (dlerror on POSIX, GetLastError on Windows). Empty if no error.
std::string last_dynamic_library_error();

// Returns the absolute directory containing the running executable, without a
// trailing separator. Used to resolve relative config paths (e.g. the plugin
// path logic.path = "plugins/sample_cpp_plugin.so") against the executable
// location rather than the current working directory, so the server finds its
// bundled artefacts regardless of where it is launched from. Returns an empty
// string if the directory cannot be determined (POSIX readlink / Windows
// GetModuleFileName / macOS _NSGetExecutablePath all failed); callers must
// handle the empty case by falling back to the path as-is.
std::string executable_directory();

}  // namespace galaxy::core::platform
