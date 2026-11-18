// sgs_core/include/sgs/semver.h
//
// 语义化版本 SemVer 2.0.0 解析与比较（方案书 4.1 / 4.2）。
//
// 【格式】MAJOR.MINOR.PATCH[-PRERELEASE][+BUILD]
//   例：1.0.0、1.2.3、2.0.0-rc.1+build.20260829.01
//
// 【严格校验（4.2 门禁规则 1）】下列一律判为非法：
//   - 空串；
//   - 核心三段非纯数字、含非数字字符、含前导零（"01.2.3"、"1.02.3"）；
//   - 段数不足三段或超过三段（"1.0"、"1.2.3.4"）；
//   - 预发布段含空标识符（"1.0.0-"、"1.0.0-alpha..1"）或数字标识符带前导零
//     （"1.0.0-beta.01"，SemVer 2.0.0 §9 明确禁止）；
//   - 构建元数据段含空标识符或非法字符（只允许 [0-9A-Za-z-]）。
//   注：BUILD 段虽不参与比较，但**仍需校验合法性**（否则 "1.0.0+" 这类串会
//   被静默接受，掩盖客户端打包错误）。
//
// 【比较语义（SemVer 2.0.0 §11）】
//   1. 依次比较 MAJOR / MINOR / PATCH（数值比较）；
//   2. 核心三段相等时：**有预发布 < 无预发布**（1.0.0-alpha < 1.0.0）；
//   3. 双方都有预发布时，按点分隔的标识符**逐个**比较：
//      - 纯数字标识符 < 非纯数字标识符（"1" < "alpha"）；
//      - 纯数字之间按**数值**比较（"beta.2" < "beta.10"，非字典序）；
//      - 非纯数字之间按 ASCII 字典序比较（"alpha" < "beta"）；
//      - 逐项都相等时，**标识符更少者更小**（"beta" < "beta.1"）。
//   4. BUILD 元数据**不参与比较**（"1.0.0+a" == "1.0.0+b"）。
//
// 【为什么预发布比较必须单独实现】
//   直接用字符串字典序会得到错误结果：beta.10 < beta.2（字典序），
//   而正确语义是 beta.2 < beta.10（数值比较）。alpha/beta 的大小关系
//   （alpha < beta）恰好与字典序一致，但数字段必须用数值比较。
//
// ⚠️ sgs_core 依赖红线（方案书 8.2）：禁止 include 任何 galaxy/框架头文件、
//    禁止 I/O、禁止读时钟（<chrono>）。本模块只用标准库字符串与容器。

#ifndef SGS_SEMVER_H
#define SGS_SEMVER_H

#include <cstdint>
#include <string>
#include <vector>

namespace sgs {

// 解析后的 SemVer。has_value=false 表示解析失败（非法串）。
struct SemVer {
    bool has_value = false;
    uint32_t major = 0;
    uint32_t minor = 0;
    uint32_t patch = 0;
    // 预发布标识符（已按 '.' 拆分）。空 = 正式版。
    std::vector<std::string> prerelease;
    // 构建元数据（已按 '.' 拆分）。不参与比较，仅保留供排查/日志。
    std::vector<std::string> build;

    bool is_prerelease() const { return !prerelease.empty(); }
};

// 解析 SemVer 串。严格遵循 2.0.0：非法串返回 has_value=false。
// s 为 nullptr 或空串时同样返回 false（方案书 4.2：空串必须按非法拒绝，
// 因为 0x0002 走框架内建路由不经 onBeforeMessage，空 payload 会照常进钩子）。
SemVer semver_parse(const char* s);

// 比较两个**已成功解析**的版本。
// 返回 <0 表示 a<b，0 表示相等，>0 表示 a>b。
// ★调用前必须确认 a.has_value && b.has_value；未解析成功的版本比较结果未定义
//   （实现会对 has_value=false 做保守处理：视为最小，避免未初始化读取）。
int semver_compare(const SemVer& a, const SemVer& b);

// 便捷比较：a >= b（a 不低于 b）。任一方非法时返回 false（保守拒绝）。
bool semver_at_least(const SemVer& a, const SemVer& b);

// 转回规范字符串（用于日志）。非法版本返回 "<invalid>"。
std::string semver_to_string(const SemVer& v);

}  // namespace sgs

#endif  // SGS_SEMVER_H
