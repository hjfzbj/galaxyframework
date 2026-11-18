// src/game/mono_clock.h —— 单调钟工具（插件业务层，★禁止放入 sgs_core/）
//
// ★sgs_core 不得读时钟（8.2 依赖红线），所有时间由调用方注入。
//   本工具仅供 src/game/ 与 src/room/ 使用。
// ★超时判定一律用 steady_clock（单调、不受 NTP/系统时间回拨影响），
//   禁止用 wall clock（getServerTime）。
//
// ★★"时钟基准必须唯一"（S5.2 黑盒实测发现的 P0）：
//   steady_clock::now().time_since_epoch() 的**纪元不是进程启动**，而是
//   系统启动（Linux）或首次计时器周期（Windows/MSVC 与 MinGW 实现不同），
//   典型量级是「开机以来的毫秒数」；而插件业务层的另一处时钟
//   `now_ms_steady()` 用的是「进程启动以来的毫秒数」（自带 t0 锚点）。
//   二者基准不同 → deadline(大数) 与 now(小数) 比较恒为"未到期"，
//   **所有超时永远不触发**：真人 Ask 不超时、选将超时不触发、逃跑宽限不生效，
//   表现为"PVE 建了房间但整局永远不推进"。
//   → 本函数统一为**进程启动锚点**，与 now_ms_steady() 完全同源；
//     插件侧一律用本函数，禁止再出现第二套基准。
#pragma once
#include <chrono>

namespace sgs_plugin {

inline int64_t now_mono_ms() {
    using namespace std::chrono;
    static const steady_clock::time_point t0 = steady_clock::now();
    return duration_cast<milliseconds>(steady_clock::now() - t0).count();
}

}  // namespace sgs_plugin
