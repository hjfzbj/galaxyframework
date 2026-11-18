# CaduceusCore

通用的卡牌游戏服务端引擎（内部代号 GalaxyFramework）。

## 编译教程（Linux）

以 Ubuntu 24.04 LTS 为例。项目从源码编译全部第三方库，**切勿安装 `libssl-dev`、`libboost-dev` 等系统第三方库开发包**，它们会与项目源码编译版本冲突。

> 完整构建规范详见 `server_design.md` §9。本节为精简版，开发阶段始终构建 Debug 版本。

### 1. 安装工具与依赖

```bash
sudo apt update
sudo apt install -y build-essential cmake tcl perl git
```

| 包 | 用途 |
|----|------|
| `build-essential` | gcc/g++/make，编译主工程与全部第三方库 |
| `cmake` ≥ 3.20 | 构建系统 |
| `tcl` | SQLite3 构建期代码生成依赖（tclsh 8.5+） |
| `perl` | OpenSSL `Configure` 脚本依赖 |
| `git` | 克隆仓库与拉取子模块 |

### 2. 克隆仓库与拉取子模块

```bash
git clone <仓库地址> caduceuscore
cd caduceuscore
git submodule update --init --recursive
```

共 9 个子模块。Boost 含 150+ 个嵌套子模块，完整拉取约 1GB，耗时较长。拉取完成后 `git submodule status` 应显示 9 个子模块均无 `+`/`-` 前缀。

### 3. 编译第三方库（阶段一）

第三方库为独立 CMake 项目，必须先于主工程构建。

```bash
cmake -B third_party/build-debug -S third_party -DCMAKE_BUILD_TYPE=Debug
cmake --build third_party/build-debug -j2
```

产物安装至 `third_party/install/`，按 `{build_type}/{库名}/{平台-架构-编译器}/` 隔离。编译型库（abseil-cpp、openssl、sqlite3、protobuf、luajit、quickjs、zlib、libbcrypt）安装至 `install/debug/{库名}/{triplet}/`；仅头文件库（boost、nlohmann_json）平台无关，安装至 `install/release/{库名}/`。

> Debug 构建默认开启 ASAN/UBSAN，内存消耗显著高于 Release。内存受限环境下建议使用 `-j2` 而非全核并行，避免编译进程 OOM。

默认情况下已编译的库会自动跳过（产物集检测）。需要强制重建时见第 6 节。

### 4. 编译主工程（阶段二）

```bash
cmake -B build-debug -S . -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug -j2
```

可执行文件输出至 `build-debug/bin/galaxy_server`。配置阶段会校验 `third_party/install/release/` 存在（Debug 主工程默认链接 Release 第三方库），缺失则报错提示先执行阶段一。

> 如需链接 Debug 第三方库（含完整符号、可进入库源码调试），添加 `-DUSE_DEBUG_3RD=ON`，此时需先构建 `third_party/build-debug` 的 Debug 产物。

### 5. 安装与运行

```bash
cmake --install build-debug --prefix install-debug
```

部署后可执行文件位于 `install-debug/{平台-架构-编译器}/galaxy_server`。运行时需在同目录下准备 `config/server.json`、`certs/`（TLS 证书）、`plugins/`（游戏插件），详见 `server_design.md` §9。

```bash
cd install-debug/linux-x64-gcc
./galaxy_server
```

### 6. 重新编译第三方库

默认情况下已编译的库会自动跳过（通过产物集检测）。需要强制重建时：

```bash
cd /path/to/caduceuscore

# 单库重建（以 OpenSSL 为例）
cmake -DFORCE_REBUILD_OPENSSL=ON -B third_party/build-debug -S third_party -DCMAKE_BUILD_TYPE=Debug
cmake --build third_party/build-debug -j2
cmake -DFORCE_REBUILD_OPENSSL=OFF -B third_party/build-debug -S third_party -DCMAKE_BUILD_TYPE=Debug

# 全部重建
cmake -DFORCE_REBUILD_ALL=ON -B third_party/build-debug -S third_party -DCMAKE_BUILD_TYPE=Debug
cmake --build third_party/build-debug -j2
cmake -DFORCE_REBUILD_ALL=OFF -B third_party/build-debug -S third_party -DCMAKE_BUILD_TYPE=Debug
```

可用的单库选项：`FORCE_REBUILD_BOOST`、`FORCE_REBUILD_SQLITE3`、`FORCE_REBUILD_OPENSSL`、`FORCE_REBUILD_PROTOBUF`、`FORCE_REBUILD_ABSEIL_CPP`、`FORCE_REBUILD_LUAJIT`、`FORCE_REBUILD_QUICKJS`、`FORCE_REBUILD_ZLIB`、`FORCE_REBUILD_NLOHMANN_JSON`、`FORCE_REBUILD_LIBBCRYPT`。
