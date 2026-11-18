# S4b 测试与验收：开局 / 踢人 / 防占位巡检 / PVE 会话容器

> 对应方案书 **7.3.1（普通场）第 4/5/6/7/9/10/11/12 条、7.3.2（PVE）、7.3.4（配置）、7.4（0x1044/0x104A/0x104C/0x104E/0x1050/0x1052）、7.7（验收）**
> 前置：**S4a 已通过**（模式框架、建房/加入/准备/改配置、0x1048 事件）。
> 本阶段交付：开局与踢人的插件消息、防占位三段式降级、PVE 会话容器与 AI 名单。

---

## 0. 先理解六件事（看完再动手）

### 0.1 本阶段新增了什么

| 新增 | 说明 |
|---|---|
| `0x1044 SGSStartGameReq/Rsp` | 房主开局。handler 调 SDK `startGame`，错误码透传 |
| `0x104E SGSKickPlayerReq/Rsp` | 房主踢人。handler 调 SDK `kickPlayerFromRoom` |
| `0x104A SGSDebugEndGameReq/Rsp` | 调试终局，**仅 `debug_tools=true` 时注册** |
| `0x1050 PveCreateReq/Rsp` | 创建人机对战会话（1 真人 + N−1 AI） |
| `0x1052 PveLeaveReq/Rsp` | 离开/放弃 PVE 会话 |
| `0x104C PveEventPush` | PVE 事件推送（SessionStart=1 / SessionEnd=2 / Dismiss=3） |
| 房间 ticker | 每房间 1 个 200ms，驱动防占位/房主不开始/掉线清座巡检 |
| PVE 全局 ticker | 全局 1 个 200ms，驱动全部 PVE 会话的延迟回收 |
| 事件码 **8=AskLeave / 9=KickSuggest** | 三段式降级第①、②段的通知（方案书 7.4 已补登记） |

### 0.2 ★最重要的一条：终检必须前移，不能在 `onBeforeGameStart` 里报错

SDK `startGame()` 返回 0 **只代表 global strand 前置校验通过**——框架随后把状态切换
`post` 到 room strand 并同步返回 0，真正的切换与 `onBeforeGameStart` 发生在**之后**。

因此在 `onBeforeGameStart` 里返回 false **无法把错误码回传给 0x1044 调用方**：
房主已收到 `code=0`，房间却停在 PREPARING，服务端无任何报错——极难排查。

- 正确做法：终检（身份表有该人数档）**前移到 0x1044 handler 内**，失败直接回 `10020`；
- `onBeforeGameStart` 只保留为**竞态兜底**，它在 room strand 返回 false 时插件
  **主动补发**一次 `code=10020` 的失败通知给房主（用 `sendMessage` 推 0x1044 帧）。

`endGame()` 同理是"异步 + 立即返回 0"，且**非 PLAYING 时是静默 no-op**。

### 0.3 ★踢人的三个源码事实（写错用例必然失败）

1. **SDK `kickPlayerFromRoom` 返回 `void`**（不是 int），拿不到框架错误码。
   插件按源码 `RoomEngine::kick` 的判定顺序**自行复现** 2006/2007/2016/2008。
2. **`CannotKickSelf(2016)` 先于 `NotInPreparePhase(2008)` 判定**：
   对局中踢**自己**返回的是 **2016 不是 2008**。写"对局中 → 2008"必须用**踢他人**构造。
3. **严禁在 ticker / 房间钩子内调 `kickPlayerFromRoom`**：该 API 内部取
   `currentCallerPlayerId()` 作踢人者（**不是入参**），定时器上下文里它不是房主
   → 必返 2007 并**静默失败**（只打 WARN）。
   故三段式降级的第②段只能"通知房主"，由房主以客户端消息（0x104E）触发。

### 0.4 `getPlayerRoomId` 不在房返回 **0** 不是 −1

SDK 注释写 "or -1 if not in a room"，但源码 `player_to_room_` 查不到即 `return 0`。
**以源码为准**。PVE 不建框架房间，故 PVE 玩家该 API 也返回 0。

### 0.5 三段式降级（防占位 / 房主不开始 / 掉线清座共用）

```
① 推 AskLeave(evt=8) 给目标玩家 → 客户端应主动 LeaveRoom（宽限 degrade_grace_sec）
② 未响应 → 推 KickSuggest(evt=9) 给**房主** → 房主发 0x104E（再宽限一次）
③ 房主不处理 / 无房主在线 → dismissRoom（广播 RoomDismiss evt=10）
```

**★房主本人触发时跳过第②段**——不能自踢（框架 2016），故第②段无意义。

默认超时：`auto_kick_unready_sec=120`、`auto_kick_owner_sec=180`、
`preparing_offline_kick_sec=120`、`degrade_grace_sec=15`。

**★触发超时与段间宽限是两个不同概念，不要混用**：

```
t=0        入座，写触发 deadline（= auto_kick_unready_sec）
t=120s     ① AskLeave（触发超时到期）
t=135s     ② KickSuggest（+ degrade_grace_sec 15s）
t=150s     ③ dismissRoom（+ degrade_grace_sec 15s）
```

即 **段①由触发超时决定，段②③由 `degrade_grace_sec` 决定**。总时长 2.5 分钟
< 框架 `prepare_timeout_minutes=5`，故框架 5 分钟才轮到它、是**兜底**而非主力。

> ⚠️ **S4b 审查 B1 修复记录**：修复前段间重置用的是**触发超时**（120s），
> 实际时序为 120s→240s→360s，**第③段永远跑不到**（300s 时已被框架 5 分钟
> `prepare_timeout_minutes` 的 `dissolve()` 抢先），三段式实际退化成两段。
> 同时 `degrade_grace_ms_` 从未从配置赋值，是个**死配置项**。两处均已修复。

**测试时由 patrol 脚本临时改小**（5 / 5 / 5 / 3），跑完自动恢复。
改小后时序：5s → 8s → 11s。

### 0.6 PVE 不创建框架房间（S4 占位语义）

PVE 是插件自建容器：不创建框架房间、**不创建 GameSession**（那是 S5.2 交付物）。
S4b 的 PVE 只登记座位表（1 真人 + N−1 AI）并置 `in_game=true`，经 0x104C 广播名单；
"结束"由 `0x104A` 触发，写 `settle_deadline_ms_` 后由全局 ticker 延迟回收。

AI 座位 `player_id` 固定 **0**（框架 players 表 AUTOINCREMENT 从 1 起，0 永不作真实 id）。

---

## 1. 环境准备

### Linux

```bash
sudo apt-get install -y build-essential cmake ninja-build python3
```

### Windows UCRT64

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
                  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-python
```

> ⚠️ 全程使用 **UCRT64 终端**（`echo $MSYSTEM` 应为 `UCRT64`）。
> ⚠️ **UCRT64 是 bash，续行符是 `\` 不是 `^`**（`^` 是 CMD 的续行符，写错会把
> 下一行当独立命令执行，报 `command not found`）。

---

## 2. 构建主框架

### Linux（Debug，按方案书）

```bash
cd /path/to/GalaxyFramework
cmake -G Ninja -B build-debug -S . -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug -j4
```

### Windows UCRT64（**Release**）

```bash
cd /d/trae_project/GalaxyFramework
cmake -G Ninja -B build-release -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j4
cmake --install build-release --prefix install-release
```

> **为什么 Windows 必须 Release**：框架 `Debug` + GNU 下自动加
> `-fsanitize=address,undefined`，而 MinGW-w64 无 ASAN 运行时，链接失败
> （`cannot find -lasan`）。故 Windows 统一 Release。

---

## 3. 构建插件（S4b 交付物）

### Linux（Debug）

```bash
cmake -G Ninja -B examples/build-debug/sanguosha_cpp_plugin \
      -S examples/sanguosha_cpp_plugin -DCMAKE_BUILD_TYPE=Debug
cmake --build examples/build-debug/sanguosha_cpp_plugin -j4
```

### Windows UCRT64（Release）

```bash
cmake -G Ninja -B examples/build-release/sanguosha_cpp_plugin \
      -S examples/sanguosha_cpp_plugin -DCMAKE_BUILD_TYPE=Release
cmake --build examples/build-release/sanguosha_cpp_plugin -j4
```

**成功标志**：

- 输出无 `warning:` / `error:`；
- 产出 `libsgs_core.a` / `sgs_core.lib` 与 `sanguosha_cpp_plugin.so` / `.dll`；
- **无** `test_sgs_core` 目标（白盒测试已按红线删除，不得再建）。

> S4b 未新增源文件，但改动了 `src/plugin_main.cpp`、`src/codec/room.{hpp,cpp}`、
> `src/room/room_ctx.h`、`src/room/config_loader.{hpp,cpp}`。

---

## 4. 部署

### Linux

```bash
mkdir -p install-debug/{plugins,config,data,logs}
cp examples/build-debug/sanguosha_cpp_plugin/sanguosha_cpp_plugin.so install-debug/plugins/
cp examples/sanguosha_cpp_plugin/config/*.json install-debug/config/
cp examples/sanguosha_cpp_plugin/config/filter_words.txt install-debug/config/
```

### Windows UCRT64

```bash
mkdir -p install-release/windows-x64-mingw/{plugins,config,data,logs}
cp examples/build-release/sanguosha_cpp_plugin/sanguosha_cpp_plugin.dll \
   install-release/windows-x64-mingw/plugins/
cp examples/sanguosha_cpp_plugin/config/*.json \
   install-release/windows-x64-mingw/config/
cp examples/sanguosha_cpp_plugin/config/filter_words.txt \
   install-release/windows-x64-mingw/config/
```

源码 `config/server.json` 中 `logic.path` **默认即 `.dll`**（唯一核心源），复制即正确、勿改运行时文件：

```json
{ "logic": { "type": "cpp", "path": "plugins/sanguosha_cpp_plugin.dll" } }
```

★若确需调整，先改源码样例再重新复制（总体方案书 2.6.1）；Linux 部署才需在源码侧改回 `.so`。

### 4.1 ★框架运行配置（方案书 7.3.4，运维配置非源码改动）

PVE 改为插件自建容器后**不再需要扭曲框架超时参数**，保持默认即可：

```json
{
  "server": { "worker_threads": 1, "max_timers": 10000 },
  "room": {
    "prepare_timeout_minutes": 5,
    "prepare_disconnect_grace_sec": 60,
    "all_disconnect_timeout_sec": 1800
  }
}
```

| 参数 | 默认 | 本项目取值 | 说明 |
|---|---|---|---|
| `room.prepare_timeout_minutes` | 5 | **5（保持）** | PREPARING 超时 `dissolve()`，是插件 deadline 的兜底安全网 |
| `room.prepare_disconnect_grace_sec` | 60 | **60（保持）** | 掉线保留座位宽限；插件用更短的 120s 主动清座 |
| `room.all_disconnect_timeout_sec` | 120 | **1800** | 仅 PLAYING **且全员离线**时 arm；取 1800 是为不打断 180s 逃跑/托管流程 |
| `server.max_timers` | 10000 | 10000 | 每房间 1 个 ticker + PVE 共用 1 个全局 ticker，千房 ≈1000+常数 |
| `server.worker_threads` | 1 | **1（锁死）** | 单 worker 使 strand 串行在同一 io_context |

> **测试期临时改动**：要跑"PLAYING 全员断线"用例时，可把
> `all_disconnect_timeout_sec` 临时调到 60s，测完**回写 1800**。

### 4.2 ★测 0x104A 需要开 `debug_tools`

0x104A 与其他调试通道一样，仅 `debug_tools=true` 时注册。未注册时发送 0x104A
**收不到任何响应**（框架只打 WARN 并丢弃），与"注册了但失败"表现不同。

```json
{ "debug_tools": true }
```

---

## 5. 启动服务器

```bash
cd install-debug            # Linux
./galaxy_server

cd install-release/windows-x64-mingw    # Windows
./galaxy_server.exe
```

**启动日志应看到**：

```
[INFO] [service] [sgs] rooms config loaded from config/sanguosha_rooms.json
[INFO] [service] [sgs] room defaults loaded from config/sanguosha_room_defaults.json
[INFO] [service] [sgs] game modes registered: 3
[INFO] [service] [sgs] pve global ticker started (id=N, 200 ms)
```

> 缺 `pve global ticker started`：全局定时器创建失败（触顶），PVE 的延迟回收不工作。
> 缺 `rooms config loaded`：所有建房会被拒。

---

## 6. 运行测试脚本

> ⚠️ 每次运行用全新邮箱（时间戳+随机后缀），不会撞 `EmailAlreadyExists(1003)`。
> 但 `data/galaxy.db` 与 `data/sgs_nickname_registry.tsv` 会持续增长；
> 想从零开始请先删掉这两个文件。

### 6.0 自动化覆盖清单（★本阶段**无手动测试项**）

| 场景 | 由哪个脚本覆盖 | 命令 | 耗时 |
|---|---|---|---|
| A / B / B2 / C / D / E | `test_s4b_room.py` | `--case all` | ~1 分钟 |
| G（debug_tools=false 反向） | `test_s4b_room.py` | `--case debugoff` | ~15 秒 |
| P1 / P2 / P3（巡检） | `test_s4b_patrol.py` | （无参数） | ~2 分钟 |
| **F（PVE 长稳 30 分钟）** | `test_s4b_soak.py` | `--case f`（默认 1800s） | **~31 分钟** |
| **H（PLAYING 全员断线）** | `test_s4b_soak.py` | `--case h` | ~2 分钟 |

> ✅ **场景 F 与 H 已全部脚本化，不再需要任何手动操作。**
> 此前文档把这两项写成"手动步骤"，现已由 `test_s4b_soak.py` 覆盖：
> 脚本会自动改配置、启停服务器、中途断线/重连、跑完恢复配置。
> 你只需按 6.4 的命令执行，全程无需干预。

**唯一的"手动"环节只有编译**（CMake 构建在你本地进行，沙箱不做），
不属于测试步骤。

### 6.1 主流程（开局 / 踢人 / PVE）

```bash
# Linux
python3 examples/sanguosha_cpp_plugin/tests/test_s4b_room.py \
  --server-bin ./install-debug/galaxy_server \
  --cwd ./install-debug

# Windows UCRT64（注意续行是 \ 不是 ^）
python examples/sanguosha_cpp_plugin/tests/test_s4b_room.py \
  --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
  --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw
```

可选 `--case normal | pve | debugoff | all`（默认 normal 跑 A/B/B2 + C/D + E）。

- `debugoff` 会临时把 `debug_tools` 置 false、跑完自动恢复（场景 G 需要它）；
  **该模式只跑场景 G，预期 3/3**——场景 E 依赖同一开关为 true，两者互斥（见 8.27）。
- 场景 E 带前置自检：`debug_tools=false` 时会 `[SKIP]` 而非 FAIL。

两条命令都要跑（`\` 是续行，UCRT64 是 bash，**不要用 `^`**）：

```bash
python tests/test_s4b_room.py --case all --server-bin <exe> --cwd <运行目录>
python tests/test_s4b_room.py --case debugoff --server-bin <exe> --cwd <运行目录>
```

### 6.2 巡检（防占位 / 房主不开始 / 掉线清座）

```bash
# Linux
python3 examples/sanguosha_cpp_plugin/tests/test_s4b_patrol.py \
  --server-bin ./install-debug/galaxy_server --cwd ./install-debug

# Windows UCRT64
python examples/sanguosha_cpp_plugin/tests/test_s4b_patrol.py \
  --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
  --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw
```

> 该脚本会**临时把超时配置改小**（5 / 5 / 5 / 3 秒）并重启服务器，
> 跑完**自动恢复原配置**。全程约 2 分钟。
> ⚠️ 中途 Ctrl+C 会留下被改小的配置，请手工检查
> `config/sanguosha_rooms.json` 的 `auto_kick_unready_sec` 等是否为默认值。

### 6.3 通过标志

```
============================================================
结果：NN/NN 通过
S4b 开局 / 踢人 / PVE 会话容器测试通过。
```

出现 `[SKIP]` 的行是**黑盒测不到**的项，已在本文件第 8 章给出审查结论，
不计为失败也不静默漏测。

### 6.4 长稳与全员断线（`test_s4b_soak.py`）

```bash
# Linux
python3 examples/sanguosha_cpp_plugin/tests/test_s4b_soak.py \
  --server-bin ./install-debug/galaxy_server --cwd ./install-debug

# Windows UCRT64（续行用 \ 不是 ^）
python examples/sanguosha_cpp_plugin/tests/test_s4b_soak.py \
  --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
  --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw
```

默认跑 **F + H**（约 33 分钟）。可选参数：

| 参数 | 默认 | 说明 |
|---|---|---|
| `--case f / h / all` | `all` | 只跑长稳 / 只跑全员断线 / 都跑 |
| `--duration` | `1800` | 场景 F 保持时长（秒）。**正式门禁必须 1800** |
| `--offline-at` | `300` | 第几秒断开该玩家 socket |
| `--reconnect-at` | `900` | 第几秒重新登录 |
| `--all-disc` | `60` | 场景 H 的 `all_disconnect_timeout_sec` |

> ⚠️ **`--duration 1800` 是 S5 开工前的 P0 门禁**，请至少完整跑一次并留档。
> 想先验证脚本本身是否正常，可用短参数快速自检（**不能替代正式门禁**）：
> ```bash
> python tests/test_s4b_soak.py --case f --duration 120 \
>     --offline-at 20 --reconnect-at 60 --server-bin <exe> --cwd <运行目录>
> ```

**脚本自动做的事**（无需手动）：
- 场景 F：自建 PVE 会话 → 每 5s 探活（0x1050 恒 10022、0x1042 恒 10009、
  端口可连）→ 按参数断线/重连 → 结束 0x1052 回收并断言 evt=2/3；
- 场景 H：临时把 `server.json` 的 `all_disconnect_timeout_sec` 改为 60
  （缺 `room` 段会自动补写）→ 重启服务器 → 开局 → 关闭全部 socket →
  等 75s → 重连断言 `state=0` → **自动恢复原 server.json**。

> ⚠️ 中途 Ctrl+C 会留下改过的 `server.json`，请手工确认
> `room.all_disconnect_timeout_sec` 已回写 `1800`。

---

## 7. 各场景与"怎么算通过"

场景清单：**A / B / B2 / C / D / E**（主流程）+ **G**（debugoff 反向）
+ **P1 / P2 / P3**（巡检）+ **F**（长稳）+ **H**（全员断线，可选）。
**全部由脚本覆盖，无手动项**（见 6.0 清单）。

### 场景 A：0x1044 开局校验（普通场）

| 步骤 | 期望 |
|---|---|
| 建 3 人房，第二人加入 | `code=0` |
| **非房主**发 0x1044 | `2007` NotOwner |
| 房主准备，房未满员时发 0x1044 | `2015` NotReadyToStart |
| 第三人加入，仍未全就绪时发 0x1044 | `2015`（未满员与未全就绪**同码**） |
| 全员就绪后发 0x1044 | `code=0` |
| 稍等（≥1s）后 0x1042 查询 | `state=1`(PLAYING) 且 `in_game=true` |
| 对局中第四人直接加入 | 被拒（非 0） |
| 对局中 QuickJoin | 返回的 roomId **不等于**本房 |
| 对局中**再**发 0x1044 | `2009` GameInProgress |
| 对局中发 `0x104A` | `code=0`；**立刻**查 `state` 可能仍为 1（异步） |
| 等 1.5s 后再查 | `state=0` 且所有座位 `ready=0`（就绪态重置；插件须同步清空 ready 镜像，见 8.23） |
| **PREPARING 房发 `0x104A`** | `code=0` **但状态不变**（静默 no-op） |

> ★末端等 1s 的原因：`startGame()` 是异步的（post 到 room strand），
> 返回 0 不等于已切到 PLAYING，立即查可能仍是 PREPARING。

### 场景 B：0x104E 踢人

| 步骤 | 期望 |
|---|---|
| 非房主发 0x104E | `2007` |
| 房主踢**自己** | `2016` CannotKickSelf |
| 房主踢**不在房内**的人 | `2006` NotInRoom |
| 房主踢房内他人 | `code=0` |
| 被踢者 | 收到 `PlayerKicked`（evt=4）——**须点对点补发**，见 8.24 |
| 事后（≥0.5s）查房间 | 目标已不在座位表 |

### 场景 B2：对局中踢人（判定顺序）

| 步骤 | 期望 |
|---|---|
| 满员全就绪 → 开局 → 等 1s | `code=0` |
| 对局中踢**他人** | **`2008`** NotInPreparePhase |
| 对局中踢**自己** | **`2016`**（2016 先于 2008 判定，不是 2008） |
| 对局中（存活玩家）发 LeaveRoom | 被拦截（返回非 0） |

### 场景 C：PVE 会话容器

| 步骤 | 期望 |
|---|---|
| `0x1050 seat_count=2` | `10002`（PVE 不经框架 clamp，与"钳制后静默接受"不同） |
| `seat_count=9` | `10002` |
| `seat_count=5` | `code=0`，返回 `session_id != 0` |
| 座位表 | 5 席；AI 座位 `player_id=0`；seat 0 为本人真实 id |
| AI 名称 | `["Alpha","Beta","Gamma","Delta"]`（按座位序） |
| `0x1042` 查 `room_id=0` | `10009`（PVE 无框架房间） |
| QuickJoin | 选不到 PVE |
| 已有会话再 `0x1050` | `10022` |
| PVE 玩家发 `0x1044` | `10022` |
| PVE 中建房 | 被拒 `3`（MsgIntercepted） |
| **房间列表**（`0x002A`） | 结果中**不含**该 PVE 会话 |
| **PVE 中发 `JoinRoom`** | 被拒 `3`（`onBeforePlayerEnterRoom` 拦截） |
| `0x1052` 离开 | `code=0` + 收到 `Dismiss`（evt=3） |
| 重复 `0x1052` | `10023` 会话不存在 |
| 离开后重新 `0x1050` | `code=0`（容器已回收） |

### 场景 D：N=8 AI 名单

`0x1050 seat_count=8` → AI 名为 `Alpha~Eta`（7 个，按座位序）。

### 场景 P1：防占位（不准备）

房主先准备，另两人**不**准备：

1. 约 5s 后，不准备者收到 **`AskLeave` evt=8**；
2. 再约 3s，房主收到 **`KickSuggest` evt=9**；
3. 再约 3s，全员收到 **`RoomDismiss` evt=10**；
4. 之后 `0x1042` 查该房 → `10009`。

### 场景 P2：房主不开始（跳过第②段）

房主与另一人都准备（"除房主外全就绪"成立），房主却不开始：

1. 约 5s 后，房主收到 **`AskLeave` evt=8**；
2. **不应**收到 `KickSuggest`（房主不能自踢，2016，第②段被跳过）；
3. 约 3s 后，直接 **`RoomDismiss` evt=10**。

> ⚠️ 第 2 条是**否定断言**：脚本用 `wait_for_evt_collect` 一次性等 evt=10，
> 并在沿途收集到的事件码里断言"未出现 evt=9"。**不能**先用 `wait_for_evt`
> 单独等 evt=9 等满 12s——那会把窗口内到达的 evt=10 当沿途帧丢掉，
> 导致第 3 条永远等不到（见 8.26）。

### 场景 P3：PREPARING 掉线清座

加入并准备后**直接关闭 socket**（异常断连）：

1. 约 5s 后（掉线 deadline 到期），房主收到 **`KickSuggest` evt=9**；
2. 再约 3s，全员收到 **`RoomDismiss` evt=10**。

> 掉线者本人收不到 evt=8（已断线），这是正常的。

### 场景 E：0x104A 调试终局 → PVE 延迟回收（脚本自动）

| 步骤 | 期望 |
|---|---|
| `0x1050` 创建 PVE（5 席） | `code=0`，记下 `session_id` |
| 发 `0x104A` | `code=0` |
| 等约 10s（`settle_delay` 缺省 10000ms） | 收到 **`SessionEnd` evt=2** |
| 随后 | 收到 **`Dismiss` evt=3** |
| 再发 `0x1052` | `10023`（容器已销毁） |
| 重新 `0x1050` | `code=0`（可回收后重建） |

> ★**为什么必须单独测**：`0x1052` 走"**立即**回收"，`0x104A` 走"写
> `settle_deadline_ms_` → 全局 ticker 到期 → 收尾"，**是两条不同代码路径**。
> 只测 0x1052 等于没验证延迟回收链路。
> ⚠️ 本场景需要 `debug_tools=true`（否则 0x104A 未注册）。

### 场景 G：debug_tools=false 反向用例（脚本自动，需 `--case debugoff`）

```bash
python tests/test_s4b_room.py --case debugoff \
  --server-bin <exe> --cwd <运行目录>
```

| 步骤 | 期望 |
|---|---|
| 脚本自动把 `debug_tools` 置 false 并重启 | 跑完自动恢复 |
| 发 `0x104A` | **无任何回包**（未注册 = 静默丢弃，不是错误码） |
| 交叉验证：发 `0x14FF` dev_ping | 同样无回包（同一开关） |
| 发 `0x1052` | `code=0`（业务消息不受影响） |

### 场景 F：PVE 长稳 30 分钟（★S4b P0 门禁，S5 开工前必须通过）

> ✅ **已脚本化**：`test_s4b_soak.py --case f`（默认 `--duration 1800`）。
> 无需手动操作，命令见 6.4。

脚本执行序列：

| 步骤 | 期望 |
|---|---|
| `0x1050` 创建 8 席 PVE | `code=0`，记下 `session_id` |
| 每 5s 探活（共 ~360 次） | `0x1050` 恒 `10022`（会话仍在）；`0x1042`(room=0) 恒 `10009`（无框架房间）；端口可连 |
| 第 300s 关闭 socket（掉线） | 会话**不被回收**（PVE 掉线保持，见 `on_player_disconnected` 的 PVE 分支） |
| 第 900s 重新登录同一账号 | `0x1050` → `10022`（会话仍在）；`0x1042` → `10009` |
| 满 1800s 后 `0x1052` 离开 | `code=0` + `SessionEnd`(evt=2) + `Dismiss`(evt=3) |

**判定**：全程无崩溃、无会话丢失、离开能正常回收 = 通过。

> ⚠️ 耗时 30+ 分钟，建议单独跑一次并留档。Windows Release 与 Linux Debug
> 均支持，**不需要 Linux 专属环境**。

### 场景 H：PLAYING 全员断线（可选，需临时改配置）

> ✅ **已脚本化**：`test_s4b_soak.py --case h`。脚本自动改配置、重启、
> 跑完恢复，**无需手动回写 1800**。

| 步骤 | 期望 |
|---|---|
| 脚本把 `server.json` 的 `all_disconnect_timeout_sec` 改为 `60` 并重启 | 跑完自动恢复 |
| 建 3 人房 → 全员就绪 → `0x1044` 开局 | `code=0`，`state=1` |
| 关闭**全部**客户端 socket（全员离线） | — |
| 等 75s（60 + 余量）后重连查询 | `state=0`（回到 PREPARING） |

> 该参数**仅对 PLAYING 且全员离线**生效（源码 `arm_all_disconnect_timer`），
> PVE 无框架房间不受影响。
> ⚠️ 等待窗口取 75s 而非 60s：触发后房间回 PREPARING，`end_game` 会给
> 离线玩家重新 arm `prepare_disconnect_grace`（60s），余量内查询才安全。

---

## 8. 源码审查项（我已审查，结论直接给出，你无需翻代码）

### 8.1 终检前移与竞态兜底 —— ✅ 通过

终检（身份表有该人数档）在 `handle_start_game` 内、`startGame()` **之前**完成，
失败直接回 `10020`。`on_before_game_start` 保留为兜底，返回 false 时**主动补发**
一次 `code=10020` 的 0x1044 帧给房主（`sendMessage` + 自构 wire 帧）。

> 为什么必须补发：该钩子在 room strand 返回 false **不产生回包**，房主已经收到
> `code=0` 了。不补发就是"房主看到成功、房间却没开"的静默故障。

### 8.2 踢人错误码由插件复现（SDK 返回 void）—— ✅ 通过

`kickPlayerFromRoom` 返回 `void`，插件按 `RoomEngine::kick` 的源码顺序自行判定：
`2006`(本人不在房) → `2007`(非 owner) → `2016`(踢自己) → `2008`(非 PREPARING)
→ `2006`(目标无座位)。**2016 先于 2008**，与源码一致。

### 8.3 踢人事后复核 —— ✅ 通过（异步补发，黑盒**测不到**补发本身）

kick 是 `post` 到 room strand 的**异步**操作，handler 不能阻塞等待（单 worker 下
会自锁）。插件用一次性定时器（150ms）在"下一拍"复核 `getRoomPlayers`：
目标仍在房内 → 记 ERROR 并补发 `code=10009`。

**黑盒测不到**：正常路径下踢人会成功，永远收不到这条补发。脚本只断言
"事后目标不在房内"（场景 B 最后一步）。补发路径由审查确认已实现。

### 8.4 严禁在 ticker 内调 `kickPlayerFromRoom` —— ✅ 通过（无该调用）

三段式降级的第②段只推 `KickSuggest` 事件给房主，由房主以客户端消息触发踢人。
全文件 `kickPlayerFromRoom` 只出现在 `handle_kick_player` 一处（global strand
的消息 handler，`currentCallerPlayerId()` 即发消息的房主，判定成立）。

### 8.5 ticker 回调先校验载体存活 —— ✅ 通过

`room_on_tick()` 首行 `room_table().find(roomId)`，不在表内直接 return。
框架 `timer_scheduler` 明确要求 room-bound timer callbacks MUST verify room
liveness，否则房间销毁后回调即 use-after-free。

### 8.6 房间 ticker 由框架自动 cancel —— ✅ 通过

插件**不**在 `onRoomDestroyed` 里 `cancelTimer`，只从 `g_room_ticker_index` 中
erase 反查索引（否则该 map 会随房间创建/销毁无限增长）。
PVE **全局** ticker（roomId=-1）不会随房间销毁自动取消，已在
`galaxy_plugin_shutdown` 中 `cancelTimer`。

### 8.7 定时器预算 —— ✅ 通过

普通场/竞技场每房间 1 个 ticker（`startTimer(roomId, 200, true)`）；
PVE 共用 1 个全局 ticker（`startTimer(-1, 200, true)`）。
千房规模 ≈1000 + 全局常数（PVE ticker、配置热加载、GlobalTaskQueue drain），
远低于 `server.max_timers=10000`。`startTimer` 返回 0 时记 ERROR 并置
`ticker_degraded_`（S5 的 `GameSession::start()` 会读它决定降级路径）。

### 8.8 AI 座位 `player_id=0` 约定 —— ✅ 通过

AI 座位 `player_id` 固定 0、`is_ai=true`、`ai_name` 按座位序取希腊字母词
（词池 24 个：Alpha…Omega，供将来扩展）。
**任何以 `player_id=0` 调 SDK API 的行为必须在插件层过滤**——本次审查确认
`pve_create_session` 只把 AI 座位写进 `Seat` 表与 0x104C/0x1050 响应，
**没有任何** `sendMessage(0, ...)` 之类的调用。

### 8.9 PVE 不创建框架房间 —— ✅ 通过

全文件无 `createRoom` / `joinRoom` 的 SDK 调用；PVE 路径只写 `pve_table()` /
`pve_player_index()`。故 `getPlayerRoomId(owner)` 恒为 0、房间列表不含该会话、
QuickJoin 选不到——三项黑盒已在场景 C 断言。

### 8.10 `onGameEnd` 不立即释放 session —— ✅ 通过

`on_game_end` 只做 `set_in_game(false)` + 重启段①巡检 + 更新 metadata 镜像，
**不** `clear_session()`。方案书明确：结算/积分/录像收尾可能仍通过 weak_ptr 引用。
S4b 无 GameSession，该项对 S5 生效（实现已按准绳写好）。

### 8.11 `endGame` 异步与静默 no-op —— ✅ 通过（行为与方案书一致）

`0x104A` 对框架房间调 `endGame` 后立即返回 `code=0`；非 PLAYING 时是静默 no-op
（`Room::end_game` 返回 false，SDK 层已返回 0，无任何报错）。
场景 A 的"开局后等 1s 再查"与方案书 7.7 的反向用例（PREPARING 发 0x104A 返回 0
但状态不变）均按此断言。

### 8.12 跨 strand 红线（global 不读 room_table）—— ✅ 通过

`handle_start_game` / `handle_kick_player` 在 **global strand**，一律通过
`getRoomMetadata` 读镜像（含 `mode_id` / `seat_count` / `in_game`）判断，
**没有**直接读 `room_table()`。返回值由 RAII 守卫 `galaxy_free` 释放
（本钩子在每次开局/踢人时执行，漏释放即泄漏）。

`onPlayerDisconnected` 在 global strand 要更新 room strand 的 `offline_deadline_ms_`，
走 `sendRoomSignal` → `onRoomSignal`（room strand）投递，**没有**直接写房间表。

### 8.13 事件码 8/9 为本次新增 —— ✅ 已在方案书 7.4 补登记

方案书原事件码表为 1..7 与 10，8/9 空缺。三段式降级必须能通知客户端，故补
`AskLeave=8` / `KickSuggest=9`，负载为 `AntiSquatEvt{seat, player_id, stage}`。
事件码方案扩展成本低（只加常量，不必改 `.proto` 与 `.options`）。

### 8.14 `degrade_grace_sec` 为本次新增配置 —— ✅ 已在方案书 7.3.4 补登记并修复生效

三段式**段间**宽限，缺省 15s，范围 [3,120]。测试时改小到 3s 以便快速跑完
（由 patrol 脚本自动完成并恢复）。

> ⚠️ 注意它与**触发超时**（`auto_kick_unready_sec` 等）是两回事：段①由触发超时
> 决定，段②③由本项决定。S4b 审查 B1 修复前两者被混用（详见 8.15）。

### 8.15 ★三段式降级的段间宽限 = `degrade_grace_sec`（S4b 审查 B1，已修复）

**黑盒测不到的根因**：修复前段间重置用的是**触发超时**（`auto_kick_unready_sec`）
而非宽限，于是实际时序 120s→240s→360s，而框架 `prepare_timeout_minutes=5`
在 **300s** 就 `dissolve()`——第③段**永远执行不到**，黑盒只会看到"房间被解散了"，
**无法区分**是插件第③段解散还是框架兜底解散（两者都推 evt=10）。

**已修复并审查**：① `degrade_grace_ms_` 在 `onRoomCreated` 从配置赋值（修复前
只有 struct 缺省 15000、无任何赋值点，`degrade_grace_sec` 是死配置项）；
② 三处巡检改用 `now + rc->degrade_grace_ms_`。修后 120s→135s→150s 收敛。

**验证方式**：patrol 脚本把超时改小到 5/3 后为 5s→8s→11s，三个事件全部能收到
（见场景 P1）。默认配置下可用"把 `degrade_grace_sec` 调到 3、`auto_kick_unready_sec`
调到 5"复现同样的快速收敛。

### 8.16 ★离座必须清除降级阶段（S4b 审查 B2，已修复）

**黑盒测不到的根因**：需要"收到①AskLeave → 主动离场 → **重新加入同一房间**"
这条特定序列，且残留 stage=2 时才会出现"刚进来就被解散"。常规测试不会构造。

**已修复并审查**：`on_player_leave_room`（含被踢路径）一并清除
`degrade_stage_` / `degrade_deadline_ms_`。降级状态是**一次性、与本次入座绑定**的。

### 8.17 房主变更时倒计时"重置"而非"写入"（S4b 审查 B3，已修复 + 方案书更正）

`on_room_owner_changed` 中 `owner_start_deadline_ms_.clear()`。
**不是**"给新房主写入 deadline"——若按转移时刻起算，则转移时其他人尚未就绪时，
等他们就绪时倒计时可能已过期 → **新房主刚接手就被降级**。
实际起算点仍是"除房主外全就绪成立的那一刻"（ticker 懒初始化）。方案书 7.3.1
第 7 条已同步更正。

### 8.18 0x104A 对 PVE 立即 `set_in_game(false)`（S4b 审查 B4，已修复）

方案书 7.3.2 第 4 条顺序为「③ `set_in_game(false)` 立即停 tick 驱动 → ④ 写
`settle_deadline_ms_`」。修复前只写 deadline，`in_game_` 一直为 true 直到到期，
结算窗口内对局标志仍报"进行中"。已修复。

### 8.19 终检前移与补发（S4b 审查 A2/A3，黑盒不可构造，审查确认）

见方案书 7.7 该条下的审查登记。要点：① 终检在 `startGame()` **之前**，失败直接
回 10020 且不调 `startGame()`；② `onBeforeGameStart` 拒绝时经 `sendMessage`
**补发** code=10020 的 0x1044 帧（该钩子返回 false 不产生回包，不补发即静默故障）。
**不可构造原因**：`onBeforeRoomCreate` 在建房时已做同款身份表校验，删档后房建不起来。

### 8.20 0x1106 占位战报与 0x1104 归 S5（S4b 审查 B5/B6，方案书已更正）

S4 期 `sgs_core` 尚无 `sgs_game.proto` 与 0x1100 区编解码器，"占位战报"无处可推。
方案书 7.4 的 0x104A 单元格与 7.3.1 第 4 条已补 S4 占位例外标注。

### 8.21 死字段清理（S4b 审查 B7）

`degrade_skip_kick_stage_` 已删除（"跳过第②段"实际由 `step_degrade()` 的
函数参数传递，该 map 从未被读写）。

### 8.23 ★`onGameEnd` 必须同步清空 ready 镜像（★回归发现的真 bug，已修复）

**现象**：对局结束后 0x1042 查询，仍有 `ready=1` 的座位。

**根因**：框架 `Room::end_game`（`room.cpp`）直接把 `players_` 的 `is_ready`
全部置 false，但**不会** dispatch `onPlayerReadyChanged` —— 插件没有任何钩子
能感知这次重置。插件 0x1042 读的是自己的 `ready_players_` 镜像，故停留在旧值。

**三个后果（第③条最严重）**：
① 0x1042 显示"全员仍就绪"，与事实相反；
② `on_game_end` 里"重新起算防占位 deadline"的循环被 `continue` 全部跳过
   （镜像里人人 ready），回 PREPARING 后**无人会被巡检**；
③ ticker 的"房主不开始"判定同样读本镜像 → 被误判成"其他人都就绪了"，
   从而给房主起算 `auto_kick_owner` 倒计时 —— **刚打完一局、其他人还没重新
   准备，房主就被降级**。

**修复**：`on_game_end` 中 `rc->ready_players_.clear()`。

### 8.24 ★被踢者收不到房间广播，须点对点补发（★回归发现的真 bug，已修复）

**现象**：房主踢人成功（code=0、目标确已离房），但被踢者**收不到** `evt=4`。

**根因**：框架 `RoomEngine::kick` 的顺序是
`remove_player()` → `dispatch_on_player_leave(kicked=true)` → `dispatch_on_player_kicked`。
即本钩子触发时目标**已被移出房间**，`broadcastRoom` 的接收者列表里不再有他。

**修复**：`on_player_leave_room` 的 kicked 分支在广播之外，额外用
`sendMessage` 向被踢者**点对点**补发一帧 `evt=4`（房间内其余玩家仍走广播，
需要更新座位 UI）。不补发的表现是"莫名其妙回到大厅、不知道自己被踢"。

### 8.25 PVE 推送早于响应到达 —— 脚本必须用"收集型"取响应（脚本缺陷，已修复）

**现象**：`C/离开后收到 Dismiss（evt=3）` 未收到，但 `C/0x1052 离开会话成功 code=0` 通过。

**根因（脚本侧，非服务端）**：0x1052 的 handler 在返回响应**之前**就同步推了
`SessionEnd` + `Dismiss`，故客户端先收到两帧 0x104C、后收到 0x1053 响应。
而 `req_rsp` → `recv_frame_of` 会**沿途丢弃**非目标帧 → 两帧推送被吃掉，
之后 `wait_for_pve_evt` 自然等不到。

**修复**：新增 `req_rsp_collect()`，把沿途帧一并返回；场景 C 改用
`pve_leave_collect()` 并在收集到的帧里断言 evt=2 / evt=3。
场景 E 不受影响（0x104A 是**延迟** 10s 回收，推送晚于响应）。

> ⚠️ 通用教训：**"handler 内同步推送 + 取响应"的组合必须收集沿途帧**，
> 否则会误判为"服务端没推"。S5 的对局事件同样适用。

### 8.26 ★"否定断言"必须用收集型等待（脚本缺陷，已修复）

**现象**：P2 的 `③直接 RoomDismiss（evt=10）` 未收到，但 `①AskLeave` 与
`★不收到 KickSuggest` 都通过——看起来像"第③段没执行"。

**根因（脚本侧，非服务端）**：`wait_for_evt` 会**丢弃沿途帧**（非目标 evt 直接
`continue`）。P2 里"**不应**收到 evt=9"是否定断言，必须靠"等满 12s 窗口"成立；
而这 12s 内 evt=10 在第 3s 就到达了，被当沿途帧丢掉 → 之后永远等不到。

**时序本身是正确的**（非缺陷）：房主不开始的路径是
`owner_ms(5s) → ①AskLeave → +degrade_grace(3s) → ③dismiss`，
第①段后**确实给了 grace**，只是没有第②段（不能自踢）。

**修复**：新增 `wait_for_evt_collect()`（返回 `(found, seen)`），P2 改为一次性
等 evt=10 并在 `seen` 中断言"未出现 evt=9"。顺带删除了 `wait_for_evt` 的
**重复定义**（本文件曾有两个同名函数，后者静默覆盖前者、仅 timeout 默认值不同）。

> ⚠️ 通用教训（与 8.25 同源）：**凡是"断言某帧不出现"的否定用例，都必须用
> 收集型取帧**，否则会把紧随其后的帧吃掉，误判成"服务端没发"。

### 8.27 场景 E 与 G 互斥（脚本调度缺陷，已修复）

**现象**：`--case debugoff` 时场景 E 全 FAIL（`code=-1`、evt=2/3 收不到）。

**根因**：场景 E 依赖 `debug_tools=true`（0x104A 未注册时静默无响应），
而 `debugoff` 模式正是把该开关置 false。两者**互斥**，却在调度里被同时执行。

**修复**：① `debugoff` 只跑场景 G；② 场景 E 增加**前置自检**——先用同一开关
下的 `0x14FF` dev_ping 探测，未注册则打印 `[SKIP]` 并说明原因（不算 FAIL），
避免"一连串 FAIL 却不是缺陷"的误判。

> 因此 `--case debugoff` 预期为 **3/3 通过**（仅场景 G）。场景 E 请用
> `normal` / `pve` / `all` 跑。

### 8.28 ★长稳脚本必须全程保活，收尾要重连后重试（脚本缺陷，已修复）

**现象**：F 场景前 4 项全 PASS，收尾 `0x1052` 抛
`ConnectionAbortedError: [WinError 10053]`，栈中断导致后续场景 H 未执行。

**根因（脚本侧，非服务端）**：探活块被 `not offline_done` 挡住，重连（901s）
后 socket **空置约 15 分钟无任何流量**，服务端按空闲连接关闭；收尾 `sendall`
因此失败。这也解释了"探活只有 57 次"——全部集中在掉线前的 300s 内。

**修复两点**：
① 探活改为**重连后继续**（`if sock is not None`），探活本身即保活；
② 收尾统一**重连一次**再发 `0x1052`，且全程 `try/except`（失败再重试一次），
   网络异常记 FAIL 而非抛栈——保证 H 场景不被 F 的异常带崩。

> ⚠️ 通用教训：**长稳用例里"周期性探活"同时承担保活职责**，断线窗口结束后
> 不能停；收尾操作必须假设连接已失效并重新建立。

### 8.22 S4b 未实现项（属后续阶段，本阶段不算缺口）

| 项 | 归口 | 说明 |
|---|---|---|
| `create_game_session` / 真实 GameSession | **S5.2** | S4b 的 PVE 是占位对局，不创建 GameSession |
| `0x1104 GameStartPush` / `0x1106 GameOverPush` | **S5** | 对局协议属 S5，S4b 不推 |
| 逃跑判定与记账（`trustee` / `fled`） | **8.10 / S5** | 对局中离开已拦截，但逃跑语义/AI 代打未实现 |
| 阵亡玩家放行离开 | **S5** | 需要 GameSession 的存活状态，S4b 一律拦截 |
| 观战 | **S10** | 本阶段不涉及 |

---

## 9. 故障排查速查表

| 现象 | 原因 | 处理 |
|---|---|---|
| 0x1044 一直返回 2015 | 未满员或未全就绪（二者同码） | 确认人数与 `SetReady` 都到位 |
| 0x1044 返回 10020 | 终检失败：身份表无该人数档 | 检查 `sanguosha_rooms.json` 的 `identity_table` |
| 发了开局但房间仍是 PREPARING | `startGame` 异步（post 到 room strand） | 等 ≥1s 再查 `state` |
| 对局中踢自己返回 2008 | 用例写错了 | 踢自己恒为 **2016**（先于 2008 判定） |
| 踢人返回 0 但人还在 | kick 异步执行 | 等 ≥0.5s 再查；持续失败看日志有无 `kick failed (post-check)` |
| 收不到 evt=8/9 | 超时配置没生效 | patrol 脚本会临时改小；手工跑请确认 `auto_kick_unready_sec` 等已改且**重启** |
| 房主不开始用例里房主也收到 evt=9 | 房主同时命中了防占位 | 让房主先 `SetReady`（见场景 P2 步骤） |
| 0x104A 无任何响应 | `debug_tools=false`，未注册 | 打开 `debug_tools` 并重启；未注册=静默丢弃，不是错误码 |
| PVE 创建返回 10022 | 玩家已在框架房间或已有会话 | 先离开房间 / 先 `0x1052` 离开旧会话 |
| 启动日志缺 `pve global ticker started` | 定时器触顶 | 检查 `server.max_timers` |
| 巡检用例跑得极慢 | 配置没被改小 | 确认 patrol 脚本已写入临时配置并**重启**了服务器 |
| patrol 中途 Ctrl+C | 配置停留在改小状态 | 手工把 `auto_kick_unready_sec` 等恢复默认 |

---

## 10. 本阶段交付物清单

| 文件 | 说明 |
|---|---|
| `src/plugin_main.cpp` | 0x1044/0x104E/0x104A/0x1050/0x1052 handler；房间与 PVE ticker 巡检；三段式降级（段间宽限从配置读取、离座清降级状态、房主变更重置倒计时）；对局事件登记；跨 strand 投递 |
| `src/codec/room.{hpp,cpp}` | 上述消息的 protozero 编解码；`AntiSquatEvt` / `SessionStartEvt` / `SessionEndEvt` / `DismissEvt`；事件码 8/9 |
| `src/room/room_ctx.h` | `RoomCtx` 增加降级追踪字段（`degrade_stage_` / `degrade_deadline_ms_` / `degrade_grace_ms_`）；删除死字段 `degrade_skip_kick_stage_` |
| `src/room/config_loader.{hpp,cpp}` | 新增 `degrade_grace_sec` |
| `config/sanguosha_rooms.json` | 新增 `degrade_grace_sec` |
| `tests/test_s4b_room.py` | 主流程黑盒（A/B/B2/C/D） |
| `tests/test_s4b_patrol.py` | 巡检黑盒（P1/P2/P3，临时改小超时并自动恢复） |
| `tests/test_s4b_soak.py` | 长稳黑盒（场景 F，PVE 保持 30 分钟 + 中途断线重连）+ 场景 H（PLAYING 全员断线，临时改 `server.json` 并自动恢复） |
| `docs/S4b_测试与验收.md` | 本文件 |

**无白盒测试代码**：`sgs_core/tests/` 不存在；两个 CMakeLists 均无 test 目标。

---

## 11. Windows UCRT64 特别说明

| 项 | 说明 |
|---|---|
| 续行符 | **必须是 `\`**（bash），`^` 是 CMD 的写法，用了会报 `command not found` |
| 构建类型 | 统一 **Release**（Debug 会因 ASAN 链接失败） |
| 插件后缀 | `.dll`（源码 `server.json` 的 `logic.path` 默认即 `.dll`，复制即正确） |
| 路径 | 可用 `d:/xxx` 正斜杠形式；脚本内 `--cwd` 是**运行时目录** |
| 退出码 | 若服务器异常终止，Release 下常见 `3221226505`（0xC0000409），判据是**非 0 + FATAL 日志**，不要只认数字 |

**Windows 不支持 / 必须 Linux 才能测的项**：**无。**
本阶段全部用例在 Windows UCRT64 + Release 下均可完成：

- 协议交互与平台无关；
- PVE 长稳 30 分钟在 Windows 同样可跑（只需服务器不关机）；
- 唯一"Linux 更方便"的是内存检测（ASAN），但 MinGW 无 ASAN 运行时，
  Windows 本来就不可用——而本阶段红线是**禁止白盒测试**，不依赖 ASAN。

---

## 12. 怎么算这个阶段过关

同时满足以下全部：

1. **编译**：Linux Debug 与 Windows Release 均无 warning / error；
2. **主流程**：`test_s4b_room.py` 全绿（无 FAIL），含场景 E（0x104A 延迟回收）；
3. **巡检**：`test_s4b_patrol.py` 全绿（P1 须收到 evt=8 → evt=9 → evt=10 **三段全中**）；
3b. **反向**：`--case debugoff` 场景 G 全绿（0x104A 未注册时静默无响应）；
4. **长稳**：`test_s4b_soak.py --case f`（默认 1800s）通过 —— **这是 S5 开工
   前的 P0 门禁**，必须完整跑一次（`--duration` 用默认值，不要用短参数代替）；
4b. **全员断线**：`test_s4b_soak.py --case h` 通过（可选）；
5. **无白盒测试代码**残留；
6. 上述任一项失败时，按第 9 章排查；若与方案书源码结论矛盾 → **停止进入 S5**，
   复核源码并更新方案书后再决定规避或提框架 bug。
