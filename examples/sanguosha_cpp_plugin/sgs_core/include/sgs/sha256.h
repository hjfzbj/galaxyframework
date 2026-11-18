// sgs_core/include/sgs/sha256.h —— Brad Conte sha256（C 源码）的 C++ 适配头
//
// ★为什么需要这一层（S5.2 本地链接期发现的真 bug）：
//   `third_party/sha256/sha256.c` 是 **C 源码**，按 C 语言链接规则编译，
//   导出的符号是**未修饰**的 `sha256_init` / `sha256_update` / `sha256_final`。
//   而上游 `sha256.h` **没有 `extern "C"` 保护**（原作者只面向 C 使用场景），
//   从 C++ 直接 #include 它时，编译器按 C++ 规则做名字修饰，
//   于是 game_state.cpp 里引用的是 `_Z11sha256_initP10SHA256_CTX`，
//   链接期永远匹配不上 → `undefined reference to sha256_init(...)`。
//
// ★为什么不改上游头文件：
//   third_party/ 保持与上游逐字节一致（归属说明见 third_party/sha256/README-upstream.md），
//   适配放在本工程自己的头文件里——升级/替换第三方时只需改这一处。
//
// ★用法：本工程（含客户端）**一律 include 本头文件**，不要直接 include
//   "sha256/sha256.h"。若将来新增调用方也走这里，就不会再踩同一个坑。
//
// ⚠️ 本头文件属于 sgs_core 公开头文件，禁止 include 任何框架头、禁止 I/O。

#ifndef SGS_SHA256_H
#define SGS_SHA256_H

#ifdef __cplusplus
extern "C" {
#endif

#include "sha256/sha256.h"

#ifdef __cplusplus
}  // extern "C"
#endif

#endif  // SGS_SHA256_H
