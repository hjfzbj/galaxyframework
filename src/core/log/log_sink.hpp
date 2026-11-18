// log/log_sink.hpp
//
// Abstract log sink interface (section 7 of server_design.md).
//
// A Logger owns a list of sinks (console, file). The log thread drains the
// MPSC queue, formats each record, and forwards the formatted string to every
// registered sink. Sinks are invoked only from the single log thread, so they
// need not be thread-safe.
#pragma once

#include <memory>
#include <string>

namespace galaxy::core::log {

struct LogRecord;  // forward declaration, defined in logger.hpp

// Abstract sink. Implementations write a formatted log line to a backend.
class LogSink {
public:
    virtual ~LogSink() = default;
    // Write one already-formatted log line (including trailing newline).
    virtual void write(const std::string& formatted_line) = 0;
    // Flush the underlying backend (called periodically by the log thread).
    virtual void flush() {}
};

using LogSinkPtr = std::unique_ptr<LogSink>;

// Factories for the built-in sinks (defined in log_sink_console.cpp and
// log_sink_file.cpp). Kept here so the Logger can construct them from config
// without depending on the concrete classes in its header.
//
// Console sink: optional colour output. The caller is responsible for gating
// on the "enabled" config flag (Logger::start only calls this when console
// is enabled).
LogSinkPtr make_console_sink(bool color);

// File sink: rolls the file when it reaches max_file_size_mb, keeps at most
// max_roll_files old files, and flushes at least every flush_interval_sec.
// Returns nullptr if disabled (no file is created).
struct FileSinkConfig {
    bool enabled = true;
    std::string path = "logs/server.log";
    int max_file_size_mb = 10;
    int max_roll_files = 5;
    int flush_interval_sec = 3;
};
LogSinkPtr make_file_sink(const FileSinkConfig& cfg);

}  // namespace galaxy::core::log
