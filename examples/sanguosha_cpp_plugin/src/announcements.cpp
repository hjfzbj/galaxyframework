// src/announcements.cpp
// 公告表实现：JSON 加载 + ISO8601 转换 + 生效列表 + revision 语义。

#include "announcements.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include "nlohmann/json.hpp"
#include "sgs/utf8.h"

namespace sgs_plugin {

namespace {

// Howard Hinnant 的 civil→days 算法：不依赖时区数据库，跨平台结果一致。
int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy =
        (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + static_cast<unsigned>(d) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool all_digits(const std::string& s, std::size_t pos, std::size_t n) {
    if (pos + n > s.size()) return false;
    for (std::size_t i = 0; i < n; ++i) {
        if (s[pos + i] < '0' || s[pos + i] > '9') return false;
    }
    return true;
}

int parse_int(const std::string& s, std::size_t pos, std::size_t n) {
    int v = 0;
    for (std::size_t i = 0; i < n; ++i) {
        v = v * 10 + (s[pos + i] - '0');
    }
    return v;
}

// 把字符串按**码点**截断（方案书 6.2 第 8 条：截断必须落在 codepoint 边界，
// 保证下发的始终是合法 UTF-8，不会把多字节序列切一半）。
std::string truncate_codepoints(const std::string& in, std::size_t max_cps,
                                bool* truncated) {
    std::vector<sgs::CodePoint> cps;
    if (!sgs::utf8_decode(in, &cps)) {
        // 非法 UTF-8：无法按码点截断，退化为按字节截断并标记。
        if (in.size() > max_cps) {
            if (truncated) *truncated = true;
            return in.substr(0, max_cps);
        }
        return in;
    }
    if (cps.size() <= max_cps) return in;
    if (truncated) *truncated = true;
    cps.resize(max_cps);
    std::string out;
    if (!sgs::utf8_encode(cps, &out)) {
        return in.substr(0, max_cps);  // 极端情况再退化
    }
    return out;
}

}  // namespace

bool parse_iso8601_ms(const std::string& text, int64_t* out_ms) {
    if (out_ms == nullptr) return false;
    *out_ms = 0;

    // 最短形态：YYYY-MM-DDTHH:MM:SS = 19 字符
    if (text.size() < 19) return false;
    if (!all_digits(text, 0, 4)) return false;
    if (text[4] != '-') return false;
    if (!all_digits(text, 5, 2)) return false;
    if (text[7] != '-') return false;
    if (!all_digits(text, 8, 2)) return false;
    // 日期与时间之间允许 'T' 或空格
    if (text[10] != 'T' && text[10] != ' ') return false;
    if (!all_digits(text, 11, 2)) return false;
    if (text[13] != ':') return false;
    if (!all_digits(text, 14, 2)) return false;
    if (text[16] != ':') return false;
    if (!all_digits(text, 17, 2)) return false;

    const int year = parse_int(text, 0, 4);
    const unsigned month = static_cast<unsigned>(parse_int(text, 5, 2));
    const unsigned day = static_cast<unsigned>(parse_int(text, 8, 2));
    const int hour = parse_int(text, 11, 2);
    const int minute = parse_int(text, 14, 2);
    const int second = parse_int(text, 17, 2);

    if (month < 1 || month > 12 || day < 1 || day > 31) return false;
    if (hour > 23 || minute > 59 || second > 60) return false;  // 60=闰秒

    std::size_t pos = 19;
    int64_t millis = 0;

    // 可选小数秒
    if (pos < text.size() && (text[pos] == '.' || text[pos] == ',')) {
        ++pos;
        std::size_t start = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        std::size_t n = pos - start;
        if (n == 0) return false;
        // 只取前 3 位作为毫秒，其余忽略
        int m = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            m = m * 10 + (i < n ? (text[start + i] - '0') : 0);
        }
        millis = m;
    }

    // 时区部分
    bool has_zone = false;
    int zone_offset_sec = 0;  // 字符串所声明的偏移（秒），东为正
    if (pos < text.size() && (text[pos] == 'Z' || text[pos] == 'z')) {
        has_zone = true;
        zone_offset_sec = 0;
        ++pos;
    } else if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        const int sign = (text[pos] == '+') ? 1 : -1;
        ++pos;
        int zh = 0, zm = 0;
        if (pos + 5 <= text.size() && all_digits(text, pos, 2) &&
            text[pos + 2] == ':' && all_digits(text, pos + 3, 2)) {
            zh = parse_int(text, pos, 2);
            zm = parse_int(text, pos + 3, 2);
            pos += 5;
        } else if (pos + 4 <= text.size() && all_digits(text, pos, 4)) {
            zh = parse_int(text, pos, 2);
            zm = parse_int(text, pos + 2, 2);
            pos += 4;
        } else if (pos + 2 <= text.size() && all_digits(text, pos, 2)) {
            zh = parse_int(text, pos, 2);
            zm = 0;
            pos += 2;
        } else {
            return false;
        }
        if (zh > 23 || zm > 59) return false;
        zone_offset_sec = sign * (zh * 3600 + zm * 60);
        has_zone = true;
    }

    if (pos != text.size()) return false;  // 尾部有无法识别的残留

    int64_t epoch_sec;
    if (has_zone) {
        // 显式时区：用 civil→days 直接算 UTC 秒，再减去声明的偏移。
        epoch_sec = days_from_civil(year, month, day) * 86400 +
                    hour * 3600 + minute * 60 + second - zone_offset_sec;
    } else {
        // 无时区：按**本地时间**解释（方案书 2.5 第 6 条"对外本地"）。
        std::tm tm{};
        tm.tm_year = year - 1900;
        tm.tm_mon = static_cast<int>(month) - 1;
        tm.tm_mday = static_cast<int>(day);
        tm.tm_hour = hour;
        tm.tm_min = minute;
        tm.tm_sec = second;
        tm.tm_isdst = -1;  // 让库自行判断夏令时
        std::time_t t = std::mktime(&tm);
        if (t == static_cast<std::time_t>(-1)) return false;
        epoch_sec = static_cast<int64_t>(t);
    }

    *out_ms = epoch_sec * 1000 + millis;
    return true;
}

bool AnnouncementTable::load(const std::string& path, int32_t max_items,
                             int32_t max_content_chars, std::string* err) {
    if (err) err->clear();

    std::ifstream f(path, std::ios::binary);
    if (!f) {
        // 文件不存在：视为空表。
        //
        // ★★"运行中文件被删"属于**内容实际变化**（方案书 6.2 第 7 条）：
        //   N 条 → 0 条是客户端可见结果最彻底的一次变化，**必须**递增 revision
        //   并推送 0x1022。否则客户端以 revision 判断"缓存未过期"，
        //   **永远不会重新拉取**——已经下架的公告会一直显示在玩家界面上，
        //   等于**公告下架功能失效**（这不是"少推一次"这么轻的问题）。
        //
        //   早期实现在这里直接 return、完全不动 revision，导致
        //   plugin_main.cpp 的 reload_announcements_if_changed() 里
        //   "文件被删 → revision 变了就打 WARN + 推送"那个分支**永远为假**，
        //   成了死代码——而那正是作者写它时的真实意图。实现与意图脱节。
        //
        // ★但"**首次**启动即无文件"的语义必须保持不变：
        //   此时 revision **仍应为 0**（方案书：未成功加载过 → 0），
        //   且**不得**置 loaded_once_ = true。否则文件后来出现时
        //   revision 会从 0 错跳到 2（正确应为 1）。
        //
        // ★只有"原先确实有生效条目"才算变化：若本来就是 0 条
        //   （fingerprint_ 为空 ⟺ 0 条生效），文件删与不删结果一致，不递增。
        const bool was_empty = fingerprint_.empty();
        enabled_.clear();
        fingerprint_.clear();
        if (loaded_once_ && !was_empty) {
            // uint32 自然回绕到 0 = "无版本号"，客户端无条件重拉（同下方逻辑）
            ++revision_;
        }
        return true;
    }

    nlohmann::json root;
    try {
        // 与昵称配置一致：允许 // 与 /* */ 注释（方案书 8.2）。
        root = nlohmann::json::parse(f, nullptr, true, true);
    } catch (const std::exception& e) {
        if (err) *err = std::string("parse failed: ") + e.what();
        return false;  // ★解析失败：保留旧表，调用方打 WARN 且不递增 revision
    }

    if (!root.is_array()) {
        if (err) *err = "root is not an array";
        return false;
    }

    std::vector<Announcement> all;
    all.reserve(root.size());
    int bad_time = 0;
    int truncated_content = 0;

    for (const auto& j : root) {
        Announcement a;
        if (!j.is_object()) continue;
        if (j.contains("id") && j["id"].is_number_integer()) {
            a.id = j["id"].get<int32_t>();
        }
        if (j.contains("title") && j["title"].is_string()) {
            a.title = j["title"].get<std::string>();
        }
        if (j.contains("content") && j["content"].is_string()) {
            a.content = j["content"].get<std::string>();
        }
        if (j.contains("enabled") && j["enabled"].is_boolean()) {
            a.enabled = j["enabled"].get<bool>();
        }
        // publish_at：缺失/解析失败置 0 + WARN，**不因单条错误导致整表失败**
        // （方案书 6.2 第 5 条）。
        if (j.contains("publish_at")) {
            if (j["publish_at"].is_string()) {
                int64_t ms = 0;
                if (!parse_iso8601_ms(j["publish_at"].get<std::string>(), &ms)) {
                    ++bad_time;
                }
                a.publish_at = ms;
            } else if (j["publish_at"].is_number_integer()) {
                // 也接受直接写 ms epoch 的形式
                a.publish_at = j["publish_at"].get<int64_t>();
            } else {
                ++bad_time;
            }
        }

        // content 按码点截断（上限默认 4096 字符）
        if (max_content_chars > 0) {
            bool cut = false;
            a.content = truncate_codepoints(
                a.content, static_cast<std::size_t>(max_content_chars), &cut);
            if (cut) ++truncated_content;
        }
        all.push_back(std::move(a));
    }

    // ---- 生效列表：仅 enabled，按 publish_at 倒序 ----
    std::vector<Announcement> enabled;
    for (const auto& a : all) {
        if (a.enabled) enabled.push_back(a);
    }
    std::stable_sort(enabled.begin(), enabled.end(),
                     [](const Announcement& x, const Announcement& y) {
                         if (x.publish_at != y.publish_at) {
                             return x.publish_at > y.publish_at;  // 倒序
                         }
                         return x.id > y.id;  // 时间相同按 id 倒序，保证稳定
                     });

    // ---- 条数上限：超出按 publish_at 倒序截断并告警 ----
    int overflow = 0;
    if (max_items > 0 && static_cast<int>(enabled.size()) > max_items) {
        overflow = static_cast<int>(enabled.size()) - max_items;
        enabled.resize(static_cast<std::size_t>(max_items));
    }

    // ---- 变化指纹（只覆盖生效条目）----
    std::ostringstream fp;
    for (const auto& a : enabled) {
        fp << a.id << '\x01' << a.enabled << '\x01' << a.publish_at << '\x01'
           << a.title << '\x01' << a.content << '\x02';
    }
    const std::string new_fp = fp.str();

    // ---- 提交 ----
    const bool changed = (new_fp != fingerprint_) || !loaded_once_;
    enabled_ = std::move(enabled);
    fingerprint_ = new_fp;

    if (changed) {
        if (!loaded_once_) {
            revision_ = 1;  // ★首次成功加载后为 1
            loaded_once_ = true;
        } else if (++revision_ == 0) {
            // 溢出回绕到 0：方案书 6.2 第 7 条视为"无版本号"，客户端无条件重拉
            revision_ = 0;
        }
    }

    // 告警信息通过 err 传出（即使成功也要提示截断/时间格式问题）
    if (err) {
        std::ostringstream oss;
        bool first = true;
        auto add = [&](const std::string& s) {
            if (!first) oss << "; ";
            first = false;
            oss << s;
        };
        if (bad_time > 0) {
            add("publish_at unparsable for " + std::to_string(bad_time) +
                " item(s) -> set to 0");
        }
        if (truncated_content > 0) {
            add("content truncated for " + std::to_string(truncated_content) +
                " item(s)");
        }
        if (overflow > 0) {
            add("enabled items exceed limit, dropped " +
                std::to_string(overflow));
        }
        *err = oss.str();
    }
    return true;
}

}  // namespace sgs_plugin
