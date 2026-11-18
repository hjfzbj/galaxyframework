// sgs_core/include/sgs/version.h
//
// 三国杀卡牌游戏 —— 双端共享版本常量（方案书 4.1「配套版本常量（双端同步）」）。
//
//   SGS_CORE_VERSION      sgs_core 规则库版本（SemVer 字符串，与客户端版本独立递增）。
//                         MINOR 随规则/数据/技能包扩展递增，PATCH 随缺陷修复递增。
//   SGS_PROTOCOL_VERSION  协议版本号（MAJOR.MINOR）。当前 "1.2"；
//                         任何字段增删或语义变更须按方案书 4.1 递增。
//   SGS_CLIENT_VERSION    本工程编译期对应的客户端版本号（SemVer）。
//
// 三者的下发与校验通道（方案书 4.1 / 8.2 / 12.5）：
//   ① 登录后主动查询 0x1008 ServerVersionsReq/Rsp —— 早期快速失败；
//   ② GameStartPush（0x1104）携带 —— 对局起点校验；
//   ③ 录像文件头携带 —— 回放时三版本逐项前置校验。
//
// 【S0 阶段说明】
//   sgs_core 骨架阶段仅提供本头文件（尚无规则实现），故 SGS_CORE_VERSION 取
//   "0.1.0" 表示"骨架阶段"。dev_ping 回包中的 `pong:<SGS_CORE_VERSION>`
//   直接取自本宏，测试文档以本文件为唯一基准。
//
// ⚠️ 本头文件禁止 include 任何 galaxy/框架头文件、禁止 I/O、禁止读时钟
//    （方案书 8.2 依赖红线），以保证可整体复制给客户端独立编译。

#ifndef SGS_VERSION_H
#define SGS_VERSION_H

// sgs_core 规则库版本（SemVer）。
#define SGS_CORE_VERSION "0.1.0"

// 对局协议版本（MAJOR.MINOR）。当前 "1.2"
//   （8.9.3 已固化 0x1100/0x1200 区全量 schema，此后字段号可增、
//     删除/语义变更必须按 4.1 递增主版本号）。
//   ★统一以本宏为唯一来源：GameStartPush / SnapshotPush / 0x1008 下发值
//     均引用本宏（session.cpp 同样引用本宏），禁止在别处硬编码版本号。
#define SGS_PROTOCOL_VERSION "1.2"

// 服务端编译期对应的客户端版本号（SemVer）。
// ★本串是**客户端声明的自身版本**（VersionCheck 上报值），必须 >= 服务端门禁
//   config/sanguosha.json 的 min_client_version（"1.0.0"，方案书 4.2 / S1 已验收）。
#define SGS_CLIENT_VERSION "1.0.0"

#endif  // SGS_VERSION_H

// ★P1-6（S5 精审）：0x1100 GameVersionBindPush 需要**函数式**取版本。
//   宏在头文件里是编译期常量，但插件侧要取的是"字符串值"；
//   ★放头里 inline：与宏同源、零 I/O、可被客户端整体复制独立编译（8.2 红线），
//     且避免改宏时漏改字面量导致版本分叉。
#ifndef SGS_VERSION_FUNCS
#define SGS_VERSION_FUNCS
#include <string>
namespace sgs {
inline std::string core_version()        { return SGS_CORE_VERSION; }
inline std::string protocol_version()    { return SGS_PROTOCOL_VERSION; }
inline std::string client_version_min()  { return SGS_CLIENT_VERSION; }
}  // namespace sgs
#endif
