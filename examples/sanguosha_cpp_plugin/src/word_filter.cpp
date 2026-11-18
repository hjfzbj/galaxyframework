// src/word_filter.cpp
// 实现见 word_filter.hpp（`*` 通配匹配 + 码点级打码）。

#include "word_filter.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "sgs/utf8.h"

namespace sgs_plugin {

namespace {

// 带 `*` 通配的匹配。pi/si 分别为 pattern/text 的当前下标。
// 匹配成功时 *end_out 填入 text 中匹配结束的位置（便于按码点打码）。
// depth 为防御性参数：词表与聊天文本都很短，但 "*a*a*a*...*b" 这类病态
// 规则在长文本上会指数回溯，故限制递归深度。
bool glob_at(const std::string& p, std::size_t pi, const std::string& s,
             std::size_t si, std::size_t* end_out, int depth) {
    if (depth > 128) return false;

    if (pi == p.size()) {
        *end_out = si;
        return true;
    }
    if (p[pi] == '*') {
        // `*` 匹配任意长度（含 0）：从最短开始尝试，取最先成功的（最短匹配）。
        for (std::size_t k = si; k <= s.size(); ++k) {
            if (glob_at(p, pi + 1, s, k, end_out, depth + 1)) return true;
        }
        return false;
    }
    if (si >= s.size()) return false;
    // 逐字节比较：UTF-8 的前缀性质保证不会把多字节序列误判为匹配。
    if (p[pi] != s[si]) return false;
    return glob_at(p, pi + 1, s, si + 1, end_out, depth + 1);
}

// 取文件最后修改时间（ms epoch）；失败返回 0。
int64_t file_mtime_ms(const std::string& path) {
    std::error_code ec;
    auto t = std::filesystem::last_write_time(path, ec);
    if (ec) return 0;
    auto dur = t.time_since_epoch();
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(dur).count());
}

}  // namespace

bool WordFilter::load(const std::string& path, std::string* err) {
    path_ = path;

    std::ifstream f(path, std::ios::binary);
    if (!f) {
        // 文件不存在：视为空词表（首次运行、或未配置敏感词都属正常）。
        rules_.clear();
        mtime_ms_ = 0;
        return true;
    }

    std::vector<std::string> loaded;
    std::string line;
    while (std::getline(f, line)) {
        // 去掉行尾 \r（Windows 换行）与首尾空白
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        std::size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue;  // 空行
        std::size_t e = line.find_last_not_of(" \t");
        std::string w = line.substr(b, e - b + 1);
        if (w.empty() || w[0] == '#') continue;  // 注释行

        // ★退化规则防护：由纯 `*` 组成的规则（"*"、"**"…）能匹配**空串**，
        //   在聊天打码时会把整条消息逐字符替换成空 → 等同于"丢弃消息"，
        //   甚至可能死循环。这类规则没有过滤意义，加载期直接忽略。
        //   （"*蛋*" 之类含实义字符的规则不受影响——它无法匹配空串。）
        if (w.find_first_not_of('*') == std::string::npos) {
            continue;
        }
        loaded.push_back(w);
    }
    if (f.bad()) {
        if (err) *err = "read failed: " + path;
        return false;
    }

    rules_.swap(loaded);
    mtime_ms_ = file_mtime_ms(path);
    return true;
}

int WordFilter::find_hit(const std::string& text, std::size_t* begin,
                         std::size_t* end) const {
    for (std::size_t si = 0; si < text.size(); ++si) {
        for (std::size_t ri = 0; ri < rules_.size(); ++ri) {
            std::size_t e = 0;
            if (glob_at(rules_[ri], 0, text, si, &e, 0)) {
                if (begin) *begin = si;
                if (end) *end = e;
                return static_cast<int>(ri);
            }
        }
    }
    return -1;
}

std::string WordFilter::mask(const std::string& text) const {
    if (rules_.empty() || text.empty()) return text;

    std::string out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t b = 0, e = 0;
        // 从 pos 起查找（find_hit 从 0 开始，故对子串查找后偏移回去）
        std::string tail = text.substr(pos);
        int rule = find_hit(tail, &b, &e);
        if (rule < 0) {
            out += tail;
            break;
        }
        out += tail.substr(0, b);

        // 打码数量 = 命中段的**码点数**（不是字节数），保证视觉上逐字替换。
        std::vector<sgs::CodePoint> cps;
        std::string seg = tail.substr(b, e - b);
        std::size_t n = 0;
        if (sgs::utf8_decode(seg, &cps) && !cps.empty()) {
            n = cps.size();
        } else {
            n = seg.size();  // 解码失败：退化为按字节打码
        }
        out.append(n, '*');

        // ★空匹配防护：规则形如 "*" 时 e 可能等于 b，此时若不前进会死循环。
        std::size_t advance = (e > b) ? e : (b + 1);
        pos += advance;
    }
    return out;
}

}  // namespace sgs_plugin
