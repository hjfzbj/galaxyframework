// sgs_core/include/sgs/utf8.h
//
// UTF-8 严格解码/编码 + CJK 汉字判定（方案书 5.3「昵称必须纯中文」的判定基础）。
//
// 【为什么必须严格解码】
//   昵称与聊天文本都来自客户端，若用「按字节长度 / 2 或 / 3」估算字数，
//   或接受非法序列，会产生两类问题：① 长度边界判定错误（1 个汉字 vs 3 字节）；
//   ② 超长编码（overlong）可让同一码点有多种字节表示，破坏"规范化昵称"
//   的唯一性——攻击者能用不同字节序列注册出"看起来一样"的昵称。
//
// 【NFC 为何是恒等变换（重要，方案书 5.3 的实现口径）】
//   方案书要求"NFC 规范化后按 Unicode 字符计数"。本项目限定字符集为
//   **纯 CJK 汉字**，而 NFC 的合成只发生在"基础字母 + 组合标记"之间；
//   组合标记（U+0300–U+036F 等）不属于汉字，会先被 is_cjk_ideograph 判否
//   并以"格式违规"拒绝。因此在**通过校验的昵称**上，NFC 是恒等变换，
//   normalized 即原字节序列；方案书 5.5 要求的"NFC 变体按格式错误拒绝"
//   由字符集校验天然覆盖，无需引入重量级 Unicode 表。
//
// ⚠️ sgs_core 依赖红线（方案书 8.2）：禁止 include 任何 galaxy/框架头文件、
//    禁止 I/O、禁止读时钟。本模块只用标准库。

#ifndef SGS_UTF8_H
#define SGS_UTF8_H

#include <cstdint>
#include <string>
#include <vector>

namespace sgs {

using CodePoint = uint32_t;

// 严格解码 UTF-8。下列一律判非法并返回 false：
//   - 截断序列（续字节不足）；
//   - 孤立续字节（0x80–0xBF 出现在首字节位置）；
//   - 超长编码（0xC0/0xC1 开头，或三/四字节的首字节下界不足）；
//   - UTF-16 代理区 U+D800–U+DFFF（UTF-8 中不允许出现）；
//   - 码点 > U+10FFFF（0xF5 及以后）。
// 解码失败时 out 被清空（不产出部分结果，避免调用方误用）。
bool utf8_decode(const std::string& in, std::vector<CodePoint>* out);

// 编码回 UTF-8。遇到代理区或 > U+10FFFF 的码点返回 false。
bool utf8_encode(const std::vector<CodePoint>& cps, std::string* out);

// 是否为 CJK 汉字。严格取"统一表意文字"各区（方案书 5.3）：
//   扩展 A / 基本区 / 兼容区 / 扩展 B / 扩展 C–F / 兼容补充区。
// ★不含：汉字标点、〇(U+3007)、注音、假名、谚文、emoji——这些都不是
//   表意文字，一律按"非中文"拒绝。
bool is_cjk_ideograph(CodePoint cp);

// 取字符串的首个码点（用于日志里安全截取，避免把多字节序列切一半）。
// 空串或非法序列返回 0。
CodePoint first_codepoint(const std::string& in);

}  // namespace sgs

#endif  // SGS_UTF8_H
