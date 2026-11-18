// sgs_core/src/utf8.cpp
// 实现见 sgs/utf8.h 的说明（严格 UTF-8 + CJK 判定）。

#include "sgs/utf8.h"

namespace sgs {

bool utf8_decode(const std::string& in, std::vector<CodePoint>* out) {
    if (out == nullptr) return false;
    out->clear();

    const unsigned char* p = reinterpret_cast<const unsigned char*>(in.data());
    const unsigned char* end = p + in.size();

    while (p < end) {
        const unsigned char c = *p;
        CodePoint cp = 0;
        int cont = 0;  // 续字节个数

        if (c <= 0x7F) {
            cp = c;
            cont = 0;
        } else if (c >= 0xC2 && c <= 0xDF) {
            cp = static_cast<CodePoint>(c & 0x1F);
            cont = 1;
        } else if (c >= 0xE0 && c <= 0xEF) {
            cp = static_cast<CodePoint>(c & 0x0F);
            cont = 2;
        } else if (c >= 0xF0 && c <= 0xF4) {
            cp = static_cast<CodePoint>(c & 0x07);
            cont = 3;
        } else {
            // 0x80–0xBF 孤立续字节 / 0xC0,0xC1 超长 / 0xF5+ 越界
            out->clear();
            return false;
        }

        if (end - p < cont + 1) {  // 截断
            out->clear();
            return false;
        }
        for (int i = 1; i <= cont; ++i) {
            const unsigned char cc = p[i];
            if ((cc & 0xC0) != 0x80) {
                out->clear();
                return false;
            }
            cp = (cp << 6) | static_cast<CodePoint>(cc & 0x3F);
        }

        // 超长编码与范围校验
        if (cont == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) {
            out->clear();  // 超长 / 代理区
            return false;
        }
        if (cont == 3 && (cp < 0x10000 || cp > 0x10FFFF)) {
            out->clear();  // 超长 / 越界
            return false;
        }

        p += cont + 1;
        out->push_back(cp);
    }
    return true;
}

bool utf8_encode(const std::vector<CodePoint>& cps, std::string* out) {
    if (out == nullptr) return false;
    out->clear();
    for (CodePoint cp : cps) {
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            out->clear();
            return false;
        }
        if (cp <= 0x7F) {
            out->push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return true;
}

bool is_cjk_ideograph(CodePoint cp) {
    // 各区顺序按码点升序，便于阅读与核对。
    if (cp >= 0x3400 && cp <= 0x4DBF) return true;     // CJK 扩展 A
    if (cp >= 0x4E00 && cp <= 0x9FFF) return true;     // CJK 基本区
    if (cp >= 0xF900 && cp <= 0xFAFF) return true;     // CJK 兼容区
    if (cp >= 0x20000 && cp <= 0x2A6DF) return true;   // CJK 扩展 B
    if (cp >= 0x2A700 && cp <= 0x2EBEF) return true;   // CJK 扩展 C–F
    if (cp >= 0x2F800 && cp <= 0x2FA1F) return true;   // CJK 兼容补充区
    return false;
}

CodePoint first_codepoint(const std::string& in) {
    std::vector<CodePoint> cps;
    if (!utf8_decode(in, &cps) || cps.empty()) return 0;
    return cps[0];
}

}  // namespace sgs
