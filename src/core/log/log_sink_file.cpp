// log/log_sink_file.cpp
//
// File log sink: writes formatted lines to a file, rolling it when it reaches
// max_file_size_mb and keeping at most max_roll_files rolled files. Flushes
// when the log thread calls flush() (periodically).
#include "log/log_sink.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#if defined(_WIN32)
#  include <direct.h>   // _mkdir
#else
#  include <sys/stat.h> // mkdir
#endif

#include "utils/platform/platform.hpp"

namespace galaxy::core::log {

namespace {

class FileSink : public LogSink {
public:
    explicit FileSink(const FileSinkConfig& cfg) : cfg_(cfg) {
        // Create the parent directory chain best-effort (mkdir -p style, one
        // level). The spec does not require elaborate directory creation; the
        // operator is expected to provision the logs/ directory. We still try
        // a single-level mkdir for the common "logs/" case.
        ensure_parent_dir(cfg_.path);
        file_ = std::fopen(cfg_.path.c_str(), "a");
        if (file_ != nullptr) {
            platform::restrict_file_permissions(cfg_.path);
        }
    }
    ~FileSink() override {
        if (file_ != nullptr) {
            std::fflush(file_);
            std::fclose(file_);
        }
    }

    FileSink(const FileSink&) = delete;
    FileSink& operator=(const FileSink&) = delete;

    void write(const std::string& formatted_line) override {
        if (file_ == nullptr) return;
        current_bytes_ += static_cast<int64_t>(formatted_line.size());
        std::fwrite(formatted_line.data(), 1, formatted_line.size(), file_);
        maybe_roll();
    }

    void flush() override {
        if (file_ != nullptr) std::fflush(file_);
    }

private:
    void maybe_roll() {
        int64_t max_bytes = static_cast<int64_t>(cfg_.max_file_size_mb) * 1024 * 1024;
        if (max_bytes <= 0 || current_bytes_ < max_bytes) return;

        std::fflush(file_);
        std::fclose(file_);
        file_ = nullptr;

        // Roll: server.log.{N-1} -> server.log.N, ... server.log -> server.log.1
        roll_files();

        file_ = std::fopen(cfg_.path.c_str(), "w");
        current_bytes_ = 0;
        if (file_ != nullptr) {
            platform::restrict_file_permissions(cfg_.path);
        }
    }

    void roll_files() {
        // Delete the oldest file beyond the retention limit.
        if (cfg_.max_roll_files > 0) {
            std::string oldest = cfg_.path + "." + std::to_string(cfg_.max_roll_files);
            std::remove(oldest.c_str());
        } else {
            // max_roll_files == 0: keep no rolled files; just truncate.
            return;
        }
        // Shift .{N-1} -> .N down to .1 -> .2.
        for (int i = cfg_.max_roll_files - 1; i >= 1; --i) {
            std::string src = cfg_.path + "." + std::to_string(i);
            std::string dst = cfg_.path + "." + std::to_string(i + 1);
            std::rename(src.c_str(), dst.c_str());
        }
        // Move the current file to .1.
        std::string dst = cfg_.path + ".1";
        std::rename(cfg_.path.c_str(), dst.c_str());
    }

    static void ensure_parent_dir(const std::string& path) {
        auto slash = path.find_last_of("/\\");
        if (slash == std::string::npos) return;
        std::string dir = path.substr(0, slash);
        if (dir.empty()) return;
#if defined(_WIN32)
        _mkdir(dir.c_str());
#else
        ::mkdir(dir.c_str(), 0755);
#endif
    }

    FileSinkConfig cfg_;
    std::FILE* file_ = nullptr;
    int64_t current_bytes_ = 0;
};

}  // namespace

LogSinkPtr make_file_sink(const FileSinkConfig& cfg) {
    if (!cfg.enabled) return nullptr;
    return std::unique_ptr<LogSink>(new FileSink(cfg));
}

}  // namespace galaxy::core::log
