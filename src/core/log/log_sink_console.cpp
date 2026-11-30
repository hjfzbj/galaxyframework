// log/log_sink_console.cpp
//
// Console log sink: writes formatted lines to stdout, optionally coloured.
//
// Colour policy (industry convention for server consoles, e.g. spdlog):
// ordinary levels use the terminal's DEFAULT colour so the console is not
// painted green/blue for routine traffic; only exceptional levels are
// highlighted:
//   DEBUG -> dim grey (de-emphasised verbosity)
//   INFO  -> default terminal colour (no colour escape at all)
//   WARN  -> yellow
//   ERROR -> red
//   FATAL -> bold white on red background
// All console output goes through platform::console_write(), which
// serialises colour-set + write + colour-reset in one critical section so
// concurrent writers (banner, console commands) can neither split a log line
// nor inherit its colour.
#include "log/log_sink.hpp"

#include "utils/platform/platform.hpp"

namespace galaxy::core::log {

namespace {

class ConsoleSink : public LogSink {
public:
    ConsoleSink(bool color) : color_(color) {}

    void write(const std::string& formatted_line) override {
        // Determine colour from the level tag embedded in the formatted line.
        // The line format is "... [LEVEL] ...". We peek at the first '[' to
        // pick a colour; this avoids threading the level through separately.
        platform::ConsoleColour c =
            color_ ? colour_for(formatted_line) : platform::ConsoleColour::Reset;
        platform::console_write(formatted_line, c);
    }

    void flush() override {
        // console_write() already flushes stdout per line; nothing to do.
    }

private:
    static platform::ConsoleColour colour_for(const std::string& line) {
        // Find the first "[LEVEL]" tag.
        auto open = line.find('[');
        if (open == std::string::npos) return platform::ConsoleColour::Reset;
        auto close = line.find(']', open);
        if (close == std::string::npos) return platform::ConsoleColour::Reset;
        std::string tag = line.substr(open + 1, close - open - 1);
        if (tag == "FATAL") return platform::ConsoleColour::WhiteOnRed;
        if (tag == "ERROR") return platform::ConsoleColour::Red;
        if (tag == "WARN")  return platform::ConsoleColour::Yellow;
        if (tag == "DEBUG") return platform::ConsoleColour::Grey;
        // INFO and anything unknown: terminal default (no colour).
        return platform::ConsoleColour::Reset;
    }

    bool color_;
};

}  // namespace

LogSinkPtr make_console_sink(bool color) {
    return std::unique_ptr<LogSink>(new ConsoleSink(color));
}

}  // namespace galaxy::core::log
