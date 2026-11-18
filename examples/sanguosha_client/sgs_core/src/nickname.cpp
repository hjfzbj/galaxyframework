// sgs_core/src/nickname.cpp
// 实现见 sgs/nickname.h 的说明（纯中文 + 2–4 字）。

#include "sgs/nickname.h"

#include "sgs/utf8.h"

#include <vector>

namespace sgs {

NicknameResult nickname_check(const std::string& in) {
    NicknameResult r;

    if (in.empty()) {
        r.err = NicknameErr::Empty;
        return r;
    }

    std::vector<CodePoint> cps;
    if (!utf8_decode(in, &cps)) {
        r.err = NicknameErr::InvalidUtf8;
        r.codepoints = 0;
        return r;
    }
    r.codepoints = static_cast<int>(cps.size());

    // 字符集：必须全部是 CJK 汉字。此步同时覆盖"NFC 变体"——组合标记
    // 不是汉字，会被判 NotPureChinese（方案书 5.5 的验收口径）。
    for (CodePoint cp : cps) {
        if (!is_cjk_ideograph(cp)) {
            r.err = NicknameErr::NotPureChinese;
            return r;
        }
    }

    if (r.codepoints < kNicknameMinChars) {
        r.err = NicknameErr::TooShort;
        return r;
    }
    if (r.codepoints > kNicknameMaxChars) {
        r.err = NicknameErr::TooLong;
        return r;
    }

    // 纯汉字：NFC 恒等，normalized 即原字节序列。
    r.normalized = in;
    r.err = NicknameErr::Ok;
    return r;
}

const char* nickname_err_text(NicknameErr e) {
    switch (e) {
        case NicknameErr::Ok:             return "ok";
        case NicknameErr::Empty:          return "empty";
        case NicknameErr::InvalidUtf8:    return "invalid utf-8";
        case NicknameErr::NotPureChinese: return "not pure chinese";
        case NicknameErr::TooShort:       return "too short";
        case NicknameErr::TooLong:        return "too long";
    }
    return "unknown";
}

}  // namespace sgs
