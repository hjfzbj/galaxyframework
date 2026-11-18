// sgs_core/src/semver.cpp
//
// SemVer 2.0.0 解析与比较实现（方案书 4.1 / 4.2）。
// 规范依据：https://semver.org/spec/v2.0.0.html
//
// 严格校验口径见 semver.h 头部注释。本文件只包含标准库，满足 sgs_core
// 依赖红线（禁框架头 / 禁 I/O / 禁时钟）。

#include "sgs/semver.h"

#include <cstddef>

namespace sgs {
namespace {

// 判断标识符是否为"纯数字标识符"（SemVer §9： numeric identifiers 无前导零）。
bool is_numeric(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

// 校验并转换纯数字标识符为数值。调用前须确保 is_numeric(s) 为真。
// 溢出保护：超过 uint32_t 范围时返回 false（拒绝该版本串，避免静默截断）。
bool to_u32(const std::string& s, uint32_t* out) {
    // 前导零检查：长度 > 1 且以 '0' 开头 → 非法（SemVer §9）。
    if (s.size() > 1 && s[0] == '0') return false;
    unsigned long long v = 0;
    for (char c : s) {
        v = v * 10ULL + static_cast<unsigned long long>(c - '0');
        if (v > 0xFFFFFFFFULL) return false;  // 溢出
    }
    *out = static_cast<uint32_t>(v);
    return true;
}

// 校验一个标识符（prerelease / build 的单个点分段）是否合法：
// 非空，且只含 [0-9A-Za-z-]。
bool is_valid_identifier(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                        (c >= 'A' && c <= 'Z') || c == '-';
        if (!ok) return false;
    }
    return true;
}

// 按 '.' 拆分标识符串。任一标识符非法（空 / 非法字符）返回 false。
// 当 numeric_no_leading_zero 为真时，额外对纯数字标识符做前导零校验
// （prerelease 需此校验；build 不需要）。
bool split_identifiers(const std::string& s, std::vector<std::string>* out,
                       bool numeric_no_leading_zero) {
    out->clear();
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = s.find('.', start);
        const std::string id =
            (dot == std::string::npos) ? s.substr(start) : s.substr(start, dot - start);
        if (!is_valid_identifier(id)) return false;
        if (numeric_no_leading_zero && is_numeric(id)) {
            if (id.size() > 1 && id[0] == '0') return false;  // "beta.01" 非法
        }
        out->push_back(id);
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return true;
}

// 解析核心三段 "MAJOR.MINOR.PATCH"。严格：恰好三段、每段纯数字、无前导零。
bool parse_core(const std::string& core, SemVer* v) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = core.find('.', start);
        parts.push_back((dot == std::string::npos) ? core.substr(start)
                                                   : core.substr(start, dot - start));
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    if (parts.size() != 3) return false;  // "1.0" / "1.2.3.4" 均非法
    uint32_t nums[3] = {0, 0, 0};
    for (std::size_t i = 0; i < 3; ++i) {
        const std::string& p = parts[i];
        if (!is_numeric(p)) return false;      // 含非数字字符
        if (!to_u32(p, &nums[i])) return false;  // 前导零或溢出
    }
    v->major = nums[0];
    v->minor = nums[1];
    v->patch = nums[2];
    return true;
}

}  // namespace

SemVer semver_parse(const char* s) {
    SemVer v;  // has_value 默认 false
    if (s == nullptr) return v;

    std::string input(s);
    if (input.empty()) return v;

    // ① 剥离 build 元数据（第一个 '+' 之后的内容）。
    //    build 不参与比较，但仍校验合法性（详见 semver.h 注释）。
    std::string rest = input;
    const std::size_t plus = input.find('+');
    if (plus != std::string::npos) {
        const std::string build_part = input.substr(plus + 1);
        if (!split_identifiers(build_part, &v.build, false)) {
            return SemVer{};  // build 非法 → 整体非法
        }
        rest = input.substr(0, plus);
    }

    // ② 剥离预发布段（剩余部分中第一个 '-' 之后的内容）。
    std::string core = rest;
    const std::size_t dash = rest.find('-');
    if (dash != std::string::npos) {
        const std::string pre = rest.substr(dash + 1);
        if (!split_identifiers(pre, &v.prerelease, true)) {
            return SemVer{};  // 空标识符 / 非法字符 / 数字前导零
        }
        core = rest.substr(0, dash);
    }

    // ③ 解析核心三段。
    if (!parse_core(core, &v)) return SemVer{};

    v.has_value = true;
    return v;
}

int semver_compare(const SemVer& a, const SemVer& b) {
    // 保守处理：任一方非法时视为"最小"，且保证不读取未初始化字段。
    // （正常调用路径已由 semver_at_least 先行过滤。）
    if (!a.has_value || !b.has_value) {
        if (a.has_value == b.has_value) return 0;
        return a.has_value ? 1 : -1;
    }

    // ① 核心三段数值比较。
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;

    // ② 核心相等：有预发布 < 无预发布（1.0.0-alpha < 1.0.0）。
    const bool a_pre = a.is_prerelease();
    const bool b_pre = b.is_prerelease();
    if (a_pre != b_pre) return a_pre ? -1 : 1;
    if (!a_pre) return 0;  // 双方都是正式版且核心相等 → 相等（build 不参与）

    // ③ 逐标识符比较预发布段。
    const std::size_t n = a.prerelease.size() < b.prerelease.size()
                              ? a.prerelease.size()
                              : b.prerelease.size();
    for (std::size_t i = 0; i < n; ++i) {
        const std::string& x = a.prerelease[i];
        const std::string& y = b.prerelease[i];
        if (x == y) continue;

        const bool x_num = is_numeric(x);
        const bool y_num = is_numeric(y);

        // 纯数字标识符 < 非纯数字标识符（SemVer §11.4.3）。
        if (x_num != y_num) return x_num ? -1 : 1;

        if (x_num) {
            // 双方都是纯数字 → 数值比较（beta.2 < beta.10，而非字典序）。
            uint32_t xv = 0, yv = 0;
            // 已通过解析期校验，此处必然成功；失败时退化为字典序比较。
            if (to_u32(x, &xv) && to_u32(y, &yv)) {
                if (xv != yv) return xv < yv ? -1 : 1;
                continue;
            }
        }
        // 非数字 → ASCII 字典序（alpha < beta）。
        return x < y ? -1 : 1;
    }

    // ④ 前缀全等 → 标识符更少者更小（beta < beta.1）。
    if (a.prerelease.size() != b.prerelease.size()) {
        return a.prerelease.size() < b.prerelease.size() ? -1 : 1;
    }
    return 0;
}

bool semver_at_least(const SemVer& a, const SemVer& b) {
    if (!a.has_value || !b.has_value) return false;  // 保守拒绝
    return semver_compare(a, b) >= 0;
}

std::string semver_to_string(const SemVer& v) {
    if (!v.has_value) return std::string("<invalid>");
    std::string out;
    out += std::to_string(v.major);
    out += '.';
    out += std::to_string(v.minor);
    out += '.';
    out += std::to_string(v.patch);
    for (std::size_t i = 0; i < v.prerelease.size(); ++i) {
        out += (i == 0) ? "-" : ".";
        out += v.prerelease[i];
    }
    for (std::size_t i = 0; i < v.build.size(); ++i) {
        out += (i == 0) ? "+" : ".";
        out += v.build[i];
    }
    return out;
}

}  // namespace sgs
