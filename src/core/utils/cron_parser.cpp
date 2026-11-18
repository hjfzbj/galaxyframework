// utils/cron_parser.cpp
//
// Cron expression parser and next-trigger iterator. Each of the 5 fields is
// parsed into a std::bitset<64> (big enough for the widest field, minute at
// 0..59). The iterator walks minute-by-minute in LOCAL time from the minute
// boundary following `from_timestamp_ms` and returns the first minute where
// all five field bitsets match. Input and output are both Unix epoch
// milliseconds (time-zone independent); only the field matching is local.
#include "utils/cron_parser.hpp"

#include <bitset>
#include <ctime>
#include <sstream>
#include <string>

namespace galaxy::core::utils {

namespace {

// Parse a non-empty decimal integer token in [min, max]. Returns true and sets
// `out` on success; false on malformed digits or out-of-range values. The
// per-digit bound check also guards against overflow for the tiny ranges used
// by cron fields.
bool parse_int(const std::string& s, int min, int max, int& out) {
    if (s.empty()) return false;
    long val = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
        if (val > max) return false;
    }
    if (val < min) return false;
    out = static_cast<int>(val);
    return true;
}

// Parse a single cron term (one comma component of a field) into `bits`.
// Handles "/N" step, "A-B" range, "A-B/N" stepped range, "*" wildcard, and
// single values. "A/N" means A..max step N (Vixie cron semantics); a bare "A"
// with no step is just the single value A. Returns false on any malformed
// token or out-of-range value.
bool parse_term(const std::string& term, int min, int max,
                std::bitset<64>& bits) {
    std::string base = term;
    int step = 1;
    bool has_step = false;
    const std::size_t slash = term.find('/');
    if (slash != std::string::npos) {
        base = term.substr(0, slash);
        const std::string step_str = term.substr(slash + 1);
        int s = 0;
        // Step must be a positive integer; the loose upper bound of 1000 is
        // far larger than any cron field width and prevents absurd values.
        if (!parse_int(step_str, 1, 1000, s)) return false;
        step = s;
        has_step = true;
    }

    int lo = 0;
    int hi = 0;
    const std::size_t dash = base.find('-');
    if (dash != std::string::npos) {
        const std::string lo_str = base.substr(0, dash);
        const std::string hi_str = base.substr(dash + 1);
        if (lo_str.empty() || hi_str.empty()) return false;
        if (!parse_int(lo_str, min, max, lo)) return false;
        if (!parse_int(hi_str, min, max, hi)) return false;
        if (lo > hi) return false;
    } else if (base == "*") {
        lo = min;
        hi = max;
    } else {
        int v = 0;
        if (!parse_int(base, min, max, v)) return false;
        lo = v;
        // "A/N": from A to the field max, stepping by N. A bare "A" (no step)
        // selects only the single value A.
        hi = has_step ? max : v;
    }

    for (int v = lo; v <= hi; v += step) {
        bits.set(static_cast<std::size_t>(v));
    }
    return true;
}

// Parse a full cron field (comma-separated terms) into `bits`. Returns false
// on any malformed term, an empty term (leading/trailing/double comma), or an
// out-of-range value.
bool parse_field(const std::string& field, int min, int max,
                 std::bitset<64>& bits) {
    if (field.empty()) return false;
    std::size_t start = 0;
    while (true) {
        const std::size_t comma = field.find(',', start);
        const std::string term = (comma == std::string::npos)
            ? field.substr(start)
            : field.substr(start, comma - start);
        if (term.empty()) return false;
        if (!parse_term(term, min, max, bits)) return false;
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return true;
}

// Convert a time_t to a broken-down std::tm in the process LOCAL time zone.
// The platform-specific localtime_r / localtime_s call is confined to this
// helper (a localized cron concern; the broader platform adaptation lives in
// utils/platform).
//
// ★时区口径（全框架统一，见 docs/server_design.md §3.1 与 §日志输出）：
//   -“对内”（时间值）：一律 Unix epoch（system_clock 毫秒），与时区无关，
//     不得做任何时区转换；
//   -“对外”（给人看 / 给人配）：一律本地时间——日志时间戳、启动 banner、
//     cron 表达式均按本地时区渲染/解析。
//   cron 采用本地时间符合标准 UNIX crontab 语义，也消除了“日志显示 19:00、
//   配置里却要写 11 点”的认知割裂（此前 cron 为 UTC 是遗留的不一致）。
std::tm to_local_tm(std::time_t t) {
    std::tm tm{};
#if defined(_WIN32)
    (void)localtime_s(&tm, &t);
#else
    (void)localtime_r(&t, &tm);
#endif
    return tm;
}

}  // namespace

std::int64_t get_next_cron_time(const std::string& cron_expr,
                                std::int64_t from_timestamp_ms) {
    // Split into exactly 5 whitespace-separated fields. Fewer or more than 5
    // (e.g. a 6-field "seconds" cron) is invalid.
    std::istringstream iss(cron_expr);
    std::string fields[5];
    for (int i = 0; i < 5; ++i) {
        if (!(iss >> fields[i])) {
            return 0;  // fewer than 5 fields
        }
    }
    std::string extra;
    if (iss >> extra) {
        return 0;  // more than 5 fields
    }

    std::bitset<64> minute_bits;
    std::bitset<64> hour_bits;
    std::bitset<64> day_bits;
    std::bitset<64> month_bits;
    std::bitset<64> weekday_bits;

    if (!parse_field(fields[0], 0, 59, minute_bits)) return 0;
    if (!parse_field(fields[1], 0, 23, hour_bits)) return 0;
    if (!parse_field(fields[2], 1, 31, day_bits)) return 0;
    if (!parse_field(fields[3], 1, 12, month_bits)) return 0;
    if (!parse_field(fields[4], 0, 7, weekday_bits)) return 0;

    // Cron weekday 7 denotes Sunday, identical to 0; fold bit 7 into bit 0 so
    // the match against tm_wday (0=Sunday..6=Saturday) is uniform.
    if (weekday_bits.test(7)) {
        weekday_bits.set(0);
    }

    // Begin searching at the whole-minute boundary strictly after the minute
    // containing from_timestamp_ms. This guarantees that when from_timestamp_ms
    // is exactly on a trigger boundary the following trigger is returned.
    // （epoch 分钟边界与本地分钟的对齐：所有现实时区的偏移量都是整分钟，
    //   故按 epoch 取整得到的边界必然落在本地时间的整分钟上。）
    const std::int64_t minute_ms = 60000;
    const std::int64_t start_ms =
        (from_timestamp_ms / minute_ms) * minute_ms + minute_ms;
    std::time_t t = static_cast<std::time_t>(start_ms / 1000);

    // Cap the search at ~1 year of minutes so impossible schedules (e.g.
    // Feb 30) terminate and return 0 instead of looping forever.
    const std::int64_t max_iterations = 366LL * 24 * 60;
    for (std::int64_t step = 0; step < max_iterations; ++step) {
        const std::tm tm = to_local_tm(t);
        if (minute_bits[static_cast<std::size_t>(tm.tm_min)] &&
            hour_bits[static_cast<std::size_t>(tm.tm_hour)] &&
            day_bits[static_cast<std::size_t>(tm.tm_mday)] &&
            month_bits[static_cast<std::size_t>(tm.tm_mon + 1)] &&
            weekday_bits[static_cast<std::size_t>(tm.tm_wday)]) {
            return static_cast<std::int64_t>(t) * 1000;
        }
        t += 60;  // 前进一个真实分钟（60 秒）。
        // ★夏令时（DST）说明：本函数保持“纯函数”语义（无跨调用状态），
        //   在实行夏令时的时区存在已知边界行为——
        //   - 春季拨快：被跳过的本地小时（如 02:00-02:59）内不存在对应本地
        //     时刻，该日这一小时的任务不会触发（与部分 cron 实现的“在跳变点
        //     补跑一次”不同，本实现按“本地时刻不存在即不触发”处理）；
        //   - 秋季拨慢：重复的本地小时（如 01:00-01:59 出现两次）会在两次
        //     真实时刻各匹配一次，即该小时的任务可能触发两次。
        //   部署在中国（UTC+8，无夏令时）及绝大多数无 DST 地区不受影响；
        //   若将来需在 DST 地区严格避免上述边界，应引入时区数据库（如 IANA
        //   tzdb / C++20 chrono::time_zone）按绝对时刻重算，而非在此处加状态。
    }
    return 0;
}

}  // namespace galaxy::core::utils
