# S4a 测试与验收：玩法模式框架与普通场房间流

对应方案书第 7 章的 **S4a 批次**（7.8）：玩法模式注册表、两层配置、插件房间表、
普通场建房/列表/搜索/加入/准备/改配置、同 IP 标记、消息 0x1040/0x1042/0x1046/0x1048。

> 本阶段**不含**开局/踢人/PVE 容器（那是 S4b）。

---

## 0. 先理解四件事（看完再动手）

### 0.1 本阶段新增了什么

| 新增 | 作用 |
|---|---|
| `config/sanguosha_rooms.json` | **系统层**配置：锁定项 + 参数边界（管理员维护） |
| `config/sanguosha_room_defaults.json` | **用户层**配置：可改项的建房默认值 |
| `src/room/mode.h` / `mode_registry.{hpp,cpp}` | 玩法模式注册表（3 个模式） |
| `src/room/config_loader.{hpp,cpp}` | 两层配置加载与校验 |
| `src/room/room_ctx.{h,cpp}` | `RoomCtx` + 全局 `room_table()` |
| `src/codec/room.{hpp,cpp}` | 0x1040/0x1042/0x1046/0x1048 编解码 |
| `src/game/seat.h`、`pve_session_ctx.{h,cpp}` | 座位定义、PVE 表（**S4a 仅占位**） |
| `tests/test_s4a_room.py` | 黑盒测试脚本 |

### 0.2 ★最重要的一条：钳制在钩子之前

这是本阶段最容易写错断言的地方。源码 `RoomEngine::create_room` 的真实顺序：

```
① metadata>4096 → 2012      ② label>256 → 2013
③ encrypted && password>32 → 2014       ④ 已在房 → 2005
⑤ clamp：max_players <2→2，>8→8          ← ★钳制在此
⑥ onBeforeRoomCreate(..., maxPlayers=钳制后的值, ...) → 返回 0 则回错误码 3
```

**钩子永远看不到客户端的原始值**，由此决定了两条边界的真实行为：

| 客户端传 | 钳制后 | 结果 |
|---|---|---|
| 9 / 100 | 8 | **静默建成 8 人房**（合法，不该拒绝） |
| 2 / 1 / 0 / −1 | 2 | **被钩子拒绝**，回错误码 3（身份局最少 3 人） |
| 3–8 | 原值 | 正常 |

所以"人数下限 3"靠钩子兜（框架下限是 2），"上限 8"由框架钳制兜底。
**不要凭"越界就该被拒"的直觉写断言**。

### 0.3 `getPlayerRoomId` 返回 0 不是 −1

SDK 头文件注释写 "or **-1** if not in a room"，但源码 `RoomEngine::get_player_room_id()`
实际是查不到就 **return 0**。本阶段 0x1046 用它定位房间，判据是 `== 0` 表示"不在房间"。

### 0.5 ★框架消息的响应号 = 请求号 + 1（插件消息不是）

这是本阶段最容易踩、且会造成"**所有房间场景都无响应**"的坑。

`src/net/protocol_constants.hpp`：

| 请求 | 响应 |
|---|---|
| `0x0020` CreateRoom | **`0x0021`** |
| `0x0022` JoinRoom | **`0x0023`** |
| `0x0024` QuickJoin | **`0x0025`** |
| `0x0026` LeaveRoom | **`0x0027`** |
| `0x0028` SetReady | **`0x0029`** |
| `0x002A` RoomList | **`0x002B`** |

而**插件消息（`0x1000`+）是"用请求 ID 回包"**（框架对 handler 返回值自动回包），
响应号 == 请求号。

两套规则**不可混用**：若用"等同一个 ID"的写法去收框架房间响应，会永远等不到，
表现为所有建房/加入/列表场景 `code=无响应`，最后连接被中止。

### 0.4 房间列表拿不到 metadata

`getRoomList` 返回的 `GalaxyRoomSummary` 只有
`roomId/category/currentPlayers/maxPlayers/state/encrypted/locked/label`，**不含 metadata**。
所以：

- 房间列表可见的自定义信息**只有 label（≤256B）**一项 → `mode=xxx` 必须写进 label；
- 要看配置/座位/就绪态，必须走插件 `0x1042` 精确查询。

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
> 混用 MINGW64/MSYS 终端编出的 dll 加载到 UCRT64 进程会报
> "%1 不是有效的 Win32 应用程序"。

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

> **为什么 Windows 必须 Release**：框架在 `Debug` + GNU/Clang 下自动加
> `-fsanitize=address,undefined`，而 MinGW-w64 **没有 ASAN 运行时**，链接会失败
> （`cannot find -lasan`）。MSVC 不受影响，但你没有 MSVC，故统一 Release。

**Release 会失去的能力**（本阶段均不涉及）：
1. ASAN/UBSAN 内存检测 —— Windows/MinGW 即使 Debug 也用不了；
2. 运行时断言 —— 查过框架源码，**只有编译期 `static_assert`，没有运行时 `assert`**，
   所以 `NDEBUG` 无影响；
3. 覆盖率统计 —— 本阶段不涉及。

---

## 3. 构建插件（S4a 交付物）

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

**成功标志（两个平台都要满足）**：

- 输出中**没有任何 `warning:` 或 `error:`**；
- 产出 `libsgs_core.a`（Linux）/ `sgs_core.lib`（Windows）与
  `sanguosha_cpp_plugin.so` / `.dll`；
- **无** `test_sgs_core` 目标（白盒单元测试已按红线删除，不得再建）。

> 本阶段只需**编译验证**，不需要 `cmake --install`。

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

> ⚠️ **本阶段新增两个配置文件，别漏拷**：
> `config/sanguosha_rooms.json` 与 `config/sanguosha_room_defaults.json`。
> 漏了会导致所有建房被拒（模式表为空）。

源码 `config/server.json` 中 `logic.path` **默认即 `.dll`**（唯一核心源），复制即正确、勿改运行时文件：

```json
{ "logic": { "type": "cpp", "path": "plugins/sanguosha_cpp_plugin.dll" } }
```

★若确需调整，先改源码样例再重新复制（总体方案书 2.6.1）；Linux 部署才需在源码侧改回 `.so`。

---

## 5. 启动服务器

```bash
cd install-debug            # Linux
./galaxy_server

cd install-release/windows-x64-mingw    # Windows
./galaxy_server.exe
```

**启动日志中应看到这几行**（缺了就要排查）：

```
[INFO] [service] [sgs] rooms config loaded from config/sanguosha_rooms.json
[INFO] [service] [sgs] room defaults loaded from config/sanguosha_room_defaults.json
[INFO] [service] [sgs] game modes registered: 3
```

> 若看到 `rooms config load failed`：路径不对或 JSON 非法。
> 与版本门槛不同，**房间配置错误不会导致启动失败**，只会让建房全被拒。

---

## 6. 运行测试脚本

> ⚠️ **每次运行会用全新邮箱**（带时间戳+随机后缀），不会撞
> `EmailAlreadyExists(1003)`。但 `data/galaxy.db` 与
> `data/sgs_nickname_registry.tsv` 会持续增长；想从零开始请先删掉这两个文件。

### 方式一：脚本自管服务器（推荐）

```bash
# Linux
python3 examples/sanguosha_cpp_plugin/tests/test_s4a_room.py \
  --server-bin ./install-debug/galaxy_server \
  --cwd ./install-debug

# Windows UCRT64
python examples/sanguosha_cpp_plugin/tests/test_s4a_room.py \
  --server-bin d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw/galaxy_server.exe \
  --cwd d:/trae_project/GalaxyFramework/install-release/windows-x64-mingw
```

### 方式二：手动启动服务器

```bash
python tests/test_s4a_room.py --no-manage
```

### 通过标志

```
============================================================
结果：NN/NN 通过
S4a 玩法模式与普通场房间流测试通过。
```

---

## 7. 各场景与"怎么算通过"

> 场景清单：A / B / C / D / E-F-G / H / H2 / I / J / K / L /
> **M（座位号跨通道一致性）** / **N（0x1048 payload ≤512B）**。

### 场景 A：0x1040 查询模式信息

断言：code=0；至少 3 个模式；含 `identity_normal`/`identity_pve`/`identity_arena`；
`identity_normal` 的 `min_seats=3`、`max_seats=8`。

### 场景 B：建房人数边界（★按 0.2 的钳制顺序断言）

| 传值 | 期望 |
|---|---|
| 3 / 5 / 8 | code=0，建成 |
| 9 / 100 | **code=0，建成 8 人房**（不是拒绝） |
| 2 / 1 / 0 / −1 | **code=3**（被 `onBeforeRoomCreate` 拒绝） |

### 场景 C：建房长度硬校验

| 构造 | 期望错误码 |
|---|---|
| metadata 4097 字节 | `2012` |
| label 超过 256 字节 | `2013` |
| 加密房 password 33 字节 | `2014` |

这三条**早于插件钩子**，不受插件错误码影响。

### 场景 D：metadata.mode_id 强制

| 构造 | 期望 |
|---|---|
| metadata 缺 `mode_id` | code=3 |
| label 缺 `mode=` | code=3 |
| metadata 与 label 的 mode 不一致 | code=3 |
| 用 `identity_pve` 建框架房 | code=3（PVE 的 `use_framework_room=false`） |

### 场景 E/F/G：列表 / 加入 / 查询 / 准备

- 房间列表（label=`mode=identity_normal`）含该房；
- `0x1042` 返回 `mode_id=identity_normal`、座位 1 人；
- 第二人加入成功，房主收到 `0x1048 PlayerJoin`（evt=1）；
- **同 IP 触发 `SameIpMark`（evt=6）**：本机所有连接都来自 127.0.0.1，必然命中。
  > 方案书 7.3.1 第 8 条：仅标记不踢。
  > ⚠️ 因此"不同 IP 无标记"这条**本机无法黑盒验证**（所有客户端同址），
  > 需多机或改 hosts 才能构造，本阶段标记为**环境受限不测**。
- 第二人准备，房主收到 `PlayerReady`（evt=3）；
- 再查 `0x1042`：2 个座位，第二人 `ready=1`。

### 场景 H：0x1046 改配置

| 构造 | 期望 |
|---|---|
| 非房主改 | `2007` |
| 房主改 `play_time_sec=60`，三态字段传 −1 | `code=0` |
| `play_time_sec=999`（越界） | `10002` |
| 改 `seat_count`（锁定项） | `10001` |

> ★**"不改"有两种约定，切勿混用**：数值字段 `0`=不改；
> 三态字段 `allow_chat`/`allow_spectate` **−1=不改、0=关闭、1=开启**。
>
> ★**不传 = proto3 默认值 0 = 关闭**（不是"不改"）。
> 故 `UpdateRoomConfigReq::allow_chat` 的 struct 默认值是 **0**，
> 客户端想"不改"必须**显式传 −1**。
> 曾误设为 −1，导致"只改 play_time_sec"时聊天开关被保留，
> 与方案书 7.4"服务端按 0 解释为关闭"矛盾。
>
> ★断言注意：`GameConfig.allow_chat` 是 **bool**，`false` 是 proto3
> 默认值、**不产生字节**。故"已关闭"时 0x1042 的包里**没有该字段**，
> 测试读取必须 `pb_get_int(cfgf, 3, 0)` 缺省 0，不能用 `-1` 当哨兵
> （否则显示 `-1` 造成假失败）。
> proto3 下不传即 0，会被服务端解释为"关闭"——客户端必须显式传 −1。

### 场景 H2：0x1046 三态字段"不传"语义（★proto3 默认值坑）

| 步骤 | 期望 |
|---|---|
| 显式传 `allow_chat=1` | code=0，聊天开启 |
| 只改 `play_time_sec=45`，**不传 allow_chat** | code=0 |
| 用 0x1042 复核 | `allow_chat=0`（**被按 0 解释成关闭**）、`play_time_sec=45` |

> 这条用例锁死"proto3 下不传字段 = 默认值 0 = 关闭"的行为，
> 防止客户端沿用 proto2 习惯"不填即不改"而**静默关掉**聊天。
> 同时验证 `play_time_sec=45` 未被前一次改动冲掉（配置以房间当前值为基线）。

### 场景 K：快速加入（QuickJoin，仅按 category 过滤）

新玩家发 `0x0024` 带 category=`sanguosha_identity` → code=0 且返回有效 room_id。
（框架内部挑"同 category + 未满 + 未加密 + 未 locked + PREPARING + 本人未 fled"
中 **roomId 最大者**，不能指定 label/子类。）

### 场景 L：空房自动解散

唯一成员离开 → 框架自动解散空房 → `onRoomDestroyed` 从插件表 erase →
再次 `0x1042` 查询该 room_id 返回 **10009**。

### 场景 G（补充）：同 IP 标记现在在第二人加入时触发

房主 IP 由 `onBeforeRoomCreate` 用 `getPlayerIp` 抓取后，第二人加入即可与房主
比到同址（127.0.0.1）→ 推 `evt=6`。脚本用 `wait_for_evts` **同时等**
`PlayerJoin` + `SameIpMark`，避免连发时先到的那条被丢弃。

### 场景 I：0x1048 自构帧验证

能持续收到**结构合法**的 0x1048 帧且连接未断，即说明建帧正确。
（推送走 `broadcastRoom`，该 API **不建帧、不压缩**，插件必须自行拼
`[4B len][2B msgId][1B flags=0][1B ser_type=0][payload]`。
漏建帧 → 客户端长度校验失败直接断连，**服务端一行报错都没有**。）

### 场景 J：离开房间

第二人离开后，房主收到 `PlayerLeave`（evt=2）或 `OwnerChanged`（evt=5）。

### 场景 M：座位号跨通道一致性（0x1048 推送 vs 0x1042 查询）

> 方案书 7.7（本轮新增用例）：`seats[].seat` 必须取自插件权威座位表
> `RoomCtx::seats_`，不得用 `getRoomPlayers` 数组下标。

- 建房 → 两人加入，记录每条 `PlayerJoin` 推送的 `seat`；
- `0x1042` 查询 → 每个玩家的 `seat` 与推送记录**逐个一致**；
- **★关键步骤：让其中一人离开后再查** → 剩余玩家座位号**仍与推送一致**
  （座位空洞不被压缩）。

> ★为什么必须"中途离开再查"：`seats_` 按最小未占用下标分配，满员时
> `{0,1,2}` 与数组下标恰好相同，不留空洞**根本测不出差异**。
> 修复前这里剩余玩家会被压缩成连续下标（p3 从 2 变 1），与推送值冲突。

### 场景 N：0x1048 payload ≤512B（8 席满员）

> 方案书 7.7 第 13 条。

- 建 8 人房并加满，逐条断言收到的每个 0x1048 帧 **payload ≤512B** 且可解码；
- 并断言 `PlayerJoinEvt` **只携带 1 个 `SeatBrief`**（增量，非全量座位表）。

> ★这条用例真正的价值不是验证"实现写对了"，而是**锁死"单事件只传增量"**。
> 一旦改成"PlayerJoin 携带全量座位表"（看似方便客户端），8 席满员时 payload
> 会逼近/超过 512B → 服务端丢弃事件、客户端**无感知**地漂移。
> 改动 `push_player_join` 使其携带全量座位表，本用例会失败。

---

## 8. 源码审查项（我已审查，结论直接给出，你无需翻代码）

### 8.1 钳制顺序与钩子所见值 —— ✅ 通过

`onBeforeRoomCreate` 拿到的 `maxPlayers` 是钳制后的值，实现里直接用它做
`[seat_min, seat_max]` 校验，符合 0.2 的结论。**不会**出现"传 9 被误拒"或
"传 2 被误放行"。

### 8.2 `getPlayerRoomId` 返回 0 —— ✅ 通过

0x1046 中判据为 `room_id == 0` → 返回 2006。
**没有**沿用 SDK 注释里的 −1（那是错的）。

### 8.3 `getRoomPlayers` 返回值已释放 —— ✅ 通过

`GalaxyBuffer` 的 `.data` 由 `galaxy_malloc` 分配，实现中在解析完
playerId 列表后调用 `galaxy_free` 释放，且 `.data != nullptr` 时才释放。
本消息非热路径，但漏了每次查询都泄漏一块。

### 8.4 `onBeforePlayerEnterRoom` 不读 room strand 状态 —— ✅ 通过

该钩子在 **global strand 同步执行**（源码注释明确 "must not access
room-internal mutable state"），而 `RoomCtx` 是 room strand 独占。
实现中只查 `pve_player_index()`（global strand 数据），**没有**读 `room_table()`。

### 8.5 推送自构帧 —— ✅ 通过

所有 0x1048 推送都经 `push_room_event()` → `codec::make_push_frame()`，
flags 恒 0（插件无 deflate 源码，不能压缩）。

### 8.6 事件 payload 512B 上限 —— ✅ 通过（运行时校验，超限主动丢弃并记 ERROR）

`push_room_event()` 在编码后检查 `body.size() > 512` 则**不发送**并记 ERROR。
这是运行时校验（protozero 无静态上限），防止客户端解码失败后**静默丢弃**导致状态漂移。

实现上还遵守了"单事件只传增量"：`PlayerJoin` 只带该座位，
全量座位表走 `0x1042`，避免 8 席满员时逼近上限。

> ★该约定由**场景 N** 回归锁死（断言 `PlayerJoinEvt` 只含 1 个 `SeatBrief`
> 且 payload ≤512B）。若改动 `push_player_join` 等使其携带全量座位表，
> 场景 N 会失败——这就是它的防线作用。

### 8.7 `room_table()` 定义在 .cpp —— ✅ 通过

定义在 `room_ctx.cpp`，用函数内 `static` 保证单实例。
**没有**在头文件里写 `static std::unordered_map`（那样每个编译单元各持一份副本，
表现为"房间明明存在却查不到"）。`pve_table()` / `pve_player_index()` 同理。

### 8.8 两层配置分离 —— ✅ 通过

- 系统层 `sanguosha_rooms.json`：锁定项 + 边界 + 身份表；
- 用户层 `sanguosha_room_defaults.json`：可改项默认值；
- `build_default_config()` 先取系统层，再用用户层**只覆盖可改项**
  （`seat_count` 属锁定项，不被覆盖）。
- 用户层缺失/损坏只记 WARN 并回退系统层默认值，**不阻断建房**。

### 8.9 身份表不使用"继承占位" —— ✅ 通过

`identity_pve` 的身份表在 JSON 中**完整展开**，与 `identity_normal` 逐项一致。
加载器不支持继承，若写成"同 identity_normal"会被静默忽略（该档判定为不存在）。

### 8.10 消息注册仍在 init 内 —— ✅ 通过

0x1040/0x1042/0x1046 三个 handler 的 `register_handler` 都在
`galaxy_plugin_init` 内，且在模式表加载**之后**（handler 一旦注册就可能立刻被调用）。
init 之外注册会"成功返回但永不生效"，且无任何报错。

### 8.11 `sgs_core` 依赖红线 —— ✅ 通过

`Seat` / `PveSessionCtx` / `RoomCtx` 都在 `sgs_plugin` 命名空间、位于插件层
`src/`，**不属于** `sgs_core`。`sgs_core` 仍只含 semver / utf8 / nickname /
protozero / sha256，零框架头、零 I/O。

### 8.11b 房主归属用 getRoomOwner（已修 bug） —— ✅ 通过

初版在 `onRoomCreated` 把 `owner_player_id_` 置 0，指望"首个进入者补写"。
**这是错的**：框架**不会**为建房者触发 `onPlayerEnterRoom`
（`room_engine.cpp` 只在 join 路径 dispatch，`onRoomCreated` 的 ctx 甚至是
`player_id=0`）。结果"首个进入者"是第一个加入的**其他人**，房主被误记成他，
表现为：房主改配置被拒 2007、非房主反而能改、`0x1042` 的 `owner_seat` 指错。

现改为在 `onRoomCreated` 用 `getRoomOwner(roomId)` 取真实房主（该 API 的
strand 是 global or room，此处可用），并补登记其 seat 0。

### 8.11c 同 IP 标记的 IP 来源 —— ⚠️ 本轮更正（原结论"需第三人"已作废）

**原结论（已作废）**：曾认为"建房者不经过 `onPlayerEnterRoom` → 拿不到房主
IP → 需等第三个加入者才能判定同 IP"。

**更正**：根因不是"建房者不进钩子"，而是**房间钩子的 `ctx.clientIp` 恒为空**
（见 9.7）。按原写法，房主 IP 与加入者 IP **都是空串**，于是：
① 正确的比对下**永远比不到**；② 旧的"空串==空串"错误比对下则**全员被误标**。

**现修法**：在 global strand 钩子用 `getPlayerIp` 抓真实 IP 并暂存：
房主走 `onBeforeRoomCreate`，加入者走 `onBeforePlayerEnterRoom`；
room strand 的 `onPlayerEnterRoom` 取用（一次性消费）。

**连带修正**：现在**第二个**人加入时就能比到房主（同为 127.0.0.1）→ 推 `evt=6`。
测试脚本已改为在**第二人加入**时断言，并用 `wait_for_evts` **同时等**
`PlayerJoin` + `SameIpMark`（连发两条，单等会把先到的那条丢掉）。

### 8.11b 房主登记（已修 bug）—— ✅ 通过

两条框架事实叠加，曾导致房主被记成"第一个加入的人"：

1. `onRoomCreated` 钩子**不带 creatorId**（签名只有
   roomId/category/maxPlayers/metadata/label）；
2. 框架**不为建房者触发 `onPlayerEnterRoom`**（只在 join 路径 dispatch）。

于是"房主留 0、等首个进入者补写"的写法，实际会把房主记成第一个加入的
**其他人**。表现：**房主改配置被拒 2007，非房主反而能改**；`0x1042` 的
`owner_seat` 指向错误座位。

现修法：在 `onBeforeRoomCreate`（唯一带 creatorId 的钩子）暂存创建者与
`ctx->clientIp` → `onRoomCreated` 取用并补登记 seat 0 与 IP；消息 handler
（global strand）再用 `getRoomOwner` 实时解析兜底。

> 附带修复：建房者不登记 IP 时，同 IP 标记永远比不到房主（`same_ip=0`）。

### 8.11d RoomListResponse 的 repeated 是 packed 编码 —— ✅ 脚本已处理

proto3 的 repeated 标量默认**打包编码**：整组值塞进一个 wire type 2 的
LEN 记录。`room_ids(2)`/`max_players(5)` 解析出来是**一个 bytes**，
不是列表。测试脚本用 `pb_get_int_list()` 解包，否则
"按 room_id 定位"永远找不到（表现为 `max_players=None`）。

### 8.12 座位按下标唯一（已修 bug） —— ✅ 通过

初版写成 `seat = seats_.size()`，有人离开后再加入会**撞号**：
`A(0) B(1) → A 离开 → size=1 → C 加入得 seat=1`，与 B 重复。
方案书 7.3 ④ 要求 `seats_[i].seat == i`（0..N-1 连续可索引）。
现改为取**最小未占用下标**。

### 8.13 房间配置以"当前值"为基线（已修 bug） —— ✅ 通过

初版 0x1046 每次都从**模式默认值**重建 cfg，导致"先改 play_time_sec
再改 allow_chat"会把前一次改动冲掉。现 `RoomCtx::cfg_` 保存房间当前配置，
建房时初始化，0x1046 成功后就地更新并回写。`0x1042` 也返回 `rc->cfg_`
（当前值）而非默认值。

### 8.14 配置镜像写入 metadata（方案书 7.2）—— ✅ 通过（**仅在 0x1046**）

`0x1046` 改配置成功后通过 `setRoomMetadata` 写回，metadata 必含 `mode_id`。

> ⚠️ **不在 `onRoomCreated` 里写**：该钩子与 `setRoomMetadata` 可能同属 room
> strand，重入调用有死锁风险（表现为"建一个房后服务器不再响应任何请求"）。
> 建房时的 `mode_id` 由客户端随 `CreateRoomRequest.metadata` 传入，
> 插件已在 `onBeforeRoomCreate` 校验，无需回写。

### 8.14b 配置镜像写入 metadata（方案书 7.2，已补，仅 0x1046） —— ✅ 通过

`RoomCtx` 的配置变更会通过 `setRoomMetadata` 写回房间 metadata，
且 **metadata 必含 `mode_id` 键**（`onBeforePlayerEnterRoom` 等钩子靠
`getRoomMetadata` 反查模式）。

> 说明：`getRoomList` 返回的 `GalaxyRoomSummary` **不含 metadata**，
> 所以镜像对列表页不可见，但对插件钩子可见 —— 这正是 7.2 的意图。

### 8.15 `ctx->clientIp` 是真实字段 —— ✅ 通过

`GalaxyRuntimeContext.clientIp` 确实存在（`galaxy_plugin.h:113`），
同 IP 标记直接取它，**不需要**调 `getPlayerIp`（后者是 global strand only，
且返回 `char*` 需 `galaxy_free`）。

### 8.16 S4 阶段不创建 GameSession —— ✅ 通过（占位语义，符合 7.3.2 第 5 条）

`RoomCtx::set_session()` 与 `PveSessionCtx::set_session()` 在 S4 都把
`tick_cb_` 置空。GameSession 是 S5.2 的交付物，届时替换为 weak_ptr 捕获实现
（代码里已留好注释与正确写法）。

---

## 9. 源码审查补充结论（本轮新增，黑盒测不到或需登记）

### 9.1 座位号权威来源 —— 已发现并修复（0x1042 曾与 0x1048 不一致）

**问题**：`handle_query_room` 忽略 `rc->seats_`，用 `getRoomPlayers` 数组的
**下标**当座位号；而 `onPlayerEnterRoom` 按"最小未占用下标"写入 `seats_` 并推送。
`seats_` 在有人离开后留空洞（`0,2`），下标永远连续（`0,1`），
于是一次离开后两个通道给出**不同座位号** → 客户端状态漂移
（座位 UI 错位、同 IP 标记打错人、房主高亮指错）。

**修复**：查询改为取 `rc->seats_`（方案书 7.3 ④ 的权威侧），
查不到时回退下标并记 WARN。由**场景 M** 回归锁死。

### 9.2 同 IP 标记：空 IP 视为"未知"而非"相同" —— 已修复

`ctx->clientIp` 缺失时多个玩家的 IP 都是空串、字符串相等成立 → **全体被误标
"同 IP"**。同 IP 标记属防作弊语境的敏感提示，标错无法撤回。
修复：未知 IP 不参与比对（既不误标他人，也不被他人误标）。

**黑盒测不到**：需"钩子上下文不带 clientIp"的环境，当前无法构造。
结论由源码审查给出。

### 9.3 `setRoomMetadata` 是异步的（`post`），不存在"同 strand 死锁" —— 结论修正

代码注释曾写"建房时不能写 metadata，`onRoomCreated` 与 `setRoomMetadata`
可能同属 room strand，重入有死锁风险"。**该说法与框架源码不符**：
`RoomEngine::set_room_metadata`（`room_engine.cpp`）内部是
`boost::asio::post(room->strand(), ...)`，属**异步非阻塞**——即使调用方已在
room strand 上，也只是把任务排入同一 strand 队列稍后执行，不会死锁。

**行为保持不变**（仍不在建房时补写），真实理由是"暂无下游依赖 + 少一次
room strand 任务"：建房时的 `mode_id` 由客户端经 `CreateRoomRequest.metadata`
传入并被 `onBeforeRoomCreate` 校验，`getRoomMetadata` 本就能取到；
插件配置镜像只在 `0x1046` 成功后写入。注释已更正。

### 9.4 `onBeforePlayerEnterRoom` 的 metadata 反查 —— S4a 无缺口，S4b 必做

S4a 该钩子只实现了 PVE 分支，**尚未**调用 `getRoomMetadata`/`getRoomLabel`。
**当前阶段功能无缺口**：无 `0x1044`，房间进不了 PLAYING；且普通场 PLAYING
必满员，`is_full()` 先命中返 2002。

**S4b 实现开局后必须补上**，并严格遵守：返回值**成对 `galaxy_free` 释放**
（`GalaxyBuffer.data` 与 `char*` 都要，即使 `.length==0`）；
本钩子在**每次加入**时同步执行，属热路径，建议 RAII 封装防异常路径漏释放。

### 9.5 "不同 IP 无标记"反向用例 —— 黑盒不可测

方案书 7.7 要求"不同 IP 无标记"，但所有测试客户端都在 `127.0.0.1`
（脚本注释亦自承），**单机环境无法构造不同 IP**。

**审查结论**：`push_same_ip()` 仅在 `same_ip_with` 非空时调用，
比对为字符串相等且已按 9.2 排除空 IP——故"IP 不同 → 不相等 → 不推送"成立。
需多机/多网卡环境才能真正跑该反向用例。

### 9.6 房间配置加载失败时 0x1040 返回空列表 —— 已修复

早期实现无条件注册三个模式，于是配置加载失败时仍下发"看起来可用"的模式列表，
但 `default_cfg.mode_id` 为空串、且此时任何建房都会被拒——
**UI 显示可玩、实际必然失败**。

修复：配置加载失败时**不注册**模式 → `0x1040` 返回空列表，
运维由 ERROR 日志立即定位。

---

### 9.7 ★房间钩子的 `ctx.clientIp` **恒为空**（框架事实，影响同 IP 标记）

`RoomEngine::make_room_context`（`room_engine.cpp`）注释明确：
*"room hooks are not connection-scoped, so sessionId=0 and clientIp/clientPort
are empty"*，且 `ctx.clientIp = std::string{}`。
`onBeforeRoomCreate` / `onRoomCreated` / `onBeforePlayerEnterRoom` /
`onPlayerEnterRoom` **全部**走这个构造 —— 故方案书 7.3.1 第 8 条原写的
"用 hook 上下文自带的 `ctx.clientIp`"**不可用**（恒为空串）。

**修复**：`getPlayerIp`（global strand only，返回 `char*` 需 `galaxy_free`）
只能在 global strand 钩子调用，故改为"global 钩子抓 IP → 暂存 → room 钩子用"：
房主经 `onBeforeRoomCreate`，加入者经 `onBeforePlayerEnterRoom`。

**这条为什么重要**：空串不是"无 IP"，而是"**未知**"。若继续按空串比对，
**房间内所有玩家都会被标记同 IP**（空串==空串）——同 IP 是防作弊语境的敏感
提示，全员误标且无法撤回。故同时加入"未知 IP 不参与比对"的判定。

## 10. 故障排查速查表

| 现象 | 原因 | 处理 |
|---|---|---|
| 启动日志无 `rooms config loaded` | `sanguosha_rooms.json` 没拷到 `config/` | 拷贝两个新配置文件 |
| 所有建房都返回 3 | 模式表为空（配置没加载） | 查启动日志有无 `game modes registered: 3` |
| 建房返回 3 但配置正常 | metadata/label 缺 `mode_id`/`mode=` 或两者不一致 | 见场景 D |
| 传 9 被拒绝 | 断言写错了（应建成 8 人房） | 见 0.2，按钳制顺序断言 |
| 收不到 0x1048 | 推送积压在缓冲区没读走 | 读帧前先 `drain`（脚本已处理） |
| `code=-1` | 用 −1 做哨兵读 proto3 默认值字段 | 成功时该字段不产生字节，必须缺省读 0 |
| Windows 主框架链接失败 | Debug 下自动加 ASAN，MinGW 无运行时 | 改用 Release（见第 2 节） |
| `0x1042` 查到的座位号与 `0x1048` 推送的不一致 | 老版本 bug：查询用了 `getRoomPlayers` 数组下标 | 已修复（见 9.1）；由场景 M 回归锁死 |
| 全体玩家被标记"同 IP" | `clientIp` 为空被当成相同（空串==空串） | 已修复：未知 IP 不参与比对（见 9.2） |

---

## 11. 本阶段交付物清单

```
examples/sanguosha_cpp_plugin/
├── CMakeLists.txt（改）            新增 room/game/codec 源文件
├── config/
│   ├── sanguosha.json（改）        新增 room 段
│   ├── sanguosha_rooms.json（新增）     系统层房间配置
│   └── sanguosha_room_defaults.json（新增） 用户层默认值
├── src/
│   ├── plugin_main.cpp（改）       房间钩子实装 + 0x1040/0x1042/0x1046 + 模式注册
│   ├── plugin_config.{hpp,cpp}（改）room 段
│   ├── codec/room.{hpp,cpp}（新增）
│   ├── room/mode.h（新增）
│   ├── room/mode_registry.{hpp,cpp}（新增）
│   ├── room/room_ctx.{h,cpp}（新增）
│   ├── room/config_loader.{hpp,cpp}（新增）
│   ├── game/seat.h（新增）
│   └── game/pve_session_ctx.{h,cpp}（新增，S4a 占位）
├── sgs_core/src/proto/sgs_room.proto（新增）  字段号契约（不参与构建）
├── tests/test_s4a_room.py（新增）
└── docs/S4a_测试与验收.md（本文）
```

### 本阶段不做、留给 S4b / 后续阶段

- 开局（0x1044）与踢人（0x104E）—— S4b
- PVE 会话容器完整实现（0x1050/0x1052/0x104C + 全局 ticker + AI 名单）—— S4b
- 防占位 / 房主不开始 / 掉线清座的三段式降级 —— S4b
- 房间级 200ms ticker —— S4b
- 真实 `GameSession` 与规则引擎 —— S5.2
- `IModeRules` 分派（当前 `rules_factory` 恒为 nullptr）—— S5.2
- 竞技场匹配建房 —— S8

---

## 12. Windows UCRT64 特别说明

### 11.1 本阶段 Windows 下**需要注意**的差异

- 主框架与插件统一 **Release**（见第 2 节 ASAN 原因）；
- 源码 `config/server.json` 的 `logic.path` 默认即 `.dll`，复制即正确，**不要再改运行时配置**（总体方案书 2.6.1）；
- 路径分隔符：脚本参数用 `/` 或 `\\` 均可，但 `--cwd` 要指向**运行目录**
  （即含 `config/`、`data/`、`plugins/` 的那一层）。

### 11.2 Windows 下**不支持**的测试项

**本阶段无。** 全部场景（A–J）在 UCRT64 + Release 下均可完成。

（后续 S4b 的"长稳 30 分钟"与定时器相关场景仍可在 Windows 跑，
但 ASAN/UBSAN 类内存检测只能在 Linux 做。）
