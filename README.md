# GalaxyFramework

用 C++ 编写的通用卡牌游戏服务器框架，编译产物为单一可执行文件 `galaxy_server`。框架全权实现与具体游戏逻辑无关的基础设施，游戏具体行为由用户以插件形式实现。

## 功能简介

- **网络与会话**：TCP / WebSocket、TLS、帧编解码与透明压缩、心跳检测、令牌认证与单端登录、重连。
- **游戏基础设施**：房间管理（房间 strand 隔离、准备/开局/结算、断线保座）、匹配调度、排行榜（排序引擎与快照恢复）、锦标赛。
- **数据与通信**：聊天频道、通知系统（游标分页）、存储引擎（乐观并发控制）、玩家货币钱包（原子购买 + 账本审计）、SQLite 持久化、定时器 / Cron、异步 HTTP、RPC 自定义消息、Before/After 消息钩子、日志系统、运行时上下文。
- **逻辑扩展方式**：框架只提供调度与基础设施，玩家属性、匹配算法、卡牌效果、奖励规则等由用户在插件中实现。当前唯一可用的宿主是 **C++ 插件**——纯 C ABI 契约头 `sdk/sdk-cpp/galaxy_plugin.h`，插件导出 `galaxy_plugin_init` / `galaxy_plugin_shutdown`，通过 `GalaxyAPI` 函数表调用框架能力、填写 `GalaxyHooks` 钩子表响应框架事件，并用 `register_handler` / `register_rpc` 注册业务消息入口。参考 `examples/sample_cpp_plugin/`。

技术栈：Boost.Asio / Beast、SQLite、OpenSSL、Protobuf、CMake。设计文档见 [`docs/server_design.md`](docs/server_design.md)。

## TODO

当前未完成、待开发的功能（依据 `docs/server_design.md` §3.2、§6.6、§9.1.5）：

- [ ] **Lua 脚本宿主（LuaJIT）**：`src/host/lua_host/`、`sdk/sdk-lua/`（`galaxy.lua` EmmyLua 注解）、`examples/sample_lua_game/`。开关 `GALAXY_ENABLE_LUA`。
- [ ] **TypeScript 脚本宿主（QuickJS）**：`src/host/ts_host/`、`sdk/sdk-ts/`（`index.d.ts` 类型定义）、`examples/sample_ts_game/`。开关 `GALAXY_ENABLE_TS`。
- [ ] **脚本运行时配套设计**：每房间独立 Lua 协程（`lua_newthread`）、多线程下每工作线程独立 `JsHost`、`pcall` / `JS_Call` 异常隔离与错误降级、强制 `worker_threads=1` 约束、`galaxy.*` API 与 `galaxy.decode` / `galaxy.encode` 绑定。
- [ ] **`worker_threads > 1` 多线程 main_io 的 const-read 安全加固**（deferred item 43）；修复前生产环境保持默认值 `1`。

> 说明：`logic.type = "lua"` / `"ts"` 目前仅打印 `host deferred` 警告并以 `host = nullptr` 继续启动，表现为服务可连接但所有钩子 no-op、业务消息无处理器。LuaJIT / QuickJS 依赖已作为子模块引入并默认定位、构建，但尚无模块链接它们；同一时刻仅一种 `logic.type` 生效，现阶段请只用 `"cpp"`。

## 编译

以 Linux 为例。需要 CMake ≥ 3.20、Ninja、C++17 编译器、`tclsh` / `perl` / `git`。**切勿安装 `libssl-dev`、`libboost-dev` 等系统第三方库开发包**，会与项目源码编译的版本冲突。

```bash
git clone <仓库地址> && cd GalaxyFramework
git submodule update --init --recursive

# 1. 第三方库（独立 CMake 项目，必须最先构建）
cmake -G Ninja -B third_party/build-release -S third_party -DCMAKE_BUILD_TYPE=Release
cmake --build third_party/build-release -j

# 2. 主工程
cmake -G Ninja -B build-release -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j

# 3. 安装
cmake --install build-release --prefix install-release
```

产物为 `install-release/{平台}-{架构}-{编译器}/galaxy_server`。Debug 构建把 `build-release` 换成 `build-debug`、`-DCMAKE_BUILD_TYPE=Debug` 即可（Debug 默认开启 ASAN/UBSAN，内存受限建议 `-j2`）。

示例插件为独立 CMake 项目（不链接框架库，仅引用 `galaxy_plugin.h`）：

```bash
cmake -G Ninja -B examples/build-release/sample_cpp_plugin -S examples/sample_cpp_plugin -DCMAKE_BUILD_TYPE=Release
cmake --build examples/build-release/sample_cpp_plugin -j
cmake --install examples/build-release/sample_cpp_plugin --prefix examples/install-release
```

运行时在 `galaxy_server` 同级目录准备 `config/server.json`（最小配置 `{}` 即可）与 `plugins/`（把示例插件放入其中，默认 `logic.path` 按可执行文件目录解析）；`data/`、`logs/` 会自动生成。然后执行 `./galaxy_server`。完整构建规范与强制重建选项见 `docs/server_design.md` §9.2.3。
