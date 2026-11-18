# sanguosha_cpp_plugin —— 三国杀卡牌游戏服务端插件

GalaxyFramework 的**独立 CMake 工程**（主框架不会 `add_subdirectory` 它）。
只 include `sdk/sdk-cpp/galaxy_plugin.h`，**不链接框架、不引用框架 `third_party/`**，
不需要 `CMAKE_PREFIX_PATH`，可独立 configure + build。

当前阶段：**S3（公告系统）**。

## 目录

```
sanguosha_cpp_plugin/
├── CMakeLists.txt              # MODULE 动态库工程
├── src/                        # 插件业务层（唯一引用 galaxy_plugin.h 的目录）
│   ├── plugin_main.cpp         # init/shutdown、34 mandatory 钩子、0x14FF dev_ping、
│   │                           #   0x1008 / 0x1000 / 0x1002 / 0x1004 / 0x1020、
│   │                           #   档案钩子、聊天钩子、60s 热加载定时器
│   ├── plugin_internal.hpp     # g_api_ + [sgs] 日志封装 + galaxy_malloc 工具
│   ├── plugin_config.hpp/.cpp  # 读 config/sanguosha.json（CWD 相对）
│   │                           #   + version / nickname / announcements 段
│   ├── codec/                  # wire 帧构建 make_push_frame + 消息编解码
│   ├── announcements.*         # S3：公告表（JSON + ISO8601 + revision）
│   ├── word_filter.*           # 敏感词（`*` 通配，60s 热加载）
│   ├── nickname_registry.*     # 昵称查重（内存权威）+ tsv 原子落盘
│   │                           #   （含每日 04:00 cron 兜底 fsync）
│   └── player_profile.*        # 玩家档案 blob（onPlayerLoaded/Save，重入幂等）
├── sgs_core/                   # 双端共享规则库（目录名 = CMake target 名 = 命名空间 sgs）
│   │                           # ★独立 CMake 工程，可整体复制后独立构建；无 tests/ 目录
│   ├── include/sgs/version.h   # SGS_CORE_VERSION / SGS_PROTOCOL_VERSION
│   ├── include/sgs/semver.h    # SemVer 2.0.0 解析与比较（S1）
│   ├── include/sgs/utf8.h      # 严格 UTF-8 解码 + CJK 判定（S2）
│   ├── include/sgs/nickname.h  # 昵称纯中文 2–4 字校验（S2，双端共用）
│   ├── src/
│   │   ├── proto/              # 字段号契约（.proto 只作契约，不参与构建）
│   └── third_party/
│       ├── nlohmann/           # nlohmann/json v3.11.3（MIT，官方发布版单头文件）
│       ├── protozero/          # protozero v1.7.1（BSD-2-Clause，header-only）
│       └── sha256/             # Brad Conte sha256（public domain，S5.1 用）
├── config/                     # 配置样例（部署时复制到运行时目录）
├── tests/                      # Python 黑盒测试
└── docs/                       # 各阶段测试与验收文档
```

## 构建（CMake ≥ 3.20，统一 Ninja）

只需编译验证，**不需要 install**（`build-*` / `install-*` 均被 `.gitignore` 忽略）。

```bash
# Linux（Debug，按方案书 2.6.1）
cmake -G Ninja -B examples/build-debug/sanguosha_cpp_plugin \
      -S examples/sanguosha_cpp_plugin -DCMAKE_BUILD_TYPE=Debug
cmake --build examples/build-debug/sanguosha_cpp_plugin -j4
# 产物：examples/build-debug/sanguosha_cpp_plugin/sanguosha_cpp_plugin.so
```

```bash
# Windows（MSYS2 UCRT64 终端；Release——MinGW 无 ASAN 运行时，Debug 会链接失败）
cmake -G Ninja -B examples/build-release/sanguosha_cpp_plugin \
      -S examples/sanguosha_cpp_plugin -DCMAKE_BUILD_TYPE=Release
cmake --build examples/build-release/sanguosha_cpp_plugin -j4
# 产物：examples/build-release/sanguosha_cpp_plugin/sanguosha_cpp_plugin.dll
```

要求：**零警告**（-Wall -Wextra -Wpedantic）。

## 部署与测试

完整步骤（含主框架构建、配置、启动、冒烟脚本、逐条验收、故障排查）见：

- **`docs/S0_测试与验收.md`** —— S0 阶段，Windows 与 Linux 两套步骤并列
- **`docs/S1_测试与验收.md`** —— S1 阶段（版本门禁），同上两套步骤
- **`docs/S2_测试与验收.md`** —— S2 阶段（账号与玩家资料），同上两套步骤
- **`docs/S3_测试与验收.md`** —— S3 阶段（公告系统），同上两套步骤

```bash
python3 tests/test_s0_smoke.py        # Linux
python  tests/test_s0_smoke.py        # Windows UCRT64

# S1：版本门禁（推荐自管模式，脚本会临时改配置并重启服务器，结束后自动恢复）
python3 tests/test_s1_version.py --server-bin <galaxy_server路径> --cwd <运行时目录>
python3 tests/test_s1_version.py --no-manage      # 手动启动服务器时只跑协议用例

# S2：账号与玩家资料（同样推荐自管模式；会临时改配置与敏感词表，结束后恢复）
python3 tests/test_s2_nickname.py --server-bin <galaxy_server路径> --cwd <运行时目录>
python3 tests/test_s2_nickname.py --no-manage     # 手动启动时跳过"重启持久化"场景

# S3：公告系统（会临时改配置与公告文件，结束后恢复）
python3 tests/test_s3_announcements.py --server-bin <galaxy_server路径> --cwd <运行时目录>
python3 tests/test_s3_announcements.py --no-manage  # 手动启动时跳过"重启"类场景
```

> 运行前请确保：服务器已启动、运行时 `config/sanguosha.json` 的 `debug_tools` 为 `true`。
>
> **测试纪律（红线）**：本工程**禁止白盒单元测试**——不存在链接 `sgs_core` 内部
> 函数/类的 test 目标，`sgs_core/tests/` 目录不存在。验收一律走 `tests/` 下的
> Python **黑盒**端到端协议用例（起真实服务器、走 TCP）；黑盒测不到的部分，
> 按各阶段《测试与验收》文档的"人工源码审查"章节执行。

> ⏱ **S2** 的敏感词热加载用例最长等待 75s；**S3** 有 3 次 60s 定时器等待，
> 总耗时约 **4 分钟**，属正常现象（公告热加载周期就是 60s）。

## 关键约定（写代码前先看）

- 插件**主动推送必须自行建帧**：`sendMessage` / `broadcastRoom` / `broadcastGlobal` 只裸写字节，
  不帧头不压缩。统一走 `sgs_plugin::codec::make_push_frame(msgId, body)`（flags 恒 0，不压缩）。
- 跨模块内存一律 `galaxy_malloc` / `galaxy_free`，禁止 `new[]` / `malloc`。
- `register_handler` 只能在 `galaxy_plugin_init` 内调用，且 msgId 必须落在 `0x1000–0xFFFF`。
- 所有回调都是 extern "C" 边界，**禁止让 C++ 异常越界**（框架侧无 catch，会直接终止进程）。
- 日志统一前缀 `[sgs]`；`log` 签名只有 `(level, message)` 两个参数，无 printf 变参。
