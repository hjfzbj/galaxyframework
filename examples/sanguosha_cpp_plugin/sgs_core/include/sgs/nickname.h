// sgs_core/include/sgs/nickname.h
//
// 昵称命名规范校验（方案书 5.3）——双端共用，客户端可在发送前本地校验。
//
// 【规则（方案书 5.3 第 1、2 条）】
//   1. 字符集：必须**纯中文**（仅 CJK 统一表意文字）；字母、数字、空格、
//      标点、emoji、组合标记一律拒绝；
//   2. 长度：NFC 规范化后 **2–4 个汉字**（BMP 汉字 3 字节/字，故 UTF-8
//      字节数 ≤ 12；扩展区汉字 4 字节/字，字节上限另行按 16 校验）。
//
// 【错误分类】
//   Empty / InvalidUtf8 / NotPureChinese / TooShort / TooLong 五类。
//   服务端统一映射为业务错误码 **10003**，并把 NotPureChinese 之外的格式类
//   错误以 `rule = -1` 回给客户端（方案书 5.4：`rule` 仅 10003 时有效，
//   -1 = 格式违规，≥0 = 命中的敏感词规则编号）。
//
// 【为什么校验放在 sgs_core 而不是插件】
//   客户端必须能在本地先校验一次（减少往返），且两端判定必须完全一致，
//   否则会出现"客户端放行、服务端拒绝"的不一致体验。故入 sgs_core。
//
// ⚠️ sgs_core 依赖红线（方案书 8.2）：零框架头、零 I/O、零时钟。

#ifndef SGS_NICKNAME_H
#define SGS_NICKNAME_H

#include <cstdint>
#include <string>

namespace sgs {

// 最少/最多汉字数（方案书 5.3 第 2 条）。
constexpr int kNicknameMinChars = 2;
constexpr int kNicknameMaxChars = 4;

enum class NicknameErr {
    Ok = 0,
    Empty,            // 空串
    InvalidUtf8,      // 非法 UTF-8 / 超长编码 / 代理区
    NotPureChinese,   // 含非汉字字符（含组合标记，即"NFC 变体"）
    TooShort,         // 少于 2 个汉字
    TooLong,          // 多于 4 个汉字
};

struct NicknameResult {
    NicknameErr err = NicknameErr::Empty;
    int codepoints = 0;
    // 规范化后的昵称（纯汉字下 NFC 为恒等变换，即原字节序列）。
    // 仅 err == Ok 时有效，用作昵称注册表的 key。
    std::string normalized;

    bool ok() const { return err == NicknameErr::Ok; }
};

// 校验昵称。任何失败情形下 normalized 为空串、codepoints 为实际解码出的
// 码点数（解码失败时为 0），便于日志定位。
NicknameResult nickname_check(const std::string& in);

// 错误原因的可读文本（仅用于日志；客户端提示文案由客户端自行定义）。
const char* nickname_err_text(NicknameErr e);

}  // namespace sgs

#endif  // SGS_NICKNAME_H
