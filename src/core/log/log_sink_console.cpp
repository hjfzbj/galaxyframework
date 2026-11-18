// log/log_sink_console.cpp
//
// Console log sink: writes formatted lines to stdout, optionally coloured.
#include "log/log_sink.hpp"

#include <cstdio>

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
        if (color_) {
            platform::ConsoleColour c = colour_for(formatted_line);
            if (c != platform::ConsoleColour::Reset) {
                platform::set_console_colour(c);
            }
        }
        std::fputs(formatted_line.c_str(), stdout);
        if (color_) {
            platform::reset_console_colour();
        }
    }

    void flush() override { std::fflush(stdout); }

private:
    static platform::ConsoleColour colour_for(const std::string& line) {
        // Find the first "[LEVEL]" tag.
        auto open = line.find('[');
        if (open == std::string::npos) return platform::ConsoleColour::Reset;
        auto close = line.find(']', open);
        if (close == std::string::npos) return platform::ConsoleColour::Reset;
        std::string tag = line.substr(open + 1, close - open - 1);
        if (tag == "ERROR" || tag == "FATAL") return platform::ConsoleColour::Red;
        if (tag == "WARN") return platform::ConsoleColour::Yellow;
        if (tag == "INFO") return platform::ConsoleColour::Green;
        if (tag == "DEBUG") return platform::ConsoleColour::Grey;
        return platform::ConsoleColour::Reset;
    }

    bool color_;
};

}  // namespace

LogSinkPtr make_console_sink(bool color) {
    return std::unique_ptr<LogSink>(new ConsoleSink(color));
}

}  // namespace galaxy::core::log
