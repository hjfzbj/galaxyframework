# GalaxyFramework 通用卡牌游戏服务器框架 – 最终方案文档 (v6.0)

**状态**: 实施就绪  
**目标**: 提供一份精确、无歧义、完整的服务器框架设计，包含工程结构、SDK 交付规范、构建规范及跨平台约束，严格区分基础设施与游戏逻辑，可直接据此编码。

---

## 1. 项目概述与第三方依赖工程规范

GalaxyFramework 是一个用 C++ 编写的通用卡牌游戏服务器框架，编译产物为单一可执行文件 `galaxy_server`。框架提供网络通信、会话管理、房间管理、匹配调度、排行榜引擎（含自动重置）、锦标赛系统、聊天系统、通知系统（游标分页）、存储引擎（乐观并发控制）、玩家货币钱包（原子购买+账本审计）、RPC 自定义消息、Before/After 消息钩子、HTTP 异步请求、运行时上下文、定时任务、持久化等**与具体游戏逻辑无关的基础设施**。所有游戏具体行为（玩家属性定义、匹配算法、排行榜计算规则、卡牌效果、锦标赛奖励、商店物品定义、道具效果等）均由用户通过插件/脚本实现。

**技术栈**：Boost.Asio（网络）、Boost.Beast（WebSocket / HTTP 客户端）、SQLite（数据库）、CMake（构建）、OpenSSL（TLS）、Protobuf（序列化）。

### 1.1 第三方依赖清单与 License 合规

本项目计划闭源商用，所有第三方库的 License 已逐一审核，均不包含 GPLv3 等强 Copyleft 条款，兼容闭源商用场景。

| 依赖库 | 官方仓库地址 | 理论下界（构建期不校验） | 推荐版本（§9.3 实测确认） | License |
|--------|-------------|----------------------|------------------------|---------|
| Boost (Asio, Beast, System) | https://github.com/boostorg/boost | 1.72.0 | 1.91.0 | BSL-1.0 |
| SQLite3 | https://github.com/sqlite/sqlite | 3.30.0 | 3.53.3 | Public Domain |
| OpenSSL | https://github.com/openssl/openssl | 3.0.0 | 3.5.7 (LTS) | Apache 2.0 |
| Protocol Buffers | https://github.com/protocolbuffers/protobuf | 21.0 (C++ 4.21.0) | 35.1 (C++ 7.35.1) | 3-Clause BSD |
| abseil-cpp | https://github.com/abseil/abseil-cpp | 20230125.0 | 20260526.0 | Apache 2.0 |
| LuaJIT | https://github.com/LuaJIT/LuaJIT | 2.0.5 | 2.1.0 (ROLLING) | MIT |
| QuickJS | https://github.com/bellard/quickjs | 2021-03-27 | 2026-06-04 | MIT |
| zlib | https://github.com/madler/zlib | 1.2.11 | 1.3.2 | zlib License |
| nlohmann/json | https://github.com/nlohmann/json | 3.11.0 | 3.12.0 | MIT |
| libbcrypt | https://github.com/openbsd/src | — | OpenBSD 参考实现 | BSD |

**准入规则**：新依赖必须支持全部目标平台、经架构评审（跨平台兼容性 / License / 安全风险），通过后方可补入上表。禁止开发人员自行引入未登记的第三方库。

#### 1.1.1 关于「理论下界」列

该列是选型时的兼容性推演值，不是实测结论：构建系统只校验「关键产物集是否齐全」，不读取也不校验库版本；实际编译的版本由 **Git 子模块 gitlink 锁定**（见 1.2.1），故只有「推荐版本」列经过实测（证据见 §9.3）。若要让下界成为硬约束，需在 `third_party/CMakeLists.txt` 增加产物版本快照校验，当前未实现。

### 1.2 源码引入与安装目录规范

#### 1.2.1 一律通过 Git 子模块引入

所有第三方库源码一律通过 Git 子模块引入 `third_party/src/{库名}/`：

- **登记**：`.gitmodules` 中登记 `path` 与 `url`，由父仓库 gitlink 记录确切 commit。
- **拉取**：`git submodule update --init --recursive`（Boost 为 superproject，必须递归）。
- **版本锁定**：父仓库每次提交锁定一套确定的第三方源码版本，团队与 CI 天然一致。

**禁止项**：包管理工具（vcpkg、Conan 等）、自动下载脚本、构建期网络拉取（含 `FetchContent`）、用官方 tarball/zip 替代仓库克隆、绕过子模块直接 clone 到目标目录（那样版本不被父仓库锁定）。

**唯一例外（libbcrypt）**：OpenBSD 仓库体积过大，改为从 `lib/libc/crypt/` 抽取 `bcrypt.c`、`blowfish.c`、`blf.h` 至 `src/libbcrypt/` **随主仓库入库**，并补充项目自编的 `bcrypt.h`、`portable_wrapper.c`、`CMakeLists.txt`。

#### 1.2.2 产物来源约束与入库约定

「从源码编译」约束的是**产物来源**，不是「每次都必须重编译」：

- **禁止的来源**：操作系统预装库（`/usr/lib`、`/usr/local` 等）、包管理器安装的库、网络下载的预编译包。主工程 `CMAKE_PREFIX_PATH` 只指向 `third_party/install/` 下本仓库自己编译的产物。
- **允许且推荐**：用子模块锁定的源码编译一次，产物**随仓库入库长期复用**。`install/release/` 树入库，`install/debug/` 由 `.gitignore` 排除；Windows 产物同样入库。
- 配合 1.3.2 的产物检测，**新环境拉取仓库后无需先拉子模块即可构建主工程**；需重建某库时再取源码并用 `FORCE_REBUILD_{库名}` 触发。

#### 1.2.3 构建与安装目录规范

`third_party/CMakeLists.txt` 是独立 CMake 项目，统一编排全部第三方库；主工程不 `add_subdirectory(third_party)`。

- **构建目录**：`third_party/build-debug/{库名}` 与 `third_party/build-release/{库名}` 并列，由命令行 `cmake -B` 指定，文档仅约定命名、绝不硬编码。
- **安装路径**：`third_party/install/{构建类型}/{库名}/{平台}-{架构}-{编译器}/`。前缀**内部**布局由各库自身构建系统决定，本方案只约束到前缀这一层。
  - `{构建类型}` 一律小写（`release` / `debug`），由 `CMAKE_BUILD_TYPE` 经 `string(TOLOWER)` 得到；当前仅实现 Debug / Release，未指定时兜底 Release。
  - 安装根目录由 CACHE 变量 `GALAXY_THIRD_PARTY_INSTALL_ROOT` 指定（默认 `third_party/install/`）。third_party 与主工程两阶段是同名同义变量，**重定位时必须对两阶段传同一个值**：

    ```bash
    cmake -B third_party/build-release -S third_party -DGALAXY_THIRD_PARTY_INSTALL_ROOT=/path/to/tp-install ...
    cmake -B build-release -S . -DGALAXY_THIRD_PARTY_INSTALL_ROOT=/path/to/tp-install ...
    ```

- **仅头文件库例外**：Boost 与 nlohmann/json 安装在 `install/release/{库名}/`（无构建类型段、无三元组段），**全平台共用同一份**。二者不含编译产物，平台差异在预处理期由 `_WIN32`/`__linux__`/`__APPLE__` 宏消解，故 Linux 生成的头文件树可在 Windows 直接复用。

  > 因路径无三元组段，**在第二平台重新构建 Boost/json 会覆盖另一平台的产物**。推荐直接复用既有产物，不重复构建。

- **三元组（编译器目录维度）**：不同编译器 ABI 互不兼容，靠该维度天然隔离，覆盖 `linux-x64-gcc`、`linux-x64-clang`、`windows-x64-msvc`、`windows-x64-mingw`、`macos-x64-clang`、`macos-arm64-clang`；删除某目录即完整清理该编译器产物。三元组由 `cmake/GalaxyPlatform.cmake` 的 `galaxy_detect_platform_triple()` 推导，两阶段共用同一实现——其中 **MinGW 必须先于 GCC 判断**，否则 MinGW-w64 会因 `CMAKE_CXX_COMPILER_ID == "GNU"` 被错判为 `windows-x64-gcc`。

**通用红线**：① 除仅头文件库外，全部编译为静态库；② 全部通过 `ExternalProject_Add` 引入（含仅头文件库与 libbcrypt）；③ 源码内构建的库（LuaJIT、QuickJS）同一时刻只保存一种构建类型产物，切换需先 clean。

### 1.3 构建编排机制

#### 1.3.1 构建类型统一转换层

第三方库涉及三种构建系统，后两者不识别 `CMAKE_BUILD_TYPE`。故在 `third_party/CMakeLists.txt` 顶层设统一封装函数 `galaxy_add_thirdparty_library()`，按 `BUILD_SYSTEM`（`cmake` / `autotools` / `makefile` / `header-only`）四路分派，把 Debug/Release 翻译为各系统能识别的参数：

| 构建系统 | Debug 映射 | Release 映射 |
|---------|-----------|-------------|
| CMake | `-DCMAKE_BUILD_TYPE=Debug` | `-DCMAKE_BUILD_TYPE=Release` |
| Autotools | `CFLAGS="-g -O0" CXXFLAGS="-g -O0"` | `CFLAGS="-O2 -DNDEBUG" CXXFLAGS="-O2 -DNDEBUG"`（经 `cmake -E env` 注入） |
| 原生 Makefile | 视具体 Makefile 变量（如 `CFLAGS`/`OPTFLAGS`）传 `-g -O0` | 视具体变量传 `-O2 -DNDEBUG` |

四路统一带 `BUILD_BYPRODUCTS`（声明产物集路径），Ninja 依赖它判断增量构建。LuaJIT 不套用上表，用 `CCOPT`/`CCDEBUG` 双旋钮，见 1.5。

#### 1.3.2 产物检测优先 + 手动触发重建

默认**不实时检测源码变化**：配置阶段 `galaxy_check_library()` 检查各库「关键产物集」（清单见 1.5）是否齐全——齐全则跳过（不注册 ExternalProject、不执行任何命令），不齐全则自动构建安装。收益：可脱离源码编译主工程；`install/` 可作为 CI 缓存复用。

```bash
cmake -B third_party/build-{构建类型} -S third_party -DCMAKE_BUILD_TYPE=<Debug|Release>
cmake --build third_party/build-{构建类型}
```

产物齐全时需重建，只能通过 CMake option 显式触发（连字符转下划线，如 `abseil-cpp` → `FORCE_REBUILD_ABSEIL_CPP`），另有全局开关 `FORCE_REBUILD_ALL`：

```bash
cmake -DFORCE_REBUILD_{库名}=ON  -B third_party/build-{构建类型} -S third_party -DCMAKE_BUILD_TYPE=<Debug|Release>
cmake --build third_party/build-{构建类型}
cmake -DFORCE_REBUILD_{库名}=OFF -B third_party/build-{构建类型} -S third_party -DCMAKE_BUILD_TYPE=<Debug|Release>
```

本节是 `FORCE_REBUILD_*` 的唯一说明处，其余各节只引用。

#### 1.3.3 强制重建时的清理范围

强制重建必须真正清除旧结果，否则 ExternalProject 重新 configure 后判定「无需重做」，把旧库原样装回，表现为「改了 `CMAKE_ARGS` 却毫无效果」。按构建方式分三类：

- **out-of-source 的 CMake 类库**（abseil-cpp、protobuf、zlib、libbcrypt）：**stamp + prefix + install + 构建树一并清除**。只清 stamp/prefix/install 不够——ExternalProject 会重新 configure，CMake 发现构建树完整（`ninja` 报 `no work to do`），install 把旧 archive 原样装回。
- **in-source 的库**（LuaJIT、QuickJS）：**绝不删除源码树**（内含 git 跟踪的子模块源码），改为「优先调上游 `make clean` + 按扩展名兜底」。
  - 上游 `clean` 由 `galaxy_platform_make()` 分派的 make 程序执行，尽力而为、失败不中断（Windows 上 LuaJIT 设 `HOST_RM=del`，MSYS2 的 sh 无此命令，此时走兜底）。
  - 兜底按扩展名递归清除 `*.o *.obj *.a *.lib *.exe *.d *.so`，无论 clean 成功与否都执行；源码文件不匹配。
  - **不用 `git clean -xdf`**：它会删除 worktree 中所有未跟踪文件，可能误删子模块内未提交的补丁。
- **仅头文件库**：不标记 `BUILD_IN_SOURCE`，故不触发按扩展名清理（避免误伤 Boost 源码树内的 `b2` 与头文件）。
  - nlohmann_json 只需清除 `INSTALL_PREFIX` 后重新复制单个头文件。
  - Boost 无法源码外构建：`bootstrap` 生成的 `b2`、`project-config.jam` 与 `b2 headers` 生成的顶层 `boost/` 均在 `src/boost/` 内，`BINARY_DIR` 清不到。故封装层设 `IN_SOURCE_ARTIFACTS` 白名单（非 glob），Boost 声明为 `<SOURCE_DIR>/boost`、`b2`、`b2.exe`、`project-config.jam`。不用 `b2 --clean`（它只清 `bin.v2/`，而 `headers` 不写入）。

安全护栏：若调用方传入的 `BINARY_DIR` 规范化后与 `SOURCE_DIR` 相同，则告警并跳过清除。

#### 1.3.4 两阶段构建约束

主工程与 third_party 严格解耦，规避「ExternalProject 构建期才安装、而 `find_package` 配置期即执行」的时序陷阱。

1. **阶段一**：构建并安装 third_party（产物落 `third_party/install/{构建类型}/`）。至少需 Release；若 `USE_DEBUG_3RD=ON`（第三方库源码级调试）还需 Debug（见 §9.2.6）。
2. **阶段二**：构建主工程。配置阶段校验 `third_party/install/${GALAXY_3RDPARTY_CONFIG}/` 是否存在，缺失则报「请先执行 third_party 构建」并给出完整命令。

### 1.4 依赖定位与报错机制

#### 1.4.1 主工程定位与产物集预检

主工程在 `find_package` 前把各库安装前缀追加到 `CMAKE_PREFIX_PATH`：编译型库为 `third_party/install/${GALAXY_3RDPARTY_CONFIG}/{库名}/{三元组}/`，仅头文件库恒为 `install/release/boost/`、`install/release/nlohmann_json/`。`${GALAXY_3RDPARTY_CONFIG}` 由 `CMAKE_BUILD_TYPE` 与 `USE_DEBUG_3RD` 推导（见 §9.2.6）。

定位手段：

- 自定义 `FindXXX.cmake`（`cmake/` 下）用 `find_path`/`find_library` 定位 zlib、sqlite3、openssl、luajit、quickjs、libbcrypt、boost。
- Protobuf 走两条路径：自定义 `FindProtobuf.cmake` 校验产物并提供 `Protobuf_PROTOC_EXECUTABLE`，官方 `protobuf-config.cmake` 提供 `protobuf::libprotobuf-lite` 及其 abseil-cpp + utf8_range 依赖链。二者缺一不可。
- abseil-cpp 用自带 `abslConfig.cmake`，且必须先于 protobuf 定位。
- 配置阶段按平台强制 `CMAKE_FIND_LIBRARY_SUFFIXES`（MSVC `.lib`、其余 `.a`），保证只链接静态库。

**产物集预检**：`find_package` 之前调用 `galaxy_check_thirdparty_products()` 逐个校验 10 个库的关键产物集，任一项缺失即 `FATAL_ERROR` 并打印缺失路径与对应的 `FORCE_REBUILD_{库名}` 命令。LuaJIT / QuickJS 还受 `GALAXY_ENABLE_LUA` / `GALAXY_ENABLE_TS` 开关控制。

**报错约定**：`cmake/` 下 8 个 `FindXXX.cmake` 全部实现针对性提示——失败时明确给出缺失库名、期望路径与重建命令，不依赖 CMake 默认错误。主工程扩用了未纳入检测的头文件/库时需手动按 1.3.2 重建，不会自动反向触发。

#### 1.4.2 第三方库之间的依赖定位

依赖库（如 libbcrypt→OpenSSL、Protobuf→abseil-cpp）必须定位到**同构建类型、同编译器目录**下的被依赖库。因 third_party 是单一 CMake 项目、配置时只确定一个 `CMAKE_BUILD_TYPE`，所有前缀都含同一小写构建类型段，构建类型匹配由路径天然保证。

- 传递方式由 wrapper 调用者显式传（wrapper 不自动推断）：CMake 型用 `CMAKE_ARGS` 传 `-D{被依赖}_DIR=.../lib/cmake/{被依赖}` 或 `-DCMAKE_PREFIX_PATH=...`；Autotools 型用 `CONFIGURE_ARGS` 传 `--with-{被依赖}=...` 或 `CFLAGS`/`LDFLAGS`；原生 Makefile 型用 `CFLAGS`/`LDFLAGS` 或 make 变量传 `-I... -L...`。
- 构建顺序由 `DEPENDS` 保证。
- **禁止通过系统路径（`/usr/lib`、`/usr/local`）链接被依赖库**。预检失败时应优先检查被依赖库产物是否缺失，而非调整系统路径。

### 1.5 各库构建要点与产物清单

全部 CMake 类库（protobuf、abseil-cpp、zlib、libbcrypt）共用基础参数 `-DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>`、转换层生成的 `-DCMAKE_BUILD_TYPE=<Debug|Release>`、固定的 `-DCMAKE_CXX_STANDARD=17`（原因见 1.6.2）。

下表中产物路径均已省略公共前缀；编译型库前缀为 `install/{构建类型}/{库名}/{三元组}/`，仅头文件库为 `install/release/{库名}/`。

| 库 | 构建系统 | 关键参数 / 旋钮 | 关键产物集 |
|---|---|---|---|
| Boost | header-only | `./bootstrap.sh` + `b2 --build-dir=... headers`；`copy_directory` 安装（不用 `b2 install`，避免连带编译 `libboost_*.so`） | `include/boost/asio.hpp`、`beast.hpp`、`system/error_code.hpp` |
| SQLite3 | autotools (autosetup) | `./configure --prefix --disable-shared --disable-threadsafe` | `include/sqlite3.h`、`sqlite3ext.h`、`lib/libsqlite3.{a,lib}` |
| OpenSSL | autotools (Configure) | `perl Configure <TARGET>` + `make install_sw`；`no-shared`、`--libdir=lib` | `include/openssl/{ssl,crypto,evp}.h`、`lib/lib{ssl,crypto}.{a,lib}` |
| Protobuf | cmake | `-Dprotobuf_BUILD_SHARED_LIBS=OFF`、`-Dprotobuf_LOCAL_DEPENDENCIES_ONLY=ON`、`-Dabsl_DIR=<abseil 安装前缀>/lib/cmake/absl`、`-Dprotobuf_DEBUG_POSTFIX=`、`-Dprotobuf_WITH_ZLIB=OFF`、`-Dprotobuf_BUILD_{TESTS,CONFORMANCE,EXAMPLES}=OFF`、`DEPENDS abseil-cpp` | `include/google/protobuf/message_lite.h`、`lib/libprotobuf-lite.{a,lib}`、`bin/protoc{,.exe}` |
| abseil-cpp | cmake | `-DABSL_ENABLE_INSTALL=ON`（必需，否则无 `abslConfig.cmake`）、`-DABSL_BUILD_TESTING=OFF`、`-DABSL_PROPAGATE_CXX_STD=ON` | `lib/libabsl_base.{a,lib}`、`lib/cmake/absl/abslConfig.cmake` |
| LuaJIT | makefile (in-source) | `BUILDMODE=static`；用 `CCOPT`（优化）+ `CCDEBUG`（调试）双旋钮而非 `CFLAGS`——Release `CCOPT="-O2 -fomit-frame-pointer"`、Debug `CCOPT=-O0 CCDEBUG=-g`，均不带 `-DNDEBUG` | `include/luajit-2.1/{luajit,lua}.h`、`lib/libluajit-5.1.{a,lib}` |
| QuickJS | makefile (in-source) | `make -e libquickjs.a`；构建类型经 `cmake -E env` 注入 `CFLAGS_OPT`（值以 `$(CFLAGS)` 开头以保留含 `-fwrapv` 的基础标志），配合 `make -e`；需 `LOG_BUILD`/`LOG_INSTALL` 绕过 Ninja 对 `$` 的转义 | `include/quickjs/{quickjs,quickjs-libc}.h`、`lib/quickjs/libquickjs.{a,lib}` |
| zlib | cmake | `-DZLIB_BUILD_SHARED=OFF -DZLIB_BUILD_STATIC=ON` | `include/zlib.h`、`zconf.h`、`lib/libz.{a,lib}`；**库名随平台：Windows `libzs.{a,lib}`、Unix `libz.a`**（上游 `if(WIN32) zlib_static_suffix "s"`） |
| nlohmann/json | header-only | 无 configure/build，仅复制 `single_include/nlohmann/json.hpp` | `include/nlohmann/json.hpp` |
| libbcrypt | cmake | `-DCMAKE_PREFIX_PATH=<OpenSSL 安装前缀>`、`DEPENDS openssl`；`OUTPUT_NAME=bcrypt` | `include/bcrypt.h`、`lib/libbcrypt.{a,lib}` |

**需要记住的几点**：

- **Boost 是 superproject**，必须 `git submodule update --init --recursive`，否则 `b2` 生成不出完整 `boost/`。`b2 headers` 生成的是符号链接树，`copy_directory` 会解引用为真实文件，故安装后自包含、不依赖源码树。
- **SQLite3 构建宿主机必须预装 `tclsh`**（Tcl 8.5+）：canonical 源码树不含 `sqlite3.c`/`sqlite3.h`，由构建过程生成 amalgamation。`--disable-threadsafe` 不能改用 `CFLAGS=-DSQLITE_THREADSAFE=0` 注入——configure 会另行追加 `-DSQLITE_THREADSAFE=1` 且位置在 CFLAGS 之后，gcc 取最后 `-D` 会让 `=1` 生效。
- **protobuf 的 `absl_DIR` 必须指向同构建类型的前缀**（前缀已含小写构建类型段，ABI 一致由路径保证）；`DEBUG_POSTFIX=` 是为了让 Debug/Release 都产出 `libprotobuf-lite.a`，避免产物集检测随构建类型分叉。
- **Protobuf ≥ 4.22.0 时链接 `libprotobuf-lite` 的目标必须同时链接 abseil-cpp**（同构建类型同编译器目录）。
- **protoc 必须用 `Protobuf_PROTOC_EXECUTABLE`**（安装前缀下的），且生成代码必须用 `--cpp_out=lite:`，禁用默认 `--cpp_out:`。生成物落在主工程构建目录 `generated/`（§9.1.7）。

**用法红线**：

- Boost 仅用 Asio / Beast / System 三个组件，必须定义 `BOOST_ASIO_NO_EXCEPTIONS`，错误一律经 `error_code` 返回。
- OpenSSL 只用 3.x API，禁用 1.1.1 及以下废弃 API。
- SQLite 统一 `SQLITE_THREADSAFE=0`（单线程），业务代码不得重复定义；连接初始化必须执行 `PRAGMA foreign_keys = ON;`，禁止业务层另开连接（§5）。
- 统一使用 `libprotobuf-lite`，禁止依赖完整 Protobuf 运行时与反射。
- 禁止链接外部 trusch/libbcrypt 等 bcrypt 封装库；cost 由 `security.bcrypt_cost` 配置（默认 12），必须支持 12 及以上。
- 使用 LuaJIT 即 Lua 5.1 API + JIT；QuickJS 版本以官方 VERSION 文件为准。

### 1.6 平台差异适配

框架支持 **Linux（GCC）** 与 **Windows（MinGW-w64 / MSYS2 UCRT64）** 两类工具链（实测环境见 §9.3），同一份 `third_party/CMakeLists.txt` 通过条件分支兼容二者，**不提供 Windows 专用分支副本**。除本节所列，其余（安装路径格式、产物集检测、`FORCE_REBUILD_*`、构建类型映射）全平台一致。

#### 1.6.1 构建编排层的平台差异

- **静态库后缀**：MSVC `.lib`，**MinGW-w64 `.a`**（链接器为 GNU ld）。判断条件必须是 `if(WIN32 AND MSVC)`，仅判 `WIN32` 会在 MinGW 下误找 `.lib`。
- **原生 make 程序**：Unix `make`；MinGW `mingw32-make`；MSVC `nmake`。由 `galaxy_platform_make()` 分派。
- **OpenSSL `<TARGET>`**：MinGW `mingw64`、MSVC `VC-WIN64A`、Unix 留空自动探测。
- **Boost 引擎**：Unix `./bootstrap.sh` + `./b2`；Windows `cmd /c bootstrap.bat <toolset>` + `b2.exe toolset=<toolset>`（`.bat` 必须经 `cmd /c` 启动）。
- **SQLite3 configure 入口**：Unix 直接执行（有 shebang）；Windows 须 `sh <SOURCE_DIR>/configure`，且依赖 `tclsh` 在 PATH 上。
- **可执行产物名**：Windows 带 `.exe`。产物清单必须写 `bin/protoc${GALAXY_EXE_SUFFIX}`，否则 Windows 下路径恒不存在，库会被每次 configure 判定缺失并重编。

#### 1.6.2 CMake 类第三方库必须显式固定 C++ 标准

封装函数的 cmake 分支固定传入 `-DCMAKE_CXX_STANDARD=17`。不传则依赖库采用自身默认标准：新版 abseil/protobuf 在新工具链上默认 C++20 并导出 `INTERFACE_COMPILE_FEATURES "cxx_std_20"`，把链接它的模块（chat、notification、service、cpp_host）静默抬到 `-std=c++20`，与 C++17 编译的全项目唯一 PCH 冲突，GCC 报 `[-Werror=invalid-pch]`，随后 PCH 失效又暴露 `nlohmann/json.hpp` 找不到。固定为 17 后要求回落 `cxx_std_17`，各模块与 PCH 标准一致。

#### 1.6.3 第三方库源码在 Windows 的适配

- **LuaJIT**：其顶层 Makefile 明确不支持 Windows（Windows 下 `src/Makefile` 设 `LUAJIT_T=luajit.exe`，而顶层用无扩展名的 `FILE_T=luajit`，安装配方与 `INSTALL_DEP` 两处均无兜底）。本项目不改其构建文件，仅在 Windows 下先把 `luajit.exe` 复制成无扩展名的 `luajit` 再 `make install`。构建本身不受影响（`BUILDMODE=static` 可被保留）。
- **QuickJS**：`install: all` 会连带构建 `qjs`/`qjsc`；Windows 下构建 `qjs` 可能需要 `dlfcn`（MSYS2 包 `mingw-w64-ucrt-x86_64-dlfcn`）。
- **Boost**：Windows 创建符号链接需 `SeCreateSymbolicLinkPrivilege`，b2 会自动降级为硬链接或复制；两种降级形态对 `copy_directory` 无影响，故**不要求管理员权限**。
- **libbcrypt**：源码用 BSD 拼写 `u_int8_t`/`u_int16_t`/`u_int32_t`，MinGW 的 `<sys/types.h>` 不提供，须在 `blf.h` 的 Windows 分支 `#include <stdint.h>` 并 typedef（仅限 Windows，避免与已提供的平台重复）。同理 `arc4random_buf()`/`explicit_bzero()` 在 Linux 由 glibc 声明（2.36 / 2.25），MinGW 两者皆无，须在 `bcrypt.c` 中显式声明——GCC 14 起 `-Wimplicit-function-declaration` 已是默认错误。

#### 1.6.4 主工程链接第三方静态库（MinGW 双保险）

MinGW 下需显式链接 `ws2_32`、`mswsock`（Boost.Asio 的 Winsock 依赖）与 `crypt32`、`advapi32`（OpenSSL 静态 `libcrypto` 依赖）。GNU ld 单遍解析，这些库必须位于所有引用它的库之后。本项目采用双保险：

1. 挂在 `galaxy_common`（INTERFACE 库，所有模块共同依赖），拓扑排序保证其排在依赖者之后。
2. 追加到 `CMAKE_CXX_STANDARD_LIBRARIES`——这是 CMake 唯一能保证「严格最后」的机制。**必须采用**：真实依赖图（约 14 个模块、PUBLIC/PRIVATE 混合）下仅靠第 1 项不足，OpenSSL archive 引用的 `__imp_WSASocketA`、`__imp_CertOpenStore` 等会未解析（最小工程无法复现该排序）。追加须用 `${CMAKE_CXX_STANDARD_LIBRARIES} ...` 形式，保留 CMake 检测到的原值。

MSVC 无需这两项——`ws2_32` 由 `platform.cpp` 中经 `#if defined(_MSC_VER)` 限定的 `#pragma comment(lib)` 自动链接（见 §9.5.2）。早期把系统库挂在 `galaxy_server` 可执行文件上的做法已被证伪（`-lws2_32` 被排在框架库之前）。

#### 1.6.5 原生 make 构建的并行度

走裸 `make` 的库（当前仅 OpenSSL）**禁止写死裸 `-j`**——GNU make 手册明确 "-j 后无整数则 job slots 无上限"，OpenSSL 数千编译单元会瞬间拉起数千进程，Windows 上表现为 `cc1.exe: out of memory`、`cannot execute 'as.exe': CreateProcess`、`Win32 error 1455`。构建命令统一写 `${_OPENSSL_MAKE} ${GALAXY_NATIVE_MAKE_JOBS}`，后者由 CACHE 变量 `GALAXY_THIRDPARTY_BUILD_JOBS` 推导：`>0` → `-jN`，`0` → 空（串行）；默认取 `ProcessorCount`（失败兜底 2）。命令行可覆盖 `-DGALAXY_THIRDPARTY_BUILD_JOBS=8` 或 `=0`。

### 1.7 符号可见性约束

所有第三方依赖库符号默认隐藏，仅框架对外接口经统一导出宏暴露，避免全局符号表污染、防止插件与框架的依赖符号冲突。实现：所有模块库设 `CXX_VISIBILITY_PRESET hidden` 与 `VISIBILITY_INLINES_HIDDEN ON`；对外接口标 `GALAXY_API`、内部实现标 `GALAXY_LOCAL`（生成头 `galaxy_export.h`，见 §9.2.5）；`enum` 一律不标注（见 §9.5.4）。插件侧的 `GALAXY_PLUGIN_EXPORT` 属 C 插件 ABI 契约，框架核心模块不得使用（见 §9.2.5）。




## 2. 功能需求

### 2.1 账号系统（框架全权实现）

- **注册**：客户端提供邮箱、密码。**邮箱格式采用 RFC 5322 简化校验规则**：必须包含且仅包含一个 @ 符号，@ 前后均有非空合法字符，域名部分包含至少一个点，无空白字符与控制字符；**最大长度 320 字节**（`kEmailMaxBytes`），超长与格式非法一并返回 `EmailFormatInvalid`（1001）。**邮箱在注册与登录时均统一转为全小写**进行格式校验、数据库查询与存储，确保大小写不敏感。**邮箱小写转换必须仅针对 ASCII 字符范围（A-Z → a-z）执行，禁止依赖系统区域设置（locale）的通用大小写转换函数**，确保跨平台、跨语言环境下转换结果完全一致。密码强度校验要求至少 8 位，必须包含大写字母、小写字母、数字三类中的至少两类，特殊字符（如 `!@#$%^&*` 等）允许使用但不计入类别要求，纯特殊字符组合不满足强度要求。**密码仅允许 ASCII 可打印字符（0x21-0x7E）**，禁止空格、控制字符及非 ASCII（含多字节 Unicode）字符：此约束使字节长度即字符长度（`>= 8` 校验按字符计），避免 Unicode 同形字（homoglyph）攻击，并与上述仅识别 ASCII 类别的类别计数逻辑保持一致。**注册流程采用「直接 INSERT + 捕获 UNIQUE 约束错误」的原子实现**，不做前置存在性查询，从根本上避免高并发下的竞态条件。注册时在同一数据库事务中创建 `accounts` 记录与关联的 `players` 记录，密码经 bcrypt（cost 由 `security.bcrypt_cost` 配置，默认 12）加盐哈希存储，哈希计算异步投递至计算线程池执行，不阻塞主线程。事务提交后调用 `onPlayerRegistered` 钩子通知游戏逻辑，钩子参数 `playerId` 为 `players` 表的自增主键 ID。**注册失败时返回标准化错误码**：共四类——邮箱格式错误 `1001`、密码强度不足 `1002`、邮箱已存在 `1003`、**服务繁忙 `1010`（bcrypt 计算线程池队列满，由 `compute.max_queue_size` 决定，默认 256）**。

- **设备 ID 认证**：支持客户端使用设备 ID（如 `device_id`）直接注册/登录，适用于休闲游戏和快速体验场景。**设备 ID 仅允许字母、数字、下划线（`[A-Za-z0-9_]`），最大长度 64 字节，框架在注册/登录时校验，非法字符或超长直接拒绝。** 设备 ID 注册时自动生成邮箱格式的虚拟账号（`device_<id>@galaxy.device`），无需密码：**其 `accounts.password_hash` 列存储哨兵串 `!nopassword`**（语法上非法的 bcrypt 串，使任何密码校验恒失败），因此虚拟账号**无法用邮箱+密码方式登录**，只能走设备/Custom 认证路径。设备 ID 登录后的会话与邮箱登录享有完全相同的权限和功能。框架通过 `onDeviceAuth` 钩子通知游戏逻辑设备认证事件，业务层可在此钩子中将设备账号与正式邮箱账号绑定。

- **Custom ID 认证**：支持客户端使用第三方系统生成的自定义ID（如社交平台ID、第三方游戏ID）直接认证登录，无需预注册。自定义ID需由业务层保证全局唯一。**自定义ID字符集与长度限制与设备ID一致：仅允许 `[A-Za-z0-9_]`，最大 64 字节，框架在注册/登录时校验，非法字符或超长直接拒绝。** 若第三方系统生成的ID含其他字符（如 UUID 的 `-`），业务层需先做映射转换。认证流程与设备ID认证类似，但保留完整自定义ID不做转换，虚拟账号邮箱格式为 `<custom_id>@galaxy.custom`，与设备ID虚拟邮箱域名（`@galaxy.device`）区分以避免冲突。框架通过 `onCustomAuth` 钩子通知游戏逻辑自定义ID认证事件，便于业务层集成外部账号系统。

- **登录**：支持三种认证方式——邮箱+密码、设备 ID、Custom ID。bcrypt 校验同样异步执行。成功后生成 **访问令牌（access token）** 和 **刷新令牌（refresh token）**：
  - **访问令牌**：32 字节随机令牌，SHA-256 哈希后存入内存会话表，原始值返回客户端。默认有效期 1 小时（由 `security.access_token_expire_sec` 配置），用于每条消息的身份鉴权。
  - **刷新令牌**：64 字节随机令牌，SHA-256 哈希后存入内存，默认有效期 30 天（由 `security.refresh_token_expire_sec` 配置）。客户端在访问令牌过期前，发送刷新请求（消息 ID `0x0013`）携带刷新令牌，框架校验通过后签发新访问令牌，无需重新登录。刷新令牌一旦使用则旧令牌立即失效并签发新刷新令牌，实现令牌轮转防止重放攻击。
  - **令牌使用密码学安全随机数生成器**（如 OpenSSL `RAND_bytes`）生成，确保不可预测。
  - **令牌采用连接绑定式会话机制**：登录成功后，该 TCP/WebSocket 连接与玩家会话永久绑定，后续该连接上的所有消息默认归属对应 `player_id`，无需每条消息重复携带令牌。**令牌滑动过期与连接活跃时间同步**：玩家在线期间，连接每收到合法业务消息、更新 `last_active_time` 时，同步刷新访问令牌的最后活跃时间；断线后在 `security.access_token_expire_sec` 窗口内可凭原令牌重连，超过窗口则需使用刷新令牌获取新访问令牌。

- **单端登录策略**：框架默认采用**单端登录，新登录顶替旧连接**策略。同账号新登录校验通过后，立即按**强制时序**在全局 strand 内串行完成操作：查找该账号已有在线会话 → 退出匹配池（全局 strand 直接操作）→ 失效旧令牌 → 向 `db_io` 投递数据保存任务 → 触发 `onPlayerDisconnected` 钩子（**恒在全局 strand 内同步执行**，与玩家是否在房间内无关；房间 strand 上的同名内部函数不转发给宿主，详见 §6.2）→ 生成新令牌、创建新会话 → 向 `db_io` 投递新玩家数据加载任务。通过全局 strand 保证任务投递顺序，确保 `db_io` 线程中旧数据保存先于新数据加载执行，从根源杜绝数据回滚风险。**顶替逻辑完全复用现有断线处理体系**：断开旧连接时与普通网络断线执行相同流程——若玩家处于对局中，视为网络掉线，保留房间席位，新登录后的连接可通过令牌重连回到对局；若处于准备阶段，保留玩家在房间内的身份与准备状态，新连接绑定后自动恢复。

- **单令牌单连接**：同一有效令牌同一时间只能绑定一个连接。新连接使用令牌登录/重连成功后，旧连接（若存在）立即被断开，保证单端登录策略的全局一致性。

- **未认证连接的消息处理**：未绑定玩家会话的连接，仅允许处理以下白名单消息，收到其他消息直接断开连接，杜绝未认证攻击面。**消息处理分两阶段**：
  - **阶段一（版本校验前）**：连接建立后，仅允许 `0x0002`（版本校验）和 `0x0001`（心跳保活），收到其他消息直接断开连接。收到 `0x0002` 并通过校验后进入阶段二；若阶段一内仅收到心跳而未收到 `0x0002`，连接保持阶段一，但超时（`handshake_timeout_sec`）后断开。
  - **阶段二（版本校验后）**：版本校验通过后，以下消息均允许处理：
    - `0x0001`（心跳）
    - `0x0010–0x001F`（账号区间：注册 `0x0011`、登录 `0x0010`、重连 `0x0012`、刷新令牌 `0x0013`、设备认证 `0x0014`、自定义认证 `0x0015`、改密码 `0x0016`）
  **重连请求**使用消息 ID `0x0012`，负载为访问令牌字符串。重连成功则恢复会话绑定；重连失败（令牌无效/过期、房间已解散、账号已封禁）返回对应错误码，连接保持未认证状态，允许客户端重新发起登录。**重连时框架额外校验 `banned_until`**：即使令牌仍有效，若账号已被封禁（框架内 `ban_account` 已撤销令牌，此检查主要防范 out-of-band 直接改 DB 封禁后令牌未撤销的窗口），返回 `AccountBanned`（1006）拒绝重连。

- **主动登出**：客户端可发送登出请求（消息 ID `0x0004`），框架立即销毁对应令牌，触发 `onPlayerSave` 保存数据，并断开连接。

- **会话管理**：框架提供会话查询与撤销能力，用于账号安全管控：
  - `getActiveSessions(playerId)`：获取该玩家当前所有活跃会话列表（含令牌哈希、创建时间、最后活跃时间、客户端 IP）。
  - `revokeSession(playerId, tokenHash)`：撤销指定会话令牌，立即断开该连接。适用于玩家主动管理多端登录、发现异常会话时强制下线等场景。
  - 会话管理 API 在全局 strand 内执行，保证查询结果的一致性。

- **修改密码**：客户端通过消息 **`0x0016`（ChangePassword）**提交旧密码与新密码，需验证旧密码，成功后更新哈希，**立即失效该玩家所有历史令牌并断开其全部在线连接**，保证安全收敛。
  - **该消息要求连接已绑定会话**（`player_id > 0`），玩家身份取自会话而非报文——未认证连接发送此消息按协议违规断开，杜绝探测。
  - 错误码：旧密码错误 `1011`、新密码强度不足 `1002`（与注册同一强度规则）。成功后客户端必须用新密码重新登录。
  - 实现走计算线程池异步执行 bcrypt（同步版 `changePassword` SDK API 会在全局 strand 内联跑 bcrypt，仅适用于插件/GM 调用，不可用于客户端消息）。

- **令牌销毁的场景边界**：
  - **立即销毁**：主动登出、修改密码、账号封禁时，令牌立即失效并断开连接。
  - **自然过期**：网络断线时，访问令牌保留至有效期结束，用于重连；超时后自动清理。**过期令牌清理由全局定时器按固定周期（默认 1 小时）在全局 strand 内串行执行**，遍历并移除所有过期的会话记录，避免内存泄漏。

- **防暴力破解**：
  - 基于邮箱：在统计窗口 `security.email_lock_window_min`（默认 15 分钟）内登录失败**达到**阈值 `security.email_lock_threshold`（默认 5 次）即锁定该邮箱 `security.email_lock_duration_min`（默认 15 分钟）——即第 5 次失败触发锁定（`>=` 语义，对齐 fail2bin 等行业工具的 `maxretry` 习惯）。采用**滑动窗口统计**。
  - 基于 IP：在统计窗口 `security.ip_lock_window_min`（默认 15 分钟）内登录失败**达到**阈值 `security.ip_lock_threshold`（默认 30 次）即加入临时黑名单（内存），同样采用 `>=` 语义。**IP 黑名单校验在 TCP 连接建立（`accept`）完成后、首个字节接收前执行**，命中则立即断开连接，不分配会话对象、不进入消息解析流程，最小化攻击资源消耗。锁定 `security.ip_lock_duration_min`（默认 15 分钟），到期自动移除。**该策略全局统一生效，与接入协议、监听端口无关。**
  - 锁定期间无论密码正确与否均返回专用错误码，并记录日志。

- **账号敏感信息边界**：框架不向游戏逻辑暴露账号的邮箱、密码哈希、封禁时间等敏感信息。业务层如需使用邮箱、注册时间等属性，需自行序列化存入 `extra_data` 维护，框架内部信息仅框架有权访问。框架不提供邮箱验证码功能，不开放注册前校验回调。

- **账号导出与删除**（GDPR 合规支持）：
  - `exportAccount(playerId)`：导出玩家所有框架托管数据（账号信息、玩家资料、钱包、钱包账本、存储对象、聊天记录、排行榜记录、通知历史），返回 JSON 字符串。用于满足 GDPR 等法规的数据可携带权要求。
  - `deleteAccount(playerId)`：永久删除玩家所有数据（`accounts`、`players`、`storage_objects`、`wallet_ledger`、`chat_messages`、通知记录、排行榜记录），不可恢复。删除前自动断开该玩家所有在线连接。**此操作投递至 `db_io` 线程在单个数据库事务中执行，调用后立即返回，不阻塞主线程。**

- **用户资料**：框架为每个玩家维护一份轻量级公开资料，存储在 `players` 表中，通过 `updateProfile` API 更新：
  - `display_name`：展示名称（UTF-8，最长 64 字节）
  - `avatar_url`：头像 URL（最长 256 字节）
  - `language`：语言偏好（ISO 639-1 代码，如 `zh`、`en`）。必须是恰好两位小写 ASCII 字母 `[a-z]`；空串合法（表示"未设置"，与 `players.language TEXT DEFAULT ''` schema 一致）。不接受大写、数字、ISO 639-3（如 `eng`）或 BCP 47 区域子标签（如 `zh-CN`），以保持字段契约单一明确。`updateProfile` 中非空且不满足该格式时以 `errCode=1099`（profile 校验失败）拒绝。
  - `metadata`：用户自定义结构化元数据（JSON 字符串，最长 4096 字节），用于存储游戏自定义的用户属性（如等级、称号、VIP 等级等），与 `extra_data`（二进制不透明数据）互补。框架不解析该字段内容，仅负责存储与透传。
  - 资料通过 `getPlayerProfile` API 查询，业务层可在钩子中获取其他玩家的公开资料。

- **玩家货币钱包**：框架为每个玩家维护一个 `wallet` 字段（JSON 字符串，存储在 `players` 表中），用于管理虚拟货币（如金币、钻石等）。框架提供原子货币操作 API，保证并发安全：
  - `getWallet(playerId)`：获取玩家当前钱包余额（JSON 对象）。
  - `updateWallet(playerId, currency, amount, operator)`：原子更新指定货币余额。**operator 仅接受三个字面量** `set`（设置）、`incr`（增加）、`decr`（扣减），传入其他值返回失败、不修改余额。扣减时余额不足返回错误码 `4001`。
  - `batchUpdateWallet(playerIds, currency, amount, operator)`：批量更新多个玩家的同一货币余额。
  - `purchaseItem(playerId, itemId, price, currency, expectedVersion)`：原子购买操作，全部在全局 strand 内同步完成，流程为：校验 `expectedVersion`（与内存钱包版本号比对，`-1` 跳过，不匹配返回 `5002`）→ 校验余额（不足返回 `4001`）→ 调用 `onPurchaseItem` 钩子（钩子在全局 strand 内同步执行，负责道具发放，返回 `false` 则中止购买并返回 `4003`）→ 扣减内存钱包余额并递增版本号 → `markDirty` 标记持久化。任一步骤失败则不扣减货币，返回对应错误码（`0` 表示成功）。**`expectedVersion` 仅用于单次在线会话内的并发控制（如防止双击重复购买），版本号仅存内存，服务器重启后重置为 0；客户端重连/重启后应传 `-1` 跳过版本校验。** **此流程不涉及 `db_io` 事务**，货币扣减与道具发放均在全局 strand 内串行完成，天然原子且无死锁风险。货币持久化通过脏队列异步写入，与玩家 `extra_data` 等数据遵循相同的持久化机制。**钩子执行约束**：`onPurchaseItem` 钩子内严禁调用任何需要 `db_io` 的 API（如 `writeStorageObject`、`savePlayerData`），道具发放仅修改内存状态（如写入 `extra_data` 并 `markDirty`），持久化由脏队列统一负责。
  - 所有货币操作在全局 strand 内执行，保证原子性。货币变更后自动调用 `markDirty` 标记持久化。
  - **钱包账本（Ledger）**：所有货币变更操作（`updateWallet`、`batchUpdateWallet`、`purchaseItem`）自动异步投递账本记录至 `db_io` 线程写入 `wallet_ledger` 表，记录每次变更的玩家 ID、货币类型、变更金额（正增负减）、变更元数据（JSON，如 `{"action":"purchase","itemId":"item_001"}`）、时间戳。账本写入不阻塞 `purchaseItem` 返回——货币在内存中已扣减并标记脏数据，账本记录作为独立任务异步投递，与货币持久化遵循相同的脏队列机制。业务层通过 `getWalletLedger(playerId, limit, cursor)` API 分页查询账本记录（`cursor` 为上一页最后一条记录的 ID，首次传 `0`；返回条数小于 `limit` 表示已到末尾），用于货币审计、消费记录展示、异常检测等场景。账本记录不可修改、不可删除，仅随账号删除时一并清除。
  - **框架不负责**：商店系统（物品定义表格、定价、购买逻辑、限购等）、道具效果实现、货币的获取规则（如登录奖励、对局结算）。这些由游戏逻辑通过钩子和消息处理器实现。`purchaseItem` 仅提供原子交易能力，物品定义、价格校验、道具发放逻辑由 `onPurchaseItem` 钩子在用户层实现。

- **密码学安全强制约束**：
  - **密码学算法禁止自实现**：所有密码学相关功能（bcrypt 哈希、SHA-256、安全随机数生成、TLS）必须使用成熟开源库的标准接口（如 OpenBSD bcrypt 参考实现、OpenSSL），严禁项目内自行实现密码学算法或自行构造加密逻辑，避免引入安全漏洞。
  - **令牌与密码恒定时间比较**：所有令牌哈希、密码哈希的比对必须使用恒定时间内存比较函数（时间复杂度与输入内容完全无关），禁止使用普通字符串/内存比较函数。比对结果仅返回「一致/不一致」二元结果，不返回差异位置、差异长度等任何可用于时序分析的信息。

- **数据库表结构**：
```sql
CREATE TABLE accounts (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    email TEXT UNIQUE NOT NULL,
    password_hash TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    last_login_at INTEGER,
    banned_until INTEGER DEFAULT 0  -- 0: 正常, -1: 永久封禁
);

CREATE TABLE players (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER UNIQUE NOT NULL,
    extra_data BLOB,
    display_name TEXT DEFAULT '',
    avatar_url TEXT DEFAULT '',
    language TEXT DEFAULT '',
    metadata TEXT DEFAULT '{}',
    wallet TEXT DEFAULT '{}',
    FOREIGN KEY(account_id) REFERENCES accounts(id)
);
```
- **数据库表结构红线**：`accounts`、`players` 为框架内置核心表，业务层禁止修改表结构、新增字段、添加索引、创建触发器或视图。禁止业务层自建数据库表，所有自定义玩家数据必须通过 `extra_data` 序列化存储。

---

### 2.2 房间管理（框架全权实现，参数由客户端请求携带）

- **创建房间**：客户端发起创建请求，必须携带分类、最大人数、是否加密、密码（加密时，最大 32 字节）、可选元数据、可选标签。**元数据（`metadata`）为自定义二进制块，最大长度限制为 4KB，超出则框架直接拒绝请求。****标签（`label`）** 为键值对字符串（格式 `key1=val1;key2=val2`，最长 256 字节），用于匹配列表查询过滤，如 `skill=100-150;mode=ranked`。**框架仅校验标签长度（≤256 字节），不强制校验 `key=val` 格式**——格式不合法的标签（如纯字符串）会被接受但永远匹配不到任何过滤条件（`getRoomList` 的 `parse_label` 跳过无 `=` 的段），不影响功能。服务器校验参数合法性后，**调用 `onBeforeRoomCreate` 钩子**进行业务层校验。钩子返回 `false` 则拒绝创建并返回 `MsgIntercepted`（错误码 `3`，通用 Before-hook 拦截码，与 `onBeforePlayerEnterRoom` 等 Before-hook 一致）；返回 `true` 则继续执行：在全局 strand 内创建房间对象并加入全局房间表，随后将 `onRoomCreated` 钩子投递至房间 strand 内异步执行。

- **加入房间**：支持指定房间号加入（加密房间需密码，限制 32 字节）与按分类快速加入（优先加入最新的未满非加密准备中房间）。**框架完成基础校验后，调用 `onBeforePlayerEnterRoom` 钩子**进行业务层准入判断。钩子返回 `false` 则拒绝加入；返回 `true` 则继续执行加入逻辑。

  - **⚠️【快速加入的候选过滤条件】`RoomEngine::quick_join` 挑选候选房间时依次排除**：`is_full()`、分类不匹配（若指定）、label 过滤不匹配、**`encrypted()`**、**`locked()`**、`state() != PREPARING`、`has_fled()`（该玩家曾从此房逃跑过）。选定后复用 `join_room`，在房间 strand **再次**校验 `is_full() || locked()`。因此**被 `lockRoom` 锁定的房间不会被快速加入命中**——业务层可据此实现"封闭房间"（如人机练习房），无需额外准入校验。

- **退出房间**：玩家可主动退出。**退出前调用 `onBeforePlayerLeaveRoom` 钩子**，允许业务层做退出前校验或拦截（如对局中不可退出）。若为房主则按加入顺序转移房主；房间无人时解散。

- **加密房间**：密码明文存于内存，仅存活期间有效，比对失败返回错误码，解散后自动销毁。

- **踢人**：仅房主可在准备阶段踢人。**房主不能踢自己**——退出房间必须走 `leave_room` 路径，以保证 `onPlayerKicked` 语义始终有意义（自踢返回专用错误码 `2016 CannotKickSelf`）。**踢人前调用 `onBeforePlayerLeaveRoom` 钩子**（`kicked=true` 语义），业务层可拦截踢人（如保留观察者权限）。拦截则踢人失败；放行则继续执行踢人流程，**踢人成功后调用 `onPlayerLeaveRoom(kicked=true)` → `onPlayerKicked` 钩子**通知游戏逻辑。游戏逻辑如需检测同 IP 玩家，可在 `onBeforePlayerEnterRoom` 或 `onPlayerEnterRoom` 钩子中调用 `getPlayerIp` API 获取玩家 IP 并自行判断。

  - **⚠️【调用者身份契约】`kickPlayerFromRoom(roomId, playerId, reason)` 的踢人者不是入参，而是取自调用上下文**：SDK 层实现为 `int kicker = currentCallerPlayerId(); int actual = room_engine.get_player_room_id(playerId); if (roomId != actual) { WARNING; return; } int rc = room_engine.kick(kicker, playerId, reason);`。即：
    - **`roomId` 必须等于被踢者当前所在房间**：框架校验入参 `roomId` 与被踢者 `getPlayerRoomId(playerId)`；不一致时记 WARNING 并拒绝（no-op），不再静默忽略 `roomId` 或踢错房间；
    - **踢人者 = `currentCallerPlayerId()`**，其身份来自 `core/caller_context.hpp` 的 thread_local `CallerStrandInfo.player_id`，由 `dispatch_business_message` 入口的 RAII `CallerStrandScope` 按当前 session 设置，并在该次派发返回时恢复（不跨消息残留）；`setCurrentContext()` 只维护 `current_context_` 与 strand 亲和字段，不写身份；
    - 在**房间 strand**（`onTimer` 定时器回调、`onRoomCreated`、`onPlayerEnterRoom`、`onBeforeGameStart` 等全部房间钩子）、全局定时器/cron/控制台/关停序列中，身份为系统上下文 `playerId == 0`（不会读到其他玩家的残留身份）；此类调用会因 `kicker != 房主` 返回 `2007 NotOwner`，且该 API 返回 `void`、失败仅打 WARNING 日志（no-op），**调用方不可见**——表现为"静默失效"。需要"服务端主动清座"的场景应改用 `dismissRoom`（无 owner 校验）或由业务层引导玩家走 `leave_room` 路径。
    - **推论**：该 API **只有在"房主本人消息 handler（全局 strand，含 RPC / 框架业务消息 / 游戏逻辑消息派发）"内调用才可靠**。
  - **`RoomEngine::kick` 校验顺序与错误码**（源码 `room_engine.cpp::kick`）：调用者在房间（否则 `2006`）→ 必须是房主（`2007`）→ 不能踢自己（`2016`）→ 房间处于 `PREPARING`（`2008`）→ 目标有座位（`2006`）；post 到房间 strand 后**二次复核**房主身份与座位。因 `PREPARING` 是硬性前置条件，**`PLAYING` 阶段无法用本 API 移除任何座位**。
  - **`dismissRoom(roomId, reason)` 无 owner 校验**，仅校验房间存在，可作为"服务端强制解散"的兜底路径。
  - **`disconnectPlayer(playerId)` 不能替代踢人**：它只做 `Session::close(kKicked)` 关闭该玩家全部会话，**不移除房间座位**（座位移除仍依赖 `prepare_disconnect_grace_sec` 宽限），**也不触发房主转移**（转移只在 `remove_player` 时发生）。

- **准备状态**：`set_ready` 仅在 `PREPARING` 阶段有效——`PLAYING` 阶段调用 `set_ready` 返回 `2008 NotInPreparePhase`（`end_game` 已统一重置全部准备标志，PLAYING 期间的 set_ready 既无意义又会误触 `onPlayerReadyChanged`）。准备/取消准备时框架立即调用 `onPlayerReadyChanged` 钩子，游戏逻辑可在此校验并踢人。

- **房间元数据更新**：游戏逻辑可调用 `setRoomMetadata` API 动态更新房间的自定义元数据，新加入的玩家可获取最新值。元数据总大小仍受 4KB 上限约束。

- **房间标签更新**：游戏逻辑可调用 `setRoomLabel` API 动态更新房间标签，用于匹配列表查询的实时过滤。

- **房间锁定/解锁**：游戏逻辑可调用 `lockRoom` / `unlockRoom` API 控制房间的加入权限。锁定后新玩家无法加入，已在房间内的玩家不受影响。适用于对局开始后、锦标赛场景等。

- **世界聊天特殊房间钩子屏蔽**：标记为 `__world__` 的世界聊天特殊房间，使用固定保留 ID（`0`），不占用普通房间的自增 ID 序列。其玩家加入、离开、房间创建、销毁等事件，**一律不触发** `onRoomCreated` / `onRoomDestroyed` / `onPlayerEnterRoom` / `onPlayerLeaveRoom` 等普通房间钩子。世界聊天仅通过 `onChatMessage` 钩子与业务层交互，房间本身对游戏逻辑不可见，`getRoomList` 等查询接口也不返回该房间。**世界聊天房间为无状态聊天室**：玩家通过 `join_world`/`leave_world` 独立管理频道成员身份，不写入 `player_to_room_` 映射，不走 `Room` 的 `PlayerSeat` 席位保留/重连机制——网络掉线时由聊天层 `on_player_offline` 直接移出频道，不存在席位滞留问题。

- **房间状态与阶段**（`RoomSummary.state` 字段值）：
  - `0 = PREPARING`：人满且全部准备后房主可开始，框架调用 `onBeforeGameStart` 校验，通过后进入 `PLAYING`，否则拒绝并返回错误码。
  - `1 = PLAYING`：对局结束（`endGame` API 或全离线超时）后回到 `PREPARING`，保留玩家并重置准备状态（`Room::end_game` 内 `for (auto& kv : players_) kv.second.is_ready = false;`）。**`Room::set_ready` 仅在准备标志值发生变化时才触发 `onPlayerReadyChanged`**（值未变时直接返回 `true`，不触发钩子）——因此 `end_game` 复位后直接 `set_ready(true)` 必然触发一次变更广播，业务层无需先"取消准备"再"重新准备"。`auto_start` 房间（见 §2.5）跳过 `all_ready()` 校验，满员即开局。**回到 `PREPARING` 时，为仍在席但处于离线状态的玩家逐个 arm 准备阶段宽限超时计时器（`prepare_disconnect_grace_sec`）**——PLAYING 期间由全离线超时覆盖这些玩家，回到 PREPARING 后该覆盖消失，若无 grace timer 则他们会滞留至 `prepare_timeout`（5 分钟）才解散房间；此行为与 PREPARING 阶段掉线路径保持一致，确保 60 秒行业标准宽限窗口在阶段切换时不被绕过。

- **断线重连**：
  - **主动退出**（客户端发送退出房间消息，框架收到并处理 `onBeforePlayerLeaveRoom` → 移出房间）：视为逃跑，禁止重入该房间。
  - **网络掉线**（TCP 连接断开 / 心跳超时，框架检测到断线但未收到退出房间消息）：保留席位。玩家重新登录时在新连接上发送重连请求（`0x0012`），携带有效令牌，校验通过且房间仍存在（无论 `PREPARING` 还是 `PLAYING`）则恢复连接，调用 `onPlayerReconnected`。重连与协议无关。
  - **PLAYING 阶段掉线**：保留席位。若此时房间内所有 seated 玩家均离线，arm 全离线超时计时器（`all_disconnect_timeout_sec`，默认 120 秒）。**重连成功后，立即重置该房间的全离线超时计时器**。全离线超时后统一走 `endGame` 标准流程，保证业务钩子完整触发。
  - **PREPARING 阶段掉线**（含匹配池等待中的房间）：保留席位，arm 该玩家的准备阶段宽限超时计时器（`prepare_disconnect_grace_sec`，默认 60 秒，对齐移动卡牌游戏行业主流实践——用户切微信/电话等短暂后台切换时席位不丢失）。宽限超时后移除该玩家席位并触发 `onPlayerLeaveRoom(kicked=false)` → 房主按加入顺序转移；房间空则解散。**重连成功后，立即取消该玩家的宽限超时计时器**。准备阶段掉线仅影响掉线玩家自身，不 arm 全房间超时，不影响其他在线玩家。
  - **重连恢复范围**：`PREPARING` 与 `PLAYING` 阶段均支持重连。重连校验通过后恢复 `is_online` 状态、取消对应阶段的超时计时器（PREPARING 取消宽限超时，PLAYING 取消全离线超时）、触发 `onPlayerReconnected` 钩子。**若玩家已在线（`is_online=true`）时收到重复的 `0x0012` 重连请求，重连仍"成功"（返回 success 以便账号层重绑令牌到新 session），但不触发 `onPlayerReconnected` 钩子**——已在线玩家无需"恢复连接"，触发该 hook 缺乏语义依据。

- **重连与房间超时竞态防护**：重连校验必须在对应房间的 strand 内串行执行，确保校验过程中房间状态不会并发变更。若校验过程中房间已解散或状态已变更，直接返回重连失败错误，不触发任何房间钩子。**房间解散后（`dissolved_` 标志置位）到全局表移除该房间的窗口期内，所有新请求（join/leave/kick/reconnect/set_ready 等）必须在 room-strand 任务入口检查 `is_dissolved()` 守卫并短路返回**——`find_room` 也跳过已解散的房间——确保 `onRoomDestroyed` 之后不再触发任何业务 hook。

- **房间超时**：准备阶段超时（`prepare_timeout_minutes`）自动解散，解散前保存玩家数据并调用 `onRoomDestroyed` 钩子。准备阶段掉线宽限超时（`prepare_disconnect_grace_sec`）仅移除掉线玩家席位，不触发房间解散。

  - **`prepare_timeout_minutes <= 0` 表示"禁用"准备阶段超时**，而非回落默认值：源码两处守卫 —— `Room::arm_prepare_timer()` 开头 `if (config_.prepare_timeout_minutes <= 0) return;`（不启动房间级 PREPARING 定时器），`RoomEngine::cleanup_expired_rooms()` 中 `if (timeout_ms <= 0) return;`（不跑兜底清扫）。配置校验为 `check_min(..., 0)`，取 `0` 合法、不会触发"越界终止启动"。需要"房间长期停留 PREPARING"的业务（如外壳模式）应显式配置为 `0`。
  - **`prepare_disconnect_grace_sec` 是全局（房间级）参数，不支持按房间覆盖**：`<= 0` 同样不 arm 宽限计时器（座位永久保留）。
  - **`all_disconnect_timeout_sec` 仅在 `PLAYING` 且"全员离线"时才 arm**（`RoomEngine::handle_player_disconnect` → `if (had_seat && state() == Playing) { if (all_offline) r->arm_all_disconnect_timer(); }`），触发时走标准 `end_game()` 流程回到 `PREPARING`。长期停留 `PREPARING` 的房间永不触发。
- **房间解散（`dissolve`）语义**：`Room::dissolve()` 依次执行"取消定时器 → 逐个玩家 post 存档回调到全局 strand（触发 `onPlayerSave`）→ 触发 `onRoomDestroyed` 钩子"，**且不向客户端推送任何消息**（框架 `0x0020` 区无"房间解散" push 消息）。`dissolve()` 是**幂等**的（`dissolved_` 守卫，grace timer / prepare timer / `dismiss_room` / `cleanup_expired_rooms` 多条路径竞争时只执行一次）。**业务层若需让客户端感知解散，必须在调用 `dismissRoom` 之前自行广播**，顺序颠倒则房间已不存在、广播发不出去。
- **`leave_room` 后保留 `player_to_room_` 映射**（源码注释明确 "do NOT erase player_to_room_ here"，用于让 `can_reconnect_to_room` 识别 fled 并拒绝重连）。因此 `getPlayerRoomId` / `ctx.roomId` 对已 fled 的玩家**仍返回旧房间号**，业务层判断"玩家是否真在房间内"时不能只依赖 `roomId > 0`，须复核房间座位表。

- **房间列表查询（Match Listing）**：框架提供基于标签的活跃房间查询接口 `getRoomList(label, minSize, maxSize, limit)`，支持按标签键值对精确匹配过滤（如 `skill=100-150`）和人数范围过滤，返回满足条件的房间列表。**结果按 `room_id` 降序（即创建时间倒序，最新优先）排序后再截断至 `limit` 条**，与 `quickJoin` 的"优先加入最新"语义一致，确保截断结果确定且不遗漏较新房间。业务层可通过此接口实现自定义房间大厅。

  - **`RoomSummary` 返回字段仅限**：`roomId` / `category` / `currentPlayers` / `maxPlayers` / `state` / `encrypted` / `locked` / `label`——**不含 `metadata`**。业务层若需在列表中展示自定义信息，只能写入 `label`（≤256 字节），或加入房间后/通过业务自定义消息另行查询。`JoinRoomResponse` 同理只回 `error_code` + `message`。
  - **label 过滤为"全 kv 精确匹配"**（源码 `label_matches`）：过滤串解析出的**每一个** `k=v` 都必须在房间 label 中存在且值完全相等，任一不满足即排除该房间；过滤串为空则匹配全部。`parse_label` 跳过无 `=` 的段。

- **房间信号（Room Signal）**：业务层可通过 `sendRoomSignal(roomId, signalData)` API 向指定房间发送自定义信号字符串，返回 `bool` 表示信号是否已成功投递至房间 strand 队列（非表示钩子已执行）。框架在全局 strand 内查找房间对象，若房间已销毁则直接返回 `false`（不投递任何任务）。若房间存活，框架将信号投递到对应房间的 strand 内，触发 `onRoomSignal(roomId, signalData)` 钩子；若钩子执行前房间恰好被销毁，信号被静默丢弃。此机制用于房间间通信、外部系统触发房间逻辑（如锦标赛系统通知房间比赛已结束）、GM 工具操作等场景。信号数据为 ASCII 字符串（0x00-0x7F，非 ASCII 字节直接拒绝），最大长度由 `room.signal_max_length` 配置（默认 1024 字节），框架不解析其内容。

- **房间并发安全（strand 独占约束）**：
  - **状态变更独占**：单个房间的所有状态变更（玩家进出、准备状态、房主转移、阶段切换、元数据修改、锁定/解锁、标签更新、定时器回调）必须全部在对应房间的 strand 内串行执行，禁止在全局 strand、其他房间 strand 或非主线程直接修改房间内部状态。
  - **全局操作线程跳转**：所有从全局上下文发起的房间**状态变更**操作（解散、踢人、结束对局、修改元数据、锁定/解锁等），必须先 post 到对应房间的 strand 内再执行，严禁在全局 strand 直接**写**房间内部状态。房间 ID 到房间对象的查找操作，必须在全局 strand 内执行；找到对象后，所有状态变更操作必须跳转至房间 strand 执行。
  - **全局 strand 只读快照约定（解决与 §6.1 房间查询的并发语义）**：`getRoomList`/`quickJoin`/`cleanupExpiredRooms` 等房间信息查询是**同步 API**（在全局 strand 调用、直接返回结果），无法 post-and-wait（单线程模式下同线程自死锁）。为兼顾"一致性快照"语义与 strand 独占约束，约定如下：
    - **标量热字段**（`state`/`locked`/`ownerPlayerId`/`playerCount`）在 `Room` 内以 `std::atomic` 存储，全局 strand 可经 acquire-load 安全读取，与房间 strand 的 release-store 之间无数据竞争。
    - **容器字段**（`label`/`metadata`/`fledPlayers`/`players`）仍由房间 strand 独占写。在默认 `worker_threads=1`（§3.1）下，全局 strand 与房间 strand 实质同线程，容器读天然安全；当宿主显式启用 `worker_threads>1`（opt-in，LuaJIT 模式按 §3.2 强制 `worker_threads=1`）时，宿主须保证不在房间 strand 正在变更这些容器的同时于全局 strand 读取，或改用快照拷贝。运行时启动会在 `worker_threads>1` 时告警提示此约束。
    - 任何**状态变更**仍必须 post 至房间 strand，本条不放松对"写"的 strand 独占要求。
  - **对象销毁独占**：房间对象的最终销毁必须在自身 strand 内完成清理，确保 strand 中所有待执行任务均已失效或执行完毕后，再释放对象内存。
  - **死锁防护 — 房间 strand 内禁止同步调用全局 API**：房间 strand 内的钩子（`onBeforePlayerEnterRoom`、`onGameStart` 等）严禁同步调用任何需要全局 strand 的 API（如 `getRoomList`、`getLeaderboardPage`、`disconnectPlayer` 等），否则可能因全局 strand 正等待该房间 strand 而形成 ABBA 死锁。若钩子确实需要访问全局数据，应通过 `boost::asio::post` 将任务异步投递至全局 strand，或使用框架提供的无锁全局状态快照接口。

---

### 2.3 排行榜（框架提供高性能排序引擎与快照恢复，用户负责分数换算与规则）

框架将排行榜抽象为高性能的分数排序引擎，只认 `score`（64 位有符号整数）。用户负责换算分数，框架负责排序、排名计算与榜单切片。

- **数据结构**：每个榜单内部采用 `std::map<int64_t, std::set<int32_t>>`（分数→玩家ID集合，分数降序遍历）加 `std::unordered_map<int32_t, int64_t>`（玩家ID→当前分数）的双索引结构。分数更新时同步维护两个索引。单点查询（`getScore`）为 O(1)，排名计算（`getRank`）需遍历分数段累加人数，为 O(K)（K 为不同分数段数量，通常远小于总人数），区间切片（`getTopPlayers`、`getSurroundingPlayers`）为 O(K + M)（M 为返回条目数）。适用于十万级玩家、千级分数段规模的场景。
- **动态创建**：排行榜无需预配置，通过 `createLeaderboard` API 在运行时动态创建，幂等调用（同名已存在则返回已有榜单）。
- **排序方向**：创建时指定 `sortOrder`（`asc` 升序 / `desc` 降序，默认 `desc`），一旦创建不可变更。升序适用于时间竞速类榜单，降序适用于积分累积类榜单。
- **重置调度**：创建时可指定 `resetSchedule`（Cron 表达式），用于周期性自动重置排行榜（如 `0 0 * * 1` 表示每周一凌晨重置）。重置时清空所有分数记录并将排行榜状态重置为初始状态，框架调用 `onLeaderboardReset` 钩子通知游戏逻辑（用于发放赛季奖励等）。不指定则不自动重置。
- **分数操作符**：`updateScore`（set 操作）、`incrementScore`（incr 操作，支持负值即 decr）。仅 `updateScore` 应用 `best` 策略（若为已有分数，仅在新分数优于原分数——升序时更小、降序时更大——时替换）；`incrementScore` 按 delta 计算结果直接写入：玩家已在榜时不受 `best` 限制（负 delta 扣分同样生效，未传 `metadata` 时保留原元数据），不在榜时以 delta 为初始分数按新玩家容量/入榜规则处理。
- **记录元数据**：每条排行榜记录可附带 `metadata` 字段（二进制块，最大 256 字节），更新分数时同步更新，用于存储额外展示信息（如角色名、头像等）。
- **同分排序与排名规则**：**顺序排名**（ordinal ranking），同分按 `playerId` 升序依次占据不同连续名次（如第 1、2、3 名，无并列）。
- **榜单容量与淘汰**：达 `maxSize` 上限时，新玩家分数高于末尾则替换并淘汰原最后一名；`maxSize=0` 不设上限。**`incrementScore` 对榜单中不存在的玩家自动创建条目**（以 delta 作为初始分数），与 `updateScore` 行为一致，自动触发入榜与末尾淘汰逻辑。
- **分数溢出边界**：`incrementScore` 加减分后若超出 `int64_t` 取值范围，采用饱和截断策略：超过最大值则固定为 `INT64_MAX`，低于最小值则固定为 `INT64_MIN`，框架记录 WARNING 日志（含玩家 ID、榜单名称、溢出前值），不报错、不抛出异常，保证服务稳定。
- **API 列表**：
  - 创建与修改：`createLeaderboard(name, maxSize, sortOrder, resetSchedule)`（幂等）、`incrementScore(name, playerId, delta, metadata)`、`updateScore(name, playerId, score, metadata)`、`removePlayerFromLeaderboard(name, playerId)`、`clearLeaderboard(name)`、`deleteLeaderboard(name)`。
  - 单点查询：`getScore(name, playerId)`（返回 `false` 表示玩家不在榜单中，`outScore` 值无效）、`getRank(name, playerId)`（返回排名从 1 开始，返回 `0` 表示玩家不在榜单中）。
  - 区间切片：`getTopPlayers(name, count)`、`getSurroundingPlayers(name, playerId, count)`。
  - **分页查询**：`getLeaderboardPage(name, offset, count)`，按偏移量获取指定区间的玩家与分数列表。`offset` 从 0 开始，超出榜单范围返回空列表。
  - **批量查询**：`getScoresBatch(name, playerIds)` 和 `getRanksBatch(name, playerIds)`，批量查询多个玩家的分数或排名。
  - **榜单总人数**：`getLeaderboardSize(name)`。
  - **榜单列表**：`listLeaderboards()`，返回所有已创建的排行榜名称列表。
- **快照与恢复**（框架内置，对用户透明）：
  - **快照文件格式**：快照文件头部为 4 字节框架版本号（前 2 字节为大端主版本号，后 2 字节为大端次版本号），随后为序列化的榜单数据，末尾为 4 字节 CRC32 校验和。启动恢复时先校验版本号，主版本不同直接放弃恢复；次版本不同时，由 `leaderboard.snapshot_strict_version` 配置决定行为：`true`（默认）放弃恢复，`false` 尝试兼容恢复。
  - 正常关闭时自动序列化全量快照。
  - **快照写入强制采用「临时文件 + 原子重命名」策略**：先写入临时文件，追加 CRC 校验后执行 `fsync` 确保落盘，再通过 `rename` 原子替换正式目标文件。
  - 启动时自动检测正式快照文件是否存在且校验通过，校验通过则恢复，失败则从空状态启动。**恢复为 all-or-nothing**：先校验 CRC32，再校验版本头，最后逐榜解析——任一环节失败即整体放弃、从空状态启动，绝不部分恢复。其中榜单 `sortOrder` 的编码值仅接受 `0`(asc) / `1`(desc)，其他值视为快照损坏并中止整个恢复。
  - 周期性异步快照作为崩溃兜底。
  - 快照为私有二进制格式，同版本兼容；跨次版本不保证兼容。
  - 用户可通过 `saveLeaderboardSnapshot()` API 手动触发快照。
- **⚠️【C SDK 边界的返回值编码】多值查询在 C ABI 层以 `GalaxyBuffer`（字节流）返回**，宿主侧由 `encode_pairs_buffer` / 定长数组打包，业务层须自行解包：
  - `getTopPlayers` / `getSurroundingPlayers` / `getLeaderboardPage`：每条记录 **12 字节**，`[4 字节 int32 playerId][8 字节 int64 score]` 依次排列，**采用 `memcpy` 原生字节序（非网络序）**——因插件与宿主同机同 ABI，直接按本机布局解包即可，禁止再作字节序转换。**结果为空时返回 `data = nullptr, length = 0`，必须先判空再解包**；**不含昵称**，业务层需另调 `getPlayerProfile` 补充。
  - `getScoresBatch` 返回 8 字节/项的 int64 数组（同样原生字节序），`getRanksBatch` 返回 4 字节/项的 int32 数组，均为等长数组、与入参 `playerIds` 顺序一一对应。**玩家不在榜时该项为 0**；**榜单不存在时返回"长度等于入参数组、全 0"的向量**（fallback 分支）。因此批量接口**无法区分"0 分"与"不在榜"**，如需区分请用 `getScore`（返回 `bool`）。
- **框架不负责**：分数计算逻辑、上榜过滤条件、奖励发放。

---

### 2.4 聊天系统（框架负责消息路由、持久化与频道管理）

- **频道模型**：聊天不再是简单的"世界聊天+房间聊天"，而是基于频道的统一模型。框架内置三种频道类型：
  - **世界频道**（`__world__`）：框架启动时自动创建，玩家登录自动加入，离线自动离开。不受任何人数限制。
  - **房间频道**（`room:<roomId>`）：与游戏房间绑定，房间创建时自动创建频道，房间解散时自动销毁。仅房间内玩家可收发消息。
  - **私聊频道**（`dm:<playerId1>:<playerId2>`）：两个玩家之间的一对一私聊，由框架在首次私聊请求时自动创建，playerId1 < playerId2 保证频道 ID 唯一（发送入口对非规范化 ID 如 `dm:5:3` 自动重映射为 canonical `dm:3:5`，确保双方共享同一频道）。双方均可收发消息，第三方无法加入。**每个玩家同时活跃的私聊频道数量受 `chat.max_dm_channels_per_player` 限制**（默认 100），超出则拒绝创建新私聊频道并返回错误码，防止恶意玩家向全服发起私聊制造海量频道对象。**私聊频道成员关系在玩家离线后持久化**（与 world/room 等 managed 频道不同，DM 频道不在 `on_player_offline` 时移除成员、亦不清空 `player_dm_channels_` 索引），双方可同时离线且频道仍可用，避免重连后因成员集合为空导致发送被拒；同时防止玩家通过重连绕过私聊频道数量上限。
- **频道加入/离开**：玩家通过 `joinChannel(channelId)` / `leaveChannel(channelId)` 显式管理频道订阅。世界频道和房间频道由框架自动管理，无需手动操作。**私聊频道的 `joinChannel` / `leaveChannel` 为 no-op**（成员集合由首次发送时自动注入双方，第三方调用 join 不插入成员，leave 也不移除双方），与"第三方无法加入"语义一致。玩家可同时订阅多个频道，消息按频道隔离路由。
- **实时在线推送**：发送方消息持久化投递至 `db_io` 的同时，框架构建 `ChatMessagePush`（msg_id `0x0048`，字段：`channel_id` / `sender_id` / `message` / `timestamp`）protobuf frame，通过 `build_frame_auto_compress` + `MessageFactory::serialize` 序列化为 `std::shared_ptr<std::vector<uint8_t>>` 零拷贝共享给所有在线订阅者的 session（`Session::send`），跳过 `kClosed` 相位连接。推送机制与 §2.7 通知系统的 `NotificationPush` 一致。
- **消息持久化**：框架将每条聊天消息存储到数据库 `chat_messages` 表（频道 ID、发送者 ID、消息内容、时间戳），默认保留 7 天（由 `chat.message_retention_days` 配置）。玩家加入频道时，可通过 `getChannelHistory(channelId, beforeTime, count)` API 获取历史消息，实现离线消息同步。
- **消息长度约束**：单条消息最大 4096 字节（UTF-8），超出则框架直接拒绝。
- **频率限制**：世界频道冷却时间可配置（默认 5 秒，**由 `chat.global_cooldown_sec` 控制**），**冷却按玩家 ID 独立统计、与 IP 无关；但冷却记录随玩家离线清除，故严格来说是「按会话」生效**——玩家可通过「发消息→断线→重连」绕过冷却。（对比：私聊频道数量计数器**不随离线清除**，以防重连绕过上限。）房间频道和私聊频道的频率限制由用户自行实现。
- **敏感词过滤与消息拦截钩子**（可选）：框架调用 `onChatMessage` 钩子，默认放行。钩子可修改消息内容或返回空字符串表示拦截。**业务层可在此钩子中实现拉黑/屏蔽逻辑**（如检查发送者是否在被拉黑列表中，返回空字符串拦截消息），无需框架提供独立的 block API。

**数据库表结构**：
```sql
CREATE TABLE chat_messages (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    channel_id TEXT NOT NULL,
    sender_id INTEGER NOT NULL,
    message TEXT NOT NULL,
    timestamp INTEGER NOT NULL
);
CREATE INDEX idx_chat_channel_time ON chat_messages(channel_id, timestamp);
CREATE INDEX idx_chat_channel_id ON chat_messages(channel_id, id);
CREATE INDEX idx_chat_sender ON chat_messages(sender_id);
```
- **数据清理**：框架按 `chat.message_retention_days`（默认 7 天）定期清理超期消息，清理任务投递至 `db_io` 线程执行。

---

### 2.5 匹配系统（框架负责调度与房间创建，匹配算法完全由用户扩展）

- **匹配池管理**：客户端请求需携带 `required_players` 和可选的匹配条件。**`required_players` 入队时被钳制到 `[2, room.max_players_limit]`**：小于 2 视为非法（匹配至少 2 人），大于房间人数上限则钳制至上限，避免后续房间创建因超员失败。**匹配条件（`match_criteria`）** 为键值对字符串（格式 `key1=val1;key2=val2`，最长 256 字节），如 `skill=100-150;mode=ranked`，用于匹配算法的分类过滤。**匹配元数据（`user_match_data`）为自定义二进制块，最大长度限制为 1KB，超出则框架直接拒绝请求。** 框架将玩家加入队列。**匹配入队成功后，框架立即调用 `onMatchEnqueued` 钩子**，由游戏逻辑向客户端发送"匹配已开始"的确认响应。
- **匹配算法钩子**：定时调用 `onMatchRequest`，用户返回匹配列表，框架进行有效性校验（玩家 ID 须在匹配池中、无重复、数量须 >= `requiredPlayers` 且 <= `room.max_players_limit`）。校验失败则丢弃本次匹配结果，等待下一轮调度。`MatchEntrySummary` 中包含 `matchCriteria` 字段，供业务层匹配算法使用。
- **匹配条件扩展**：框架支持匹配条件随时间自动扩展，由 `matchmaker.criteria_expand_interval_sec`（默认 10 秒）控制扩展间隔，`matchmaker.criteria_expand_max_rounds`（默认 5）控制最大扩展轮次。每轮扩展时框架对匹配池中每个玩家调用 `onMatchCriteriaExpand` 钩子（传入该玩家当前已扩展的 `currentCriteria` 与当前轮次 `round`），游戏逻辑返回放宽后的匹配条件，用于实现"逐步放宽匹配范围"策略。**扩展定时器为周期性定时器**：即使某一轮触发时匹配池为空，定时器仍 re-arm 自身以保持存活，确保后续新入队条目能被及时扩展（与 `on_match_tick` 的空池路径行为一致）。
- **匹配成功处理**：校验通过后移出队列，调用 `onMatchSuccess`，框架创建房间（内部标记为自动开始模式，跳过准备阶段，全员加入后直接推进至 `onBeforeGameStart` 校验流程）。**若校验失败，则直接解散该房间并通知所有匹配成功玩家匹配失败，避免产生无效空房间。**
- **异常处理**：取消/断线/超时调用 `onMatchCanceled`。客户端断线时自动取消匹配。**匹配成功/失败的具体客户端通知由游戏逻辑在钩子中自行发送。**
- **匹配队列查询**：游戏逻辑可通过 `getMatchQueueSize()` API 查询当前匹配池中等待玩家数量，用于运维监控与动态调整匹配参数。
- **⚠️【匹配房参数硬编码】`MatchEngine::form_room` 创建房间时的参数是写死的，业务层无法通过匹配请求改写**（源码 `match_engine.cpp::form_room`）：

  ```cpp
  int rc = room_engine_->create_room(
      player_ids[0], "matchmade",            // ← category 硬编码
      max_players,                            // = matched.size()
      /*encrypted=*/false, std::string{},
      /*metadata=*/std::vector<uint8_t>{},    // ← 空
      /*label=*/std::string{},                // ← 空
      /*auto_start=*/true, out_room_id);
  ```

  即匹配房的 `category` 恒为 **`"matchmade"`**（不是业务自定义分类）、建房价 `metadata` 与 `label` 均为空、`max_players` 精确等于匹配人数、`auto_start = true`（满员即开局、跳过 `all_ready()` 校验）。**业务层只能事后补写**：在 `onRoomCreated` 钩子内调用 `setRoomMetadata` / `setRoomLabel` 写入自己的模式标识与配置；房间列表/过滤需对 `"matchmade"` 单列一支。
  **补写时序保证**：`onMatchSuccess` 在 `form_room()` **之前**派发（源码 `match_engine.cpp` 第 315–316 行顺序），业务层可在 `onMatchSuccess` 中记录 `{房主 playerId → 模式}` 临时表；且 `create_room` 内 `add_player` → arm 定时器 → 触发 `onRoomCreated` 钩子在同一任务中按 FIFO 执行，故**补写必然先于最后一名玩家入座触发的 auto-start**。

---

### 2.6 运维管理

- 支持控制台命令：
  - `stats`：服务器运行统计（含各协议在线数（TCP/WebSocket 分项）、内存使用、房间数、匹配队列长度）。
  - `list_players`：列出在线玩家列表（支持分页，单页上限 100）。
  - `list_rooms`：列出活跃房间列表（含房间 ID、分类、人数、状态）。
  - `kick <player_id>`：踢出指定玩家。
  - `ban <player_id> [duration_sec]`：封禁玩家（`0` 为永久，内部存为 `-1`）。
  - `unban <player_id>`：解除封禁。
  - `reload`：重新加载配置文件（热更新配置项，不重启进程）。
  - `shutdown`：优雅关闭服务器。
  - `mem_stats`：输出内存使用统计与排行榜快照文件大小。
  - `pause_match` / `resume_match`：暂停/恢复匹配调度。
- **账号运维命令**（面向"死账号清理"场景，**强制两步走**）：
  - `reset_password <player_id> <new_password>`：GM 强制重置密码，**不需要旧密码**。成功后失效该玩家全部令牌并断开全部连接。
    - 新密码仍须满足强度规则（否则返回 `1002`）；账号不存在返回 `1004`；**设备/Custom 虚拟账号返回 `1009` 拒绝**——其 `password_hash` 为哨兵 `!nopassword`，写入真实哈希会使框架生成的虚拟邮箱（`device_<id>@galaxy.device`）变成可密码登录入口，破坏"虚拟账号无密码"契约。
  - `delete_account <player_id>`：删除单个账号及其**全部关联数据**（`storage_objects`/`wallet_ledger`/`chat_messages`/`notifications`/`players`/`accounts`，单个 db_io 事务），并先从房间移除席位、从全部排行榜移除记录。
  - `list_inactive <days> [sample_limit]`：**只读预览**，列出 `days` 天未登录的账号总数与样本（从未登录者按 `created_at` 计算）。**执行删除前必须先跑此命令。**
  - `purge_inactive <days> [--yes]`：批量删除 `days` 天未登录的账号。**不带 `--yes` 时只打印待删数量与确认提示，不执行删除**；带 `--yes` 才真正删除。
    - **跳过当前在线的账号**（死账号本就不在线，跳过可避免误伤刚好登录的长期未登录玩家）。
    - **分批提交**：每 100 个账号合并为**一个** db_io 事务（避免逐账号投递任务撑爆写队列、阻塞全局 strand）；每批完成打印一次进度。内存侧清理（撤销令牌、清排行榜与房间席位）在全局 strand 一次完成。
    - **不做自动备份**：不可逆操作靠"先 `list_inactive` 预览 + `--yes` 显式确认"两道防线兜底。
- **控制台输入防护**：控制台单行输入最大长度限制为 1KB，超出直接丢弃并提示，防止缓冲区溢出。
- **控制台命令线程模型**：控制台输入运行于独立后台线程，所有命令解析后的执行逻辑必须投递到全局主线程 strand 内串行执行，禁止在控制台线程直接操作全局数据、调用框架 API。`shutdown` 等长流程命令触发后，控制台线程需安全退出，不得阻塞进程终止。**shutdown 期间的命令防护**：一旦 `shutdown` 流程启动（`shutting_down` 标志置位），除 `shutdown` 本身（幂等重入为 no-op）外的所有控制台命令均被拒绝并提示"服务器正在关闭"，避免命令与 teardown 序列竞态（如 `kick` 在 `close_all_sessions` 后访问 session_mgr、`reload` 在 `stop_timers` 后重 arm 定时器）。
- **封禁实时生效**：执行 `ban` 命令后，立即断开该玩家所有在线连接、失效所有令牌，登录时校验 `banned_until` 字段拒绝登录。
- **shutdown 标准关闭流程**：一旦触发，立即停止所有端口监听、拒绝新连接与新登录请求，关闭流程不可被取消或中断。执行步骤：停止监听 → 断开所有现存 TCP/WebSocket 连接（触发 `onPlayerDisconnected` 确保业务层感知）→ 停止计算线程池（等待在途任务完成或超时）→ `onServerShutdown` → 批量保存玩家数据（复用 `batchSavePlayers` 机制，每批 1000 人合并为单个 `db_io` 事务）→ 销毁房间 → 排行榜全量快照 → 关闭数据库 → 日志刷盘退出。**shutdown 超时保护**：整个 shutdown 流程设置超时阈值（由 `server.shutdown_timeout_sec` 配置，默认 30 秒），超时后跳过非核心数据保存、强制退出，避免大规模玩家场景下进程被系统杀死。

**主线程的两段等待（超时保护的正确作用域）**：主线程必须区分「关机**请求**」与「关机**完成**」两个事件，二者的超时语义完全不同：

| 阶段 | 等待对象 | 超时 | 说明 |
|---|---|---|---|
| Phase A | `shutdown_requested` | **无超时** | 服务器正常运行时必须一直阻塞在此。正常运行没有任何东西需要超时 |
| Phase B | `shutdown_done` | `shutdown_timeout_sec` | 仅在关机流程**已在飞行中**后，才对关机过程限时 |

> **实现要点（已修复的缺陷）**：若把超时直接用在 `shutdown_done` 上，该 promise 只有关机**真正完成**才会就绪，于是正常运行期间它永远不就绪、超时必然触发——表现为**无论有没有人操作，进程活不过 `shutdown_timeout_sec` 就自行打印 `shutdown timeout exceeded` 并退出**。`shutdown_requested` 由 `begin_shutdown()` 在 `shutting_down.exchange(true)` 守卫之后设置，所有关机路径（信号、控制台 `shutdown`、数据库致命错误）均经由此处，守卫保证只设置一次。

**超时后的降级路径（非硬杀）**：「跳过非核心数据保存」应按**降级**实现，而非从外部直接 `std::exit`。超时后主线程先置 `shutdown_deadline_exceeded` 标志，让关机流程**自行跳过可跳步骤**并快速收敛，再给一段有界宽限期（`kDegradedGraceMs`，2 秒）等待其完成：

| 步骤 | 性质 | 超时后 |
|---|---|---|
| 停止监听 / 停止定时器 / 停计算池 | 核心（安全相关） | 仍执行 |
| **批量保存玩家数据 + `db_io` 同步等待** | **核心（不可恢复）** | **绝不跳过** |
| 销毁房间（纯内存状态） | 非核心 | 跳过 |
| 排行榜全量快照（可从 DB 重建） | 非核心 | 跳过 |

只有连降级路径都无法收敛（说明卡在核心步骤）时，才 `std::exit(1)` 强制退出。直接在超时点硬杀会把**已完成的保存一并作废**，不符合本节「跳过非核心保存」的语义。
- **reload 热更新范围**：仅支持动态重载可热更新的配置项（如日志级别、匹配参数、聊天冷却时间等），涉及端口、TLS 证书、数据库路径等需重启生效的配置项，`reload` 时静默忽略并记录日志提示。

---

### 2.7 通知系统（框架负责存储与推送，用户负责通知内容与触发逻辑）

框架提供内置的通知系统，支持向在线/离线玩家发送通知，并持久化存储以便离线玩家上线后拉取。

- **通知类型**：
  - **持久化通知**：存储到数据库，玩家在线时实时推送，离线时缓存，上线后通过 `getNotifications` API 拉取。适用于系统公告、奖励发放、锦标赛结果等。
  - **实时通知**：仅推送给在线玩家，不持久化存储。适用于实时提示、临时状态更新等。
- **通知结构**：每条通知包含 `code`（通知代码，用于分类和客户端路由，0 为系统保留，1-999 为框架预留，1000+ 为游戏逻辑自定义）、`content`（JSON 字符串，最大 4096 字节）、`senderId`（发送者 ID，`-1` 表示系统发送；在玩家上下文中调用时取调用者 playerId，见下）、`createdAt`（创建时间戳；同一批次的所有通知共享同一 `createdAt`）。
- **发送通知**：
  - `sendNotification(playerId, code, content, persistent)`：向单个玩家发送通知。`senderId` 取调用者上下文（由 business 消息派发入口的 RAII 调用者作用域给出）：玩家在业务 handler/RPC 中调用即记为调用者 playerId；系统上下文（cron、定时器、房间 strand 钩子、控制台/关停等）无调用者，记为 `-1`。
  - `sendNotificationBatch(playerIds, code, content, persistent)`：向多个玩家批量发送通知。批内 `senderId` 一致、共享同一 `createdAt`；整批只构造一次 `NotificationPush` 帧（序列化 + 压缩一次）并把共享缓冲投递给所有在线接收者。持久化记录按固定大小（100 条）分批，每批作为独立 `NotificationWrite` 任务投递并复用同一预编译 INSERT 语句。
  - 持久化通知写入 `db_io` 线程，实时通知直接通过主线程推送。
  - **db_io 队列满时的降级策略**：持久化通知写入任务投递至 `db_io` 时，若队列已满（达到 `database.max_queue_size` 上限），通知写入任务被丢弃并记录 ERROR 日志（单条发送含目标玩家 ID 与通知 code；批量发送按批记录该批玩家列表与通知 code）。**实时推送不受影响**——在线玩家仍能收到通知的实时推送，仅离线玩家的持久化缓存丢失。此降级策略保证通知写入不会阻塞全局 strand，也不会挤占玩家数据持久化的任务槽。业务层如需确保通知不丢失，可通过 `sendNotificationBatch` 分批发送并控制发送频率。
- **通知拉取**：`getNotifications(playerId, cursor, limit)`：基于游标的分页查询，`cursor` 为上一页最后一条通知的 ID（首次查询传 `0`），返回 `limit` 条通知。下一页游标为返回列表中最后一条通知的 ID；若返回条数小于 `limit`，表示已到末尾。客户端登录后调用此 API 拉取离线期间的通知。
- **通知标记已读**：`markNotificationsRead(playerId, notificationIds)`：标记指定通知为已读。框架不自动删除已读通知，由游戏逻辑通过 `deleteNotifications` API 清理。
- **通知删除**：`deleteNotifications(playerId, beforeTime)`：按 id 游标删除——删除 `id < beforeTime` 的通知（`beforeTime` 为 exclusive 的通知 `id` 上界，传 `0` 或负值表示删除该玩家全部通知），用于定期清理旧通知。注意 `beforeTime` 并非时间戳；`cleanup_expired_notifications` 的保留期清理仍按 `created_at` 判定。
- **框架不负责**：通知的触发逻辑（何时发送什么通知）、通知的客户端 UI 展示、推送通知（APNs/FCM）。推送通知需由游戏逻辑自行对接第三方推送服务。

**数据库表结构**：
```sql
CREATE TABLE notifications (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    player_id INTEGER NOT NULL,
    code INTEGER NOT NULL,
    content TEXT NOT NULL,
    sender_id INTEGER NOT NULL DEFAULT -1,
    created_at INTEGER NOT NULL,
    read INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_notifications_player ON notifications(player_id, read, created_at);
CREATE INDEX idx_notifications_player_id ON notifications(player_id, id);
```
- **数据清理**：框架按 `notification.max_retention_days`（默认 30 天）清理超期通知；**清理周期由 `notification.cleanup_interval_sec` 控制，默认 86400 秒（每日一次）**。清理任务投递至 `db_io` 线程执行。

---

### 2.8 锦标赛（框架基于排行榜引擎扩展，提供调度与规则管理）

锦标赛是限时比赛，基于排行榜引擎扩展。框架提供锦标赛的创建、调度、分数提交和结束流程，用户负责奖励发放和赛制规则。

- **锦标赛与排行榜的关系**：每个锦标赛内部关联一个专用排行榜（自动创建，命名规则 `tournament:<tournamentId>`），排行榜的 `sortOrder`、`maxSize` 由锦标赛配置决定。**锦标赛关联的排行榜强制以 `resetSchedule=""` 创建，禁止独立设置重置调度**，其重置由锦标赛自身的 `resetSchedule` 控制——锦标赛重置时同步清空关联排行榜。锦标赛结束后排行榜保留，可供查询历史成绩。
- **创建锦标赛**：`createTournament(config)` API，config 包含：
  - `name`：锦标赛名称。
  - `sortOrder`：`asc` / `desc`。
  - `startTime`：开始时间戳（Unix 秒），`0` 表示立即开始。
  - `duration`：持续时间（秒）。
  - `maxAttempts`：每个玩家最大分数提交次数，`0` 表示不限制。
  - `joinRequired`：是否要求玩家先加入才能提交分数（`true` / `false`）。
  - `maxPlayers`：最大参赛人数，`0` 表示不限制。
  - `resetSchedule`：重置调度（Cron 表达式），用于周期性锦标赛（如每周一凌晨重置），空字符串表示不重置。
  - **`tournamentId` 由框架自动生成**（UUID v4，通过 canonical `galaxy::core::utils::generate_uuid()` 实现，生成失败返回空 ID 硬失败），返回给调用方。锦标赛模块不持有独立的 UUID 生成实现，统一复用 `galaxy_core` 的 crypto_utils，避免实现重复与依赖分散。
- **锦标赛状态**：
  - `0 = SCHEDULED`：已创建，未开始。
  - `1 = ACTIVE`：正在进行，玩家可提交分数。
  - `2 = ENDED`：已结束，不可提交分数。
  - `3 = CANCELED`：已取消。
- **玩家交互**：
  - `joinTournament(tournamentId)`：玩家加入锦标赛（若 `joinRequired=true` 且未满）。
  - `submitTournamentScore(tournamentId, playerId, score, metadata)`：提交分数，框架校验锦标赛状态（须为 `ACTIVE`）、提交次数限制（`maxAttempts`）与加入要求（`joinRequired=true` 时玩家须已在 `joined` 集合中，否则返回 `TournamentNotJoined = 6105`）后写入关联排行榜。
  - `cancelTournament(tournamentId)`：取消锦标赛，状态置为 `CANCELED`，已提交分数保留但不再接受新提交。
  - `getTournamentInfo(tournamentId)`：获取锦标赛信息与当前排名。
  - `getTournamentList(status)`：按状态列出锦标赛（`-1` 表示所有状态）。
- **锦标赛结束**：到达结束时间后，框架自动将锦标赛状态设为 `ENDED`，**取消该锦标赛的 `reset_timer`**（防止 ENDED 后 cron 仍触发清空关联排行榜、抹掉历史成绩），调用 `onTournamentEnded` 钩子，游戏逻辑在此钩子中计算排名并发放奖励。**`cancelTournament` 取消的锦标赛不触发 `onTournamentEnded`**，业务层调用 `cancelTournament` 时自行处理取消逻辑。
- **框架不负责**：奖励发放逻辑、锦标赛的赛制规则（如淘汰赛、瑞士轮）、参赛资格校验（如段位要求）。这些由游戏逻辑在钩子中实现。

---

## 3. 技术架构

### 3.1 线程模型

框架采用多线程模型，按职责划分线程，各线程通过任务投递机制（`boost::asio::post`）协作，禁止使用共享内存 + 锁的方式直接跨线程读写数据。线程总数与 io_context 归属如下：

| 线程 | 数量 | io_context | 说明 |
|------|------|-----------|------|
| 主线程池（main_io） | 1~N（可配置） | 每线程独立 `boost::asio::io_context` | 网络 I/O、业务逻辑、脚本执行、定时器调度 |
| 数据库线程（db_io） | 1（固定，不可配置） | 独立 `boost::asio::io_context` | SQLite 读写，FIFO 串行，持有唯一数据库连接 |
| 日志线程（log_io） | 1（固定，不可配置） | 独立 `boost::asio::io_context` | 异步日志写入，通过 MPSC 无锁队列接收日志 |
| 计算线程池 | 1~N（可配置） | 无（裸线程 + 任务队列） | CPU 密集型计算（bcrypt 哈希/校验），不依赖 Boost.Asio |
| 控制台线程 | 1（固定，不可配置） | 无（裸线程，非阻塞轮询 stdin） | 运维命令输入，仅做文本解析与投递，不访问框架数据 |
| HTTP 线程池 | 0~N（可配置，可禁用，默认禁用） | 独立 `boost::asio::io_context` | 异步 HTTP/HTTPS 请求（`httpRequest` API），对接第三方服务；`server.http_enabled=false`（默认）时不启动（0 线程） |

**关键设计说明**：

- **主线程池**：默认单线程运行一个 `io_context`。线程数由 `server.worker_threads` 配置项控制（默认 1）。多线程模式下，每个工作线程创建并运行**独立的** `boost::asio::io_context` 实例（非共享同一 `io_context`），新连接按 round-robin 分配到各线程，同一连接的所有后续 I/O 与业务逻辑固定在同一线程。房间在创建时绑定到当前线程，该房间的 strand 后续所有操作均在该线程内串行。QuickJS 宿主为每条工作线程创建独立 `JsHost`，房间 strand 固定绑定线程，保证状态隔离。全局状态（玩家在线表、房间表、匹配池、排行榜引擎、锦标赛引擎、通知系统、会话管理表）通过全局 strand 保护，该 strand 绑定到主线程池中的第一个线程（线程 0）。

- **数据库线程**：全局唯一，运行独立 `io_context`。持有唯一 SQLite 连接，所有持久化操作通过任务队列投递到此线程 FIFO 串行执行，禁止任务插队、优先级调度或并发执行。SQLite 编译参数 `SQLITE_THREADSAFE=0` 配合此单线程设计，关闭内部互斥锁，最大化性能。SQLite 连接句柄仅在 `db_io` 线程内创建、访问与销毁。数据库事务内严禁执行任何业务钩子、脚本调用或回调逻辑。排行榜快照文件的写入同样投递至 `db_io` 线程执行（序列化在主线程全局 strand 完成，文件写入投递至 `db_io`），统一文件 I/O 入口。

- **日志线程**：全局唯一，运行独立 `io_context`。所有日志输出通过多生产者单消费者无锁队列（MPSC，基于 `std::atomic` 实现）投递到此线程，支持主线程池（多线程）、计算线程池、数据库线程、控制台线程等任意线程的并发日志写入，不阻塞调用方。日志文件滚动、flush 等文件操作均在 `log_io` 线程内完成。当日志系统全局开关 `logging.enabled=false` 时，日志线程不启动，不创建日志文件。

- **计算线程池**：裸线程池（`std::thread` + 线程安全任务队列），不依赖 `boost::asio::io_context`。专门处理 bcrypt 哈希/校验等 CPU 密集型计算。任务队列最大长度由 `security.compute_max_queue_size` 控制（默认 256），超过阈值后拒绝新的注册/登录请求，立即返回「服务器繁忙」错误码，不入队。线程数由 `server.compute_threads` 配置项控制（默认 1）。计算线程池虽自身不运行 `io_context`，但持有主线程全局 strand 所属 `io_context` 的裸指针引用，计算完成后通过 `boost::asio::post(io_context, handler)` 将结果投递回全局 strand 继续业务逻辑。bcrypt 计算时间可控（cost=12 约 0.1–0.3 秒），不设单任务超时；过载保护通过队列长度上限实现。**shutdown 安全保证**：shutdown 流程中必须先停止计算线程池（拒绝新任务、等待所有在途任务自然完成、join 所有线程），再销毁主线程 `io_context`，确保不存在向已销毁 `io_context` post 任务的悬空风险。

- **控制台线程**：裸线程，非阻塞轮询 `stdin`（100ms 间隔检查 `stopping` 标志以确保 shutdown 时安全退出，满足 §2.6 "控制台线程需安全退出，不得阻塞进程终止"），解析命令文本后通过 `boost::asio::post` 投递到主线程全局 strand 执行。不访问任何框架内部数据，仅负责文本输入与投递。

- **定时器调度**：所有定时器（房间超时、心跳扫描、令牌过期清理、匹配调度、排行榜快照、脏队列同步、锦标赛状态切换、排行榜重置调度、通知过期清理、关闭排空定时器）统一基于主线程 `io_context` 的 `boost::asio::steady_timer` 实现，使用 `std::chrono::steady_clock` 单调时钟。禁止使用系统时钟计算时间差或驱动定时器逻辑；仅在展示绝对时间、写入数据库时间戳时使用 `std::chrono::system_clock`。**框架对定时器总数实施硬上限约束**（由 `server.max_timers` 配置，默认 10000），`startTimer` 创建时校验当前定时器总数，超过上限则拒绝创建并返回 `0`（表示创建失败），同时记录 WARNING 日志，防止业务层无限制创建定时器拖垮事件循环。

- **游戏逻辑消息（0x1000–0xFFFF）的 handler 恒在全局 strand 执行**：调用链为 `Session::forward_business()`（IO 线程）→ `post_to_strand(global_strand_)` → `GalaxyServiceImpl::dispatch_business_message()` → `dispatch_game_logic()` → **同步调用**业务 handler，全流程**不存在任何房间 strand 路由分支**。由此产生以下契约：
  - handler 内 `ctx.executionMode` 恒为 **`"before"`**（框架对游戏逻辑消息硬编码此值，不是 `"rpc"`）；
  - `ctx.roomId` 由 `buildContextFromSession` 填充（玩家在房间则 >0，否则 0），这是 handler 判断"是否房间内消息"的唯一依据；
  - `getPlayerProfile` / `getPlayerIp` / `getPlayerRoomId` / `getRoomPlayers` 等 global-only 查询可在 handler 内直接调用（无需跨 strand 预取）；
  - 需要投递到房间 strand 的任务，必须走 `sendRoomSignal` 或 `post` 机制，**禁止在 handler 内直接改房间侧业务对象**；
  - `setCurrentContext()` **只在全局 strand 的消息派发路径**（RPC / 框架业务消息 / 游戏逻辑消息）被调用；**房间 strand 上的定时器回调与全部房间钩子均不调用**——这直接决定了 §2.2 中 `kickPlayerFromRoom` 与 §5.3 中 `writeStorageObject` 的调用上下文约束。
  - `onBeforeMessage` 在 handler **之前同步执行**（全局 strand），返回空则框架回错误码 `3 MsgIntercepted`；`onAfterMessage` 在响应发出后**异步 post 到全局 strand**，不能修改响应。
  - handler 抛出的 `std::exception` 被框架捕获并记 ERROR 日志（不崩溃进程），但**响应不会发出**；业务层须在 handler 内自行 try/catch 并回错误码。
  - handler 返回**空 buffer 表示不下发任何响应**（客户端会一直等到自身超时），需要"必回执"的消息必须显式回非空 buffer 或显式调用 `sendMessage`。
- **世界房（roomId=0）与"是否在房间"判定**：框架启动时建一个 id=0 的世界房，玩家登录即加入（供 `broadcastGlobal` 枚举在线玩家）。**世界房成员资格与 `player_to_room_` 映射完全分离**——`join_world` 不写该映射，`get_player_room_id()` 只查该映射、查不到就返回 0。因此 `ctx.roomId == 0` 的语义恒为"**不在任何普通房间**"，业务层可用 `ctx.roomId > 0` 判断"该玩家当前是否在游戏房间里"，不受世界房干扰；玩家可同时在世界房 + 一个普通房，二者不冲突。`broadcastGlobal` 内部走 `get_world_room_players()`，只投给"已登录并在世界房"的玩家，与 `broadcastRoom` 是两套独立通道。

- **Cron 表达式格式**：所有 Cron 表达式（`scheduleCronJob`、排行榜 `resetSchedule`、锦标赛 `resetSchedule`）统一采用标准 5 字段 UNIX cron 格式：`分 时 日 月 周`。字段取值范围：分 0-59，时 0-23，日 1-31，月 1-12，周 0-7（0 和 7 均表示周日）。支持逗号分隔列表、连字符范围、`*/N` 步进语法。不支持秒级字段、`L`/`W`/`#` 等扩展语法。`getNextCronTime` 工具函数基于此格式计算下次触发时间。示例：`0 0 * * 1` = 每周一 00:00，`*/30 * * * *` = 每 30 分钟。
  - **★时区：cron 字段按本地时间解析**（标准 UNIX crontab 语义，与日志时间戳、启动 banner 口径一致，`cron_parser.cpp` 的 `to_local_tm()` 用 `localtime_r`/`localtime_s`）。**配置时直接按运维所在时区书写，无需换算**。示例：`0 19 * * *` = 每天本地 19:00（`scheduleCronJob` 内部仍换算为 epoch 毫秒后再 `startTimer`，定时器本身走 `steady_clock`，不受时区影响）。
  - **DST 边界（已知限制）**：本地时间语义下，实行夏令时的时区存在边界行为——春季拨快时被跳过的本地小时内不触发；秋季拨慢时重复的本地小时可能触发两次。中国（UTC+8，无夏令时）不受影响。

**线程总数评估**：最低配置下共 5 个线程（1 主 + 1 数据库 + 1 日志 + 1 计算 + 1 控制台；HTTP 默认禁用，`server.http_enabled=false`）。当 `server.http_enabled=true`（对接第三方服务）时，额外启动 `http_threads`（默认 2）个 HTTP 线程，共 7 个线程。计算线程池与 HTTP 线程池可按需扩展以利用多核 CPU。

**主线程数扩展限制（deferred item 43）**：`server.worker_threads > 1` 的多线程 main_io 模式存在**已知的 const-read 安全缺口**——全局状态虽由全局 strand 保护，但来自其他 strand 的 const 读尚未加固。启动时会打印 WARNING：

```
worker_threads=N > 1: multi-thread main_io mode has known const-read safety
gaps (deferred item 43). Use worker_threads=1 for production safety.
```

因此**生产环境请保持 `worker_threads=1`**（默认值，安全）。该缺口修复前，扩展主线程数仅建议用于压测与验证，不得用于生产。

**钩子执行时长约束**：所有钩子（含消息处理回调）均为同步执行，单次执行耗时建议控制在 5ms 以内。严禁在钩子中执行任何数据库读写、文件 IO、线程休眠、大规模循环遍历等阻塞操作。复杂逻辑必须拆分为多步定时器任务或异步投递，避免阻塞事件循环。**框架内置钩子耗时监控**：框架在所有钩子执行前后记录耗时，超过 10ms 时自动打印 WARNING 日志（含钩子名称与耗时），超过 50ms 打印 ERROR 日志并触发「慢钩子」计数器，便于运维排查。

**钩子耗时监控的统一实现路线（invoke_hook）**：为确保上述监控对全部钩子无遗漏地生效，并避免「新增钩子时忘记绑定计时器」这一类隐性 BUG，框架规定所有 `IGameLogicHost` 钩子派发**必须**经由统一的模板函数 `core::utils::invoke_hook()` 完成，不得在派发点直接调用 `host->onXxx(...)` 而绕过计时。该函数提供两个重载：

- **默认阈值重载**：`invoke_hook(log_tag, hook_name, player_id, fn)`，采用本节上述通用阈值（10ms WARN / 50ms ERROR），适用于绝大多数钩子。内部以 RAII `HookTimer` 包裹 `fn()` 的执行，并把钩子返回值原样转发给调用方。
- **自定义阈值重载**：`invoke_hook(log_tag, hook_name, player_id, warn_us, err_us, fn)`，用于阈值更严的钩子。当前仅 `onBeforeMessage`（§6.3）使用此重载，阈值为 5ms WARN / 10ms ERROR。

两重载均保证：「慢钩子」计数器在耗时 >50ms 时**始终**递增，不受自定义日志阈值影响，从而保证 §3.1 的聚合监控对所有钩子口径一致。`HookTimer` 析构与 `invoke_hook` 自定义阈值路径共享同一份 `log_elapsed()` 日志/计数逻辑，避免两套实现出现口径漂移。

**新增钩子的强制约定**：后续因功能扩展新增 `IGameLogicHost` 钩子时，对应的派发点（通常位于各业务引擎的 `dispatch_on_*` 方法或 `server_bootstrap` 的桥接处）**必须**通过 `invoke_hook()` 调用，时间监控随之自动获得，无需再单独绑定 `HookTimer`。代码评审以此条款为准，禁止存在「模棱两可、暂不接入计时」的钩子派发点。该实现位于 `src/core/utils/hook_timer.hpp`。

**API 调用线程上下文**：所有框架对外 API（C++ 接口、C 函数表、脚本层 `galaxy.*` / `ctx.*`），仅允许在主线程上下文（全局 strand 或房间 strand）内调用，严禁在计算线程池、数据库线程、日志线程等非主线程中直接调用。异步任务完成后如需调用框架 API，必须通过 `post` 投递回对应 strand 后再执行。**日志 API 不受此约束，允许在任意线程中安全调用。**

**全局 strand 性能监控**：框架内置全局 strand 任务队列长度监控——使用 `std::atomic<size_t>` 计数器，在 `boost::asio::post` 时递增，任务执行完成后递减。定时器每 10 秒采样一次当前队列长度，当超过 `server.global_strand_warn_threshold`（默认 500）时打印 WARNING 日志（含当前队列长度和近 10 秒平均增长速率），便于运维及时发现全局 strand 瓶颈。

**HTTP 异步请求线程**：框架内置 HTTP 客户端（基于 Boost.Beast），运行业务逻辑通过 `httpRequest` API 发起异步 HTTP 请求（如对接第三方支付验证、外部 API 服务）。HTTP 请求在独立的 HTTP 线程池（由 `server.http_threads` 配置，默认 2）中执行，不阻塞主线程事件循环。请求完成后，回调函数通过 `boost::asio::post` 投递回调用方所在的 strand（全局 strand 或房间 strand）执行。若调用方生存期已结束（如房间已销毁），回调中 `weak_ptr` 校验失败，回调被安全丢弃。**可配置启用**：通过 `server.http_enabled`（默认 `false`）控制是否启动 HTTP 客户端。默认不启动：不构造 `HttpClient`、不启动 HTTP 线程池（节省 `http_threads` 个线程），`httpRequest` 调用同步在调用方 strand 内以 `error = "http_disabled"` 返回，使插件代码可区分「功能关闭」与「网络故障」。不对接任何第三方服务的游戏（如纯单机/局域网对战）保持默认即可零开销；需要对接时置为 `true`。禁用时 `server.http_threads` / `http_max_concurrent` / `http_max_response_size` 配置项被忽略且不做校验，允许配置中省略或置 0。

**HTTP/HTTPS 协议支持**：客户端同时支持明文 `http://` 与加密 `https://` 两种 URL scheme（对标 Nakama 运行时 `nk.HttpRequest` 默认即支持 HTTPS）。HTTPS 复用项目 OpenSSL 依赖，使用单一共享 `boost::asio::ssl::context`（TLS 1.2 client，禁用 SSLv2/SSLv3/TLSv1/TLSv1.1），由 HTTP 线程池所有连接共享（`ssl::context` 本身线程安全）。SNI（Server Name Indication）按 URL 主机名设置，保证虚拟主机 TLS 端点取到正确证书（RFC 6066）。证书校验默认开启（`server.http_https_verify_peer`，默认 `true`，加载系统默认 CA 路径，**并执行 TLS 主机名校验** `ssl::host_name_verification`——仅校验信任链不够，证书的 SAN/CN 还须与 URL 主机名匹配，否则握手失败，行为对齐 Go `net/http` 默认），可配置关闭**仅用于**开发期自签证书调试，生产环境禁止关闭。明文 HTTP 默认端口 80，HTTPS 默认端口 443，URL 中显式端口会被原样使用并校验落在 [1, 65535]。TLS 握手失败（含主机名不匹配）以 `error = "tls_handshake_failed: <详情>"` 返回；SNI 设置失败以 `error = "tls_sni_failed"` 返回。**并发串行化**：每个在途请求独占一个 strand，其所有异步处理器（resolve/connect/handshake/write/read 及连接与总超时两个定时器）均绑定到该 strand，故 HTTP 线程池虽为多线程（`http_threads` 默认 2），单个请求的处理器不会并发执行（标准 Beast 多线程客户端模式）。

**HTTP 超时与并发控制**：
- **连接超时**（`req.connectTimeoutMs`，默认 3000ms）：仅 TCP 连接建立阶段超时，超时后回调以 `error = "connect_timeout"` 返回。对 HTTPS，TLS 握手由总超时覆盖。
- **总超时**（`req.totalTimeoutMs`，默认 10000ms）：含连接和传输的完整请求超时（HTTPS 含 TLS 握手与传输），超时后底层 TCP 连接由 Beast 自动关闭，回调以 `error = "timeout"` 返回。
- **并发上限**：HTTP 线程池的最大并发请求数由 `server.http_max_concurrent` 配置（默认 100），超过时新请求立即在全局 strand 内以 `error = "too_many_requests"` 返回，不投递至 HTTP 线程池，防止线程池被耗尽。
- **响应体大小上限**：由 `server.http_max_response_size` 配置（默认 16 MB，最小 1），响应体超过该值即以 `error = "response_too_large"` 中止，防止恶意/异常服务端无界流式响应耗尽内存。
- **URL 端口校验**：URL 中的端口必须为纯数字且落在 [1, 65535]，否则以 `error = "invalid_url"` 立即返回。
- **钩子内禁止同步等待 HTTP 响应**，必须使用异步回调模式。

---

### 3.2 并发安全与隔离

- **房间隔离**：每个房间独立 `boost::asio::strand`，房间间无锁并发。参见 2.2 节房间 strand 独占约束。

- **全局状态保护**：所有全局数据（玩家在线表、房间表、匹配池、排行榜引擎、锦标赛引擎、通知系统等）读写必须投递到**全局主线程 strand** 内串行执行。

- **钩子执行上下文约定**：

| 钩子类型 | 执行上下文 | 线程安全保证 |
|----------|------------|--------------|
| 房间相关钩子（`onRoomCreated`、`onRoomDestroyed`、`onBeforePlayerEnterRoom`、`onPlayerEnterRoom`、`onBeforePlayerLeaveRoom`、`onPlayerLeaveRoom`、`onPlayerKicked`、`onRoomOwnerChanged`、`onPlayerReadyChanged`、`onGameStart`、`onGameEnd`、`onPlayerReconnected`） | 对应房间的 strand | 同房间串行执行 |
| `onBeforeRoomCreate`、全局钩子（`onMatchEnqueued`、`onMatchRequest`、`onMatchSuccess`、`onMatchCanceled`、`onCronJob`、`onChatMessage`、`onServerShutdown`、`onTournamentEnded`、`onLeaderboardReset`、`onMatchCriteriaExpand`、`onPurchaseItem`、`onCustomAuth`、`onDeviceAuth`、`onRpcRequest`、`onBeforeMessage`、`onAfterMessage`、`onVersionCheck` 等） | 全局主线程 strand | 串行执行 |
| 玩家连接钩子（`onPlayerRegistered`、`onPlayerLoaded`、`onPlayerDisconnected` **均恒在全局 strand**；`onPlayerDisconnected` 不存在"投递到房间 strand"的分支——房间 strand 上的同名内部函数不转发给宿主，详见 §6.2） | 全局 strand | 串行执行 |
| `onBeforeGameStart` 校验钩子 | 房间 strand | 同步执行，禁止耗时操作（>5ms） |
| `onRoomSignal` 房间信号钩子 | 对应房间 strand | 同房间串行执行 |
| `onTimer` 定时器回调 | 绑定房间时在房间 strand，全局定时器（roomId=-1）在全局 strand | 串行执行 |

- **异步回调生命周期安全**：所有跨线程投递的回调（计算线程池完成回调、数据库写入完成回调、定时器回调），进入业务逻辑前必须先执行 `lock()` 检查对象存活，对象已销毁则直接丢弃任务，不执行任何逻辑。**连接对象**遵循 Boost.Asio 标准模式，使用 `std::shared_ptr` + `std::enable_shared_from_this` 管理生命周期，异步完成 handler 捕获 `shared_ptr` 保持对象存活直至操作完成。**房间等业务对象**使用 `std::shared_ptr` 管理内存，但所有异步回调（strand 内的 post 任务、定时器回调）必须捕获 `std::weak_ptr`，回调执行时先 `lock()` 校验存活，不存活则直接返回。**房间销毁机制**：房间销毁时先 `cancel` 所有关联定时器，再将房间对象从全局房间表移除（释放全局引用），此时若 strand 中仍有待执行任务，这些任务持有的 `weak_ptr` 将 `lock()` 失败并安全跳过。房间对象的最终内存释放在最后一个 `shared_ptr` 引用归零时由析构函数自动完成，无需手动延迟销毁。

- **定时器生命周期与存活校验**：
  - 与房间绑定的定时器（`startTimer` 传入有效 `roomId`），在房间销毁时由框架自动 `cancel`，无需业务层手动清理。所有与房间绑定的定时器回调，进入业务逻辑前必须先校验房间对象是否存活，不存活则直接返回，禁止假设 cancel 后回调绝对不会触发。
  - 全局定时器（`roomId=-1`）与 Cron 任务需业务层自行管理生命周期，进程关闭时框架统一回收。

- **脚本线程安全约束**：
  - **LuaJIT（`logic.type = "lua"`）与 TypeScript（`"ts"`）**：**宿主尚未实现**。启动时打印 `logic type '<lua|ts>' host deferred; running with host=nullptr` 警告并继续运行（不装载任何脚本宿主，进程不终止）。与之相关的"强制 `worker_threads=1`"约束、以及"每个房间独立 Lua 协程（`lua_newthread`）"的调度设计，均待宿主实现后随之一并落地。
  - **TypeScript (QuickJS)**：多线程下为每条工作线程创建独立 `JsHost`，房间 strand 固定绑定线程。
  - **C++ 插件**：回调在房间 strand 内执行，保证串行。

- **脚本异常安全约束**：
  - **异常隔离**：所有脚本钩子、消息回调、定时器回调，框架必须包裹异常捕获（LuaJIT 使用 `pcall`，QuickJS 使用 JS_Call 异常捕获）。脚本执行出错时，框架记录 ERROR 级别日志（包含堆栈信息），绝不终止进程。
  - **错误降级**：若为玩家消息处理出错，框架向该客户端返回通用业务错误码，不主动断开连接；若为全局钩子/定时器出错，仅记录日志，不影响其他逻辑。

---

## 4. 网络协议、传输层与序列化

### 4.1 传输层协议支持与架构设计

框架同时支持 TCP 二进制帧协议与 WebSocket 协议，通过 `ConnectionBase` 抽象基类统一连接对象。上层会话管理、房间广播、消息路由仅持有 `std::shared_ptr<ConnectionBase>`，完全不感知传输协议。

**WebSocket 安全约束与处理策略**：
- **最大帧长**：由全局配置 `max_message_size` 限制（默认 1MB，WebSocket 可通过 `ws.max_frame_size` 单独覆盖）。
- **HTTP 升级请求头大小**：限制总头部大小为 8KB，超过返回 `431` 并断开。
- **帧类型限制**：仅接受二进制帧，收到文本帧直接断开并记录日志。
- **分片帧处理**：拒绝所有分片帧，收到首帧后立即断开连接。
- **客户端掩码**：严格遵循 RFC 6455，无掩码帧直接断开。
- **Origin 校验**：通过 `allowed_origins` 配置，格式为 JSON 字符串数组（如 `["https://example.com", "https://game.example.com"]`），仅精确匹配域名，不支持通配符。留空数组（`[]`）表示不校验 Origin。
- **升级路径与 HTTP 方法**：仅接受固定路径 `/ws` 的 **GET 请求**升级，非 GET 返回 `405 Method Not Allowed`。其他失败情况返回对应 HTTP 错误码（`404`/`403`/`400`/`431`）。
- **关闭帧原因长度**：最大 125 字节（RFC 6455 载荷上限，由 Beast 强制；源码注释与实测一致）。
- **服务端主动断开发送关闭帧**：当服务端主动断开已完成 WebSocket 升级的连接时，必须先发送 WebSocket close frame（RFC 6455 close handshake），再关闭底层 socket。为防止对端不响应导致挂起，框架设置硬超时（2 秒）；超时后强制关闭底层 socket，不无限等待 close handshake 完成。升级未完成（HTTP 阶段）的连接直接关闭 socket，不发送 close frame。
- **控制帧处理**：Ping/Pong/Close 在 IO 线程直接处理，不投递到业务 strand。

**连接对象生命周期与线程归属**：所有连接对象（TCP/WebSocket）的创建、读写、销毁，必须在对应 IO 线程的 strand 内串行执行，禁止跨线程直接操作连接句柄与 socket 对象。连接销毁必须严格遵循「关闭 socket → 取消所有挂起的异步操作 → 解除会话绑定 → 释放对象内存」的顺序，严禁未清理异步任务直接析构。连接断开后的所有善后逻辑（退出房间、保存数据、失效令牌），必须投递到业务 strand 执行，不得在 IO 线程执行业务逻辑。

### 4.2 消息帧格式与传输约束

```
[ 4 bytes 负载总长度 (Big-Endian) ]  // 不含本4字节，= 2 + 1 + 1 + N
[ 2 bytes 消息ID ]
[ 1 byte  标志位 ] // bit0: gzip压缩
[ 1 byte  序列化类型 ] // 0=Protobuf, 1=FlatBuffers, 2=JSON
[ N bytes 负载 ]
```

**帧长度定义**：4 字节长度字段的值表示其后所有数据的字节数（消息ID + 标志位 + 序列化类型 + 负载），不包含 4 字节长度字段自身。因此单帧总字节数 = 4 + 长度字段值。长度字段值最小为 4（仅帧头无负载），最大为 `max_message_size`。

**网络帧解析安全边界**：严格按 4 字节大端长度前缀做帧拆分，禁止使用分隔符、换行符等方式解析；必须完整接收一帧后再投递业务处理，禁止分片解析业务数据。每帧解析前必须做长度合法性校验：负载总长度必须 ≥ 4 字节（帧头长度）且 ≤ 配置的 `max_message_size`，长度非法立即断开连接，不返回错误码。帧解析仅在 IO 线程执行，解析完成的完整消息再投递到对应业务 strand；解析阶段禁止执行任何业务逻辑、钩子调用或脚本代码。

- **最大消息限制**：`max_message_size`（默认 1MB）对 TCP 和 WebSocket 均生效。
- **零拷贝广播**：TCP 直接发送；WebSocket 通过 scatter/gather 构造帧头引用原缓冲区。TLS 下合并加密，额外拷贝仅帧头。
- **零拷贝广播缓冲区生命周期**：所有广播类 API 传入的二进制数据，调用返回后业务层不得再修改缓冲区内容。框架内部通过引用计数共享缓冲区，发送完成前由框架持有其生命周期。

**重连消息机制**：框架不缓存玩家断线期间的任何广播消息。重连成功后，由游戏逻辑在 `onPlayerReconnected` 钩子中向客户端发送全量状态快照，完成客户端状态同步。框架仅保证重连后新消息的正常路由，不承担断线期间的消息补发责任。

### 4.3 序列化方案

- 框架核心使用 Protobuf，维护消息工厂。帧头预留序列化类型扩展字段。
- **游戏逻辑层消息路径（raw-bytes）**：消息 ID 落在 `0x1000-0xFFFF` 区间的游戏逻辑消息，框架**不强制**走 Protobuf 校验路径，而是以原始字节 + 消息 ID 直接投递给业务注册的 handler。游戏逻辑可通过 `decodeMessage` / `encodeMessage` 辅助函数按需解码/编码 Protobuf 对象；是否解码、如何校验由游戏逻辑自行决定。框架内置消息（`0x0000-0x0FFF`）与显式注册到框架消息工厂的 Protobuf 消息，必须走框架的格式合法性校验路径（见下条）。
- **反序列化对象生命周期**：`decodeMessage` 返回的消息对象仅在本层消息处理回调的调用期间有效，插件/脚本不得缓存指针、延长生命周期。回调返回后框架立即释放消息对象。C 插件通过 `destroy_decoded_message` 主动释放，但框架允许在回调返回时自动兜底释放未显式销毁的对象。
- Lua/TS 绑定 `galaxy.decode` / `galaxy.encode`。
- 透明压缩：**压缩阈值为固定常量 `kCompressionThreshold = 256` 字节**（`net/compression.hpp`），判据为 **`payload_len >= 256`**（即"达到或超过 256 字节才尝试压缩"，等于 256 时压缩）。压缩后若**不小于**原始负载，则丢弃压缩结果、回落为不压缩并清除帧头 gzip 标志位（此回落对收发双方透明）。发送端统一入口为 `build_frame_auto_compress`，所有框架发送路径均经过它。**解压炸弹防护**：接收端解压时把输出上限限制为 `max_message_size`（`decompress_frame_in_place(frame, max_payload_size)`），防止极小压缩输入膨胀成超大载荷。**解压失败处理**：接收端透明解压失败视为非法消息，记录警告日志、断开连接且不投递业务回调（与帧长度非法处理一致，参见 §4.2 网络帧解析安全边界）。客户端自行实现收发时，**必须与上述阈值与判据逐字节对齐**（含"压缩后不更小则不压缩"的回落规则），否则会出现单向可通、双向不通的问题。
- **Protobuf 消息解析校验**：所有框架内置（`0x0000-0x0FFF`）与显式注册到框架消息工厂的 Protobuf 消息，接收后必须先做格式合法性校验，解析失败直接丢弃并记录警告日志，不投递业务回调，避免非法消息触发业务层异常。游戏逻辑自定义消息（`0x1000-0xFFFF`）的解析校验由游戏逻辑自行负责（见 raw-bytes 路径）。

### 4.4 端口与 TLS

- TCP 与 WebSocket 各自监听独立端口，均可独立配置启用/禁用和 TLS 证书。相同证书共用 `boost::asio::ssl::context`。

### 4.5 心跳与连接检测

- 连接建立后 `handshake_timeout_sec`（默认 10 秒）内未完成握手则断开。
- **活跃判定**：`last_active_time` **仅在完整接收并成功解析一条合法应用层消息时更新**。此处"合法应用层消息"包括心跳包（`0x0001`）、版本校验（`0x0002`）、框架业务消息（`0x0010-0x0FFF`）及游戏逻辑消息（`0x1000-0xFFFF`）。非法、不完整或解析失败的消息不更新 `last_active_time`，防止恶意客户端通过发送垃圾数据保活。应用层心跳包（`0x0001`）用于空闲保活——客户端在空闲期间通过发送心跳重置 `last_active_time`，避免被心跳超时机制断开。
- **心跳与版本校验的顺序**：应用层心跳包（`0x0001`）**允许在 `VersionCheck`（`0x0002`）之前发送**。客户端可在连接建立后立即发送心跳，无需等待版本校验完成。框架会正常响应心跳，不会因未完成版本校验而拒绝或断开发送心跳的连接。Phase 1（握手前）阶段仅受 `handshake_timeout_sec` 约束，不受心跳空闲超时约束。
- **Phase 2（版本校验后、登录前）的消息白名单**：仅允许心跳（`0x0001`）与账号范围 `0x0010-0x001F`（`session.cpp:132-146`）；其余消息一律按协议违规断开。此限制源码已实现，文档此前未提及。
- WebSocket Ping/Pong 仅作网络层保活辅助（不更新 `last_active_time`），服务端不主动发 Ping。
- **服务端对心跳包（0x0001）不回任何响应**：源码注释明确 "Heartbeat: keepalive only, no response"。客户端**不得**期待心跳应答，也**不得**用"心跳是否收到回包"判定链路健康——判活只能靠 TCP/WS 层可写性与"距上次收到服务端推送的时间"。
- **`heartbeat_interval_sec`（默认 5 秒）未被用于任何定时发送**，但**用作超时扫描定时器的间隔**（`session_manager.cpp:252-254`：`scan_timer_.expires_after(seconds(heartbeat_interval_sec_))`），另参与 `heartbeat_timeout_sec >= heartbeat_interval_sec >= 1` 的配置合法性校验。因此**客户端心跳间隔不必对齐该值**，取 30 秒等更长的间隔同样可行（只要显著小于 `heartbeat_timeout_sec`）；缩小该值会让扫描更频繁、判定更及时，代价是定时器开销。
- **`VersionCheckResponse` 的 proto 只有 `success` / `error_code` / `message` 三个字段，不含 `heartbeat_timeout_sec`** 等超时参数——客户端**无法**从 0x0002 响应中读取服务端超时配置，只能通过客户端自带配置文件约定，或由业务层在登录后用自定义消息主动下发。
- 全局定时器按 `heartbeat_interval_sec` 间隔扫描超时连接并触发离线处理。`heartbeat_timeout_sec` 必须 ≥ `handshake_timeout_sec`，确保 Phase 1 客户端不会被心跳空闲计时器提前断开。

### 4.6 消息 ID 划分与错误码分区

- `0x0000-0x000F`：框架保留（`0x0001` 心跳，`0x0002` 版本校验，`0x0004` 主动登出，`0x0005-0x000F` 后续扩展）。
- `0x0010-0x0FFF`：框架公共业务（`0x0010` 登录，`0x0011` 注册，`0x0012` 重连，`0x0013` 刷新令牌，`0x0014` 设备认证，`0x0015` 自定义认证，`0x0016` 改密码，`0x0F00` RPC 请求统一入口——业务 RPC 通过 payload 内 `rpcId` 字符串路由，不占用额外消息 ID，其余用于房间（`0x0020-0x002F`）、聊天（`0x0040-0x004F`）、匹配（`0x0060-0x006F`）、通知（`0x0080-0x008F`）、锦标赛（`0x00A0-0x00AF`）等）。
- `0x1000-0xFFFF`：游戏逻辑自定义。
- **⚠️【wire 路由现状】框架 `dispatch_business_message` 当前只把以下 5 段消息 ID 路由到具体实现**：`0x0004` 登出、`0x0010–0x0016` 账号、`0x0020–0x002B` 房间、`0x0040–0x0046` 聊天、`0x0060–0x0063` 匹配、`0x0F00` RPC。其余框架区段 ID（含**通知 `0x0080–0x0085`** 与**锦标赛 `0x00A0–0x00AB`**）一律进入 `not yet routed` 分支——记录 WARNING 日志后丢弃，且不刷新 `last_active_time`。通知引擎与锦标赛引擎的**服务端 API 与钩子均已就绪，仅缺 wire 层的客户端请求接线**。业务层若要让客户端访问这两类能力，须自行用游戏逻辑消息（`0x1000+`）封装转发，不得依赖框架内置消息 ID。
- **协议管理强制约定**：
  - 框架内置消息（`0x0000-0x0FFF`）的 proto 定义为框架核心资产，业务层禁止修改字段编号、修改字段类型或删除字段，新增框架消息必须同步更新本方案。
  - 业务自定义消息（`0x1000-0xFFFF`）的 ID 由业务层自行分配，但同一 ID 禁止对应多种协议，已上线消息的字段编号禁止变更，保证前后向兼容。

**错误码分区约定**：框架协议响应错误码严格按区间分配，开发时不得随意定义：
- `0`：成功
- `1-999`：框架公共错误码（如 `3` 消息被 Before 钩子拦截，`4` 版本校验拒绝）
- `1000-1999`：账号系统错误码
- `2000-2999`：房间系统错误码
- `3000-3999`：匹配系统错误码
- `4000-4999`：货币/钱包错误码（`4001` 余额不足，`4002` 预留，`4003` 钩子拒绝购买）
- `5000-5999`：存储引擎错误码（`5001` 预留，`5002` 版本冲突）
- `6000-9999`：框架预留（`6000-6099` 聊天系统：`6001` 消息过长、`6002` 冷却中、`6003` 频道不存在、`6004` 私聊频道上限达；`6100-6199` 锦标赛系统：`6101` 锦标赛不存在、`6102` 锦标赛非 ACTIVE、`6103` 锦标赛已满、`6104` 提交次数上限达、`6105` 未加入锦标赛即提交；其余预留）
- `10000+`：游戏逻辑自定义错误码

### 4.7 客户端版本校验（完全用户定制钩子）

- 连接建立后首条消息必须为 `VersionCheck`（`0x0002`）**——心跳包（`0x0001`）除外，它可在版本校验之前发送（见 §4.5）**，消息 payload 为 Protobuf 结构 `VersionCheckRequest { string client_version = 1; }`。框架从握手连接构建 `RuntimeContext`（`playerId=0`、`sessionId=0`、`clientIp`/`clientPort` 为连接对端、`executionMode="version_check"`、`roomId=0`、`serverTime`/`serverVersion` 由框架填充，参见 §6.5）并在全局 strand 上调用 `onVersionCheck(ctx, clientVersion)` 钩子，返回 `true` 则握手通过，返回 `false` 则框架返回错误码 `4 VersionRejected` 并断开连接（连接相位置为 `kVersionRejected`）。

- **⚠️ 宿主不存在时版本校验被整体跳过**：源码 `server_bootstrap.cpp` 的接线为 `if (host_ptr) return host_ptr->onVersionCheck(...); return true;`——即 `host == nullptr`（`logic.type` 非 `"cpp"`，见 §9 逻辑产物加载）时**所有版本一律放行**。因此"未实现钩子则拒绝所有连接"的说法不准确：C++ 宿主下 `onVersionCheck` 是 `[mandatory]` 钩子，`validate_mandatory_hooks` 会在加载期拒绝未填充该钩子的插件，根本走不到运行期；而真正会导致"版本校验形同虚设"的是宿主为 `nullptr`（即 `logic.type` 拼写错误），此时连接虽能通过版本校验，但全部业务钩子退化为 no-op。

---

## 5. 玩家生命周期、持久化与存储引擎

### 5.1 玩家资料与数据管理

- 所有玩家数据由用户自行序列化存入 `extra_data BLOB` 字段。框架负责存取与持久化调度，通过 `onPlayerLoaded` / `onPlayerSave` 钩子与游戏逻辑交互。
- 在线玩家维护于 `OnlinePlayerData`。登录时同步加载 `player` 记录（含 `extra_data`、`display_name`、`avatar_url`、`language`、`metadata`、`wallet`，通过 `db_io` 阻塞读取，遵循 §5.2 数据库读 API 同步阻塞约定），通过 `onPlayerLoaded` 钩子初始化。

**不透明数据边界**：所有用户自定义二进制字段（`extra_data`、房间 `metadata`、匹配 `user_match_data`、对局 `resultData`、排行榜 `metadata`、存储对象 `value` 等）均为不透明字节流，框架仅负责存储与透传，绝不解析或依赖其内部格式。

**`onPlayerSave` 幂等性**：用户实现的 `onPlayerSave` 钩子必须为纯函数、具备幂等性：仅读取当前玩家内存状态并序列化返回，不得修改任何内存数据、不得产生任何副作用。框架可能在脏队列同步、离线保存、批量保存等多个场景重复调用此钩子，多次调用不得影响业务逻辑状态。

**脏队列与 markDirty 线程约束**：`markDirty` 仅允许在主线程上下文（全局 strand 或房间 strand）内调用，与其他框架 API 遵守相同的线程约束。脏队列的新增、移除、遍历操作，必须全部在主线程 strand 内串行执行，禁止跨线程操作脏队列。玩家离线时必须立即从脏队列中移除，离线玩家的数据保存由离线流程独立负责，避免重复保存。

### 5.2 持久化策略

- **即时保存**：`savePlayerData` 立即触发 `onPlayerSave` 并作为独立事务同步投递至 `db_io` 写入，**队列未满时（投递结果为 `Accepted`）调用后返回**；队列满时阻塞等待（超时 500ms，见下方队列满处理策略）。**`savePlayerData` 仅在投递成功（`Accepted`）时清除该玩家的脏标记**，避免后续脏队列批量同步重复写入同一玩家的数据；**投递超时（`Timeout`）时脏标记保留**，记 ERROR 日志并由后续脏队列同步周期重试兜底。若该玩家数据在 `savePlayerData` 之后再次变更，业务层需重新调用 `markDirty`。
- **脏队列与批量同步**：定期执行两步流程——
  1. **在主线程 strand 内**遍历脏队列，**先校验玩家是否仍在线**；若已离线则跳过并移出脏队列（由离线流程独立保存），在线则调用 `onPlayerSave` 收集数据。**同一玩家在单次同步周期内仅调用一次 `onPlayerSave`**。
  2. 将收集完成的批量数据投递至 `db_io`，在单个数据库事务中执行所有 UPDATE。
- **持久化 API 异步非阻塞**：所有持久化写入类 API（`savePlayerData`、`batchSavePlayers`）均为异步非阻塞调用，队列未满时调用后立即返回，不等待数据库写入完成。**队列满时 `savePlayerData` 阻塞等待（超时 500ms），详见下方队列满处理策略。** 严禁在任何钩子、消息回调中以同步等待的方式等待持久化写入结果，禁止阻塞主线程事件循环。持久化写入失败时，框架仅记录 ERROR 级别日志，不向业务层抛出异常；业务层无需也无法感知单次写入结果，数据一致性由框架的批量重试与崩溃恢复机制兜底。**唯一例外：`shutdown` 标准关闭流程中，玩家数据保存必须同步等待 `db_io` 完成后方可继续后续步骤，确保进程退出前数据完整落盘。**
- **数据库读 API 同步阻塞约定**：读 API 的阻塞**有超时预算**——`save_block_timeout_ms * 4`（默认 2000ms），超时视为失败并记 `sync read timed out waiting for db_io` ERROR 日志（源码 `db_io_thread.hpp:176-183`）；正常 WAL 读为微秒至毫秒级，不会触及。所有需读取数据库的 API（`readStorageObject`、`readStorageObjects`、`listStorageObjects`、`getWalletLedger`、`getNotifications`、`getChannelHistory`、`exportAccount`）均为同步调用，内部将读任务投递至 `db_io` 线程并阻塞调用方 strand 直至结果返回。此同步阻塞仅针对读操作（SQLite WAL 模式下读操作为微秒至毫秒级，不涉及 fsync），不受上述"禁止阻塞"约束。**此类 API 仅允许在全局 strand 内调用，严禁在房间 strand 内调用**，避免阻塞房间事件循环影响同房间其他玩家。由于 `db_io` 严格 FIFO，先投递的写任务总在后投递的读任务前执行，天然保证同一调用方的读后写一致性。
- **关键持久化防抖**：`markDirty` 将玩家标记为脏并加入脏队列，同一玩家多次 `markDirty` 仅入队一次。`critical_debounce_ms`（默认 100ms）为脏队列批量同步的防抖窗口（**取 0 时按 1ms 处理；取负值时不再 arm 防抖定时器，仅由兜底同步周期驱动**，`account_engine.cpp:524-528`）：当玩家被 `markDirty` 后，框架在 `critical_debounce_ms` 时间内合并同批次其他玩家的脏标记，超时后统一触发一次批量同步，避免高频 `markDirty` 导致的频繁数据库写入。
- **批量保存**：`batchSavePlayers` 遵循同样两步流程。
- **离线保存**：主动登出（`0x0004`）、被踢、房间解散前自动调用 `onPlayerSave` 并投递至 `db_io` 保存。被顶替（单端登录）视为被动断线，走掉线保留流程而非立即保存。
- **掉线保留**：网络断线、心跳超时、被顶替等被动断线场景，**匹配中或对局中**（`in_match`）的玩家保留内存对象、跳过保存，继续受批量同步保护（脏标记保留），重连时复用该内存对象；其余玩家按正常离线流程保存。**该 `in_match` 状态在 `complete_login` 之前一次性捕获**，确保跳过保存与跳过重载两个判定使用同一份快照（`account_engine.cpp:676-683,715-727`）。
- **崩溃恢复**：重启后玩家重新登录，从数据库恢复。

**数据库线程队列与执行顺序**：数据库线程任务队列最大长度由 `database.max_queue_size` 控制（默认 1000）。当队列满时，新投递的持久化任务分四类处理：
- **脏队列批量同步**：若队列满时无法投递，当前同步周期跳过投递，保留脏队列数据在下一周期重试，不丢弃数据、不阻塞主线程。
- **即时保存（`savePlayerData`）**：调用方阻塞等待，直到队列有空位或超时（等待超时由 `database.save_block_timeout_ms` 控制，默认 500ms）。超时后记录 ERROR 日志，该次保存失败，数据由后续脏队列同步周期兜底。
- **持久化通知写入**：队列满时直接丢弃该通知的持久化任务并记录 ERROR 日志，实时推送不受影响。不阻塞主线程、不重试。
- **钱包账本写入**：队列满时直接丢弃该条账本记录并记录 ERROR 日志（含玩家 ID、货币类型、金额、元数据），不阻塞主线程、不重试。账本丢失不影响实际货币余额（货币变动已在内存中完成并标记脏数据），仅影响审计追溯。业务层可通过定期对账（如对比 `wallet` 字段与 `wallet_ledger` 汇总）发现异常。
所有投递到 `db_io` 的任务严格按投递先后顺序执行。

**数据库错误降级处理**：`db_io` 线程单次 SQL 执行失败时，记录 ERROR 级别日志，不重试该单次任务，避免错误数据反复执行。若数据库出现致命错误（连接失效、文件损坏、磁盘不可写），框架立即触发紧急关闭流程：停止接收新写入请求、按标准 shutdown 流程保存可落盘数据、记录 FATAL 日志后退出，禁止静默带病运行。

### 5.3 存储引擎（框架提供结构化键值存储，用户负责数据模型）

框架提供内置的结构化存储引擎，使用 `storage_objects` 数据库表，支持按集合、键、所有者组织数据，并提供权限控制。适用于游戏存档、卡牌收藏、装备数据等非玩家核心数据的持久化。

- **数据模型**：
  - **集合（collection）**：一组相关对象的逻辑分组，如 `saves`、`cards`、`equipment`。
  - **对象（object）**：集合中的一条记录，由 `key` 唯一标识，包含 `value`（二进制块，最大 1MB）、`ownerId`（所有者 playerId）、`permission`（权限）、`version`（版本号，用于乐观并发控制）、`createdAt`、`updatedAt`。**`collection` 名称上限 64 字节、`key` 上限 256 字节**，超限写入被拒绝并记 WARNING（`storage_engine.hpp:70-71`）。
  - 每个集合内 `(ownerId, key)` 组合唯一。
  - **乐观并发控制**：写操作时若提供 `expected_version` 参数，框架会校验当前数据库版本是否匹配，不匹配则返回 `5002` 版本冲突错误，由调用方决定如何处理冲突。若不提供参数则直接覆盖，无校验。版本号每次写入自动递增。

- **权限模型**：
  - `0 = OWNER_READ`：仅所有者可读。
  - `1 = OWNER_WRITE`：所有者可读写。
  - `2 = PUBLIC_READ`：所有者可读写，其他玩家可读。
  - `3 = PUBLIC_WRITE`：任何玩家可读写（谨慎使用）。

- **API 列表**：
  - `writeStorageObject(collection, key, value, permission, expectedVersion = -1)`：写入或覆盖对象。新建对象时 **ownerId 自动设为调用者 `currentCallerPlayerId()`**；更新既有对象时分两步定位目标：先查调用者自己名下的 `(collection, caller, key)`，未命中再查同一 `(collection, key)` 下 `permission = 3`（PUBLIC_WRITE）的他人对象——恰好唯一时原地更新该对象并保持其 ownerId 不变，且非所有者更新时强制保持 `permission = 3`（忽略入参，防止单方面收窄共享对象权限）；命中 0 条则新建调用者自己的对象；命中多于一条视为歧义，记 WARNING 并返回 `false`。`expectedVersion` 为 `-1` 时跳过版本校验直接覆盖；`≥0` 时校验目标对象当前版本号，不匹配返回 `false`（错误码 `5002`），写入成功返回 `true`。
    - **⚠️【调用者上下文约束】**（与 §2.2 `kickPlayerFromRoom` 同源）：owner 取自 `currentCallerPlayerId()`，其身份由 `dispatch_business_message` 入口的 RAII `CallerStrandScope` 在本次派发期间设置、返回即恢复为 0（不跨消息残留）；且**当 `playerId == 0` 时框架直接拒绝写入并打 WARNING 日志**（"no caller context (playerId=0); rejected"）。因此该 API **只能在"玩家本人消息 handler（全局 strand）"内调用**；在定时器回调、房间钩子、cron、关停序列等系统上下文（`playerId == 0`）中调用会被拒绝并记 WARNING，不会写到残留的其他 owner 名下。需要"以指定 owner 写入"的场景，业务层应改用自有持久化（插件数据文件 / 玩家 `extra_data`）。
  - `readStorageObject(collection, ownerId, key)`：读取指定对象，框架校验权限（PUBLIC_READ 及以上或所有者）。返回 `bool`：`true` 表示成功（`outValue` 有效），`false` 表示对象不存在或权限不足。**无调用者上下文限制**（靠显式 `ownerId` 定位），可在任意全局 strand 上下文调用。
  - `readStorageObjects(collection, ownerId, keys)`：批量读取同一所有者的多个对象。
  - `listStorageObjects(collection, ownerId, limit, cursor)`：分页列出指定所有者在集合中的对象。**`limit` 强制上限为 100**，超出则截断为 100 并记录 WARNING 日志。`cursor` 为上一页最后一条对象的 `id`（首次传 `0`）；返回条数小于 `limit` 表示已到末尾。
  - `deleteStorageObject(collection, key)`：删除对象，仅所有者可操作（SQL 的 `WHERE` 含 `owner_id = caller`，非所有者删除时 0 行受影响并记 WARNING）。**同样有调用者上下文约束**：`playerId == 0` 时直接 no-op 并记 WARNING。
  - `deleteStorageObjects(collection, keys)`：批量删除。
  - 所有存储 API 需在全局 strand 内调用。**写入与读取均为同步阻塞**：`writeStorageObject` 通过 `db_io.post_sync_write` 在 `db_io` 线程执行并**阻塞调用方 strand 直至返回结果**（必须同步才能返回 bool 结果）；读取通过 `post_read` 同样阻塞。二者超时预算均为 `save_block_timeout_ms * 4`（默认 2000ms），超时返回失败并记 ERROR 日志。

- **框架不负责**：数据模型设计（集合和键的命名规则）、数据版本兼容性、跨集合的事务、JSONB 搜索。存储引擎提供的仅是安全的键值存取，业务层自行设计数据模型和迁移策略。
- **数据归属边界**：排行榜与锦标赛数据由各自引擎专管（内存数据结构 + 快照文件），**禁止业务层通过存储引擎直接操作排行榜或锦标赛相关数据**。所有分数更新必须通过排行榜/锦标赛 API 完成。存储引擎仅用于玩家自定义数据（如卡牌收藏、装备、游戏进度存档等），与排行榜/锦标赛数据互不交叉。

**数据库表结构**：
```sql
CREATE TABLE storage_objects (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    collection TEXT NOT NULL,
    key TEXT NOT NULL,
    owner_id INTEGER NOT NULL,
    value BLOB,
    permission INTEGER DEFAULT 1,
    version INTEGER DEFAULT 0,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL,
    UNIQUE(collection, owner_id, key)
);
CREATE INDEX idx_storage_collection_owner ON storage_objects(collection, owner_id);
```

**钱包账本表结构**：
```sql
CREATE TABLE wallet_ledger (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    player_id INTEGER NOT NULL,
    currency TEXT NOT NULL,
    amount INTEGER NOT NULL,
    metadata TEXT DEFAULT '{}',
    timestamp INTEGER NOT NULL
);
CREATE INDEX idx_wallet_ledger_player ON wallet_ledger(player_id, timestamp);
```

---

## 6. 游戏逻辑宿主抽象与对外接口

### 6.1 框架服务接口（IGalaxyService）

框架将以下能力提供给游戏逻辑：

**void API 行为约定**：所有返回类型为 `void` 的 API（如 `sendMessage`、`broadcastRoom`、`endGame`、`kickPlayerFromRoom`、`dismissRoom`、`lockRoom`、`joinChannel`、`joinTournament`、`submitTournamentScore`、`deleteStorageObject`、`markDirty` 等），当目标对象不存在、参数非法或前置条件不满足时，框架**静默忽略并记录 WARNING 日志**，不抛出异常、不断开连接、不返回错误码。需要明确成功/失败语义的操作均已设计为非 void 返回值（如 `bool`、`int` 错误码）。业务层如需确认操作生效，应在调用后通过对应的查询 API 验证（如 `getTournamentInfo`、`getRoomPlayerCount`）。

```cpp
class IGalaxyService {
public:
    // 基础通信（sendMessage/broadcastGlobal 仅允许在全局 strand 调用；broadcastRoom 可在全局 strand 或对应房间 strand 调用）
    virtual void sendMessage(int playerId, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastRoom(int roomId, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastRoom(int roomId, int excludePlayerId, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastRoom(int roomId, const std::vector<int>& playerIds, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastGlobal(const std::vector<uint8_t>& data) = 0;
    // 定时器（startTimer 传入有效 roomId 时在对应房间 strand 调用，roomId=-1 时在全局 strand 调用；scheduleCronJob/cancelCronJob 仅允许在全局 strand 调用）
    virtual uint64_t startTimer(int roomId, int ms, bool repeat) = 0; // 返回 timerId，0 表示创建失败（定时器总数超限或 roomId 无效）
    virtual void cancelTimer(uint64_t timerId) = 0; // 必须在定时器所属 strand 内调用；timerId 无效时静默忽略
    virtual uint64_t scheduleCronJob(const std::string& cronExpr) = 0; // 返回 jobId，0 表示 cron 表达式非法或定时器总数超限
    virtual void cancelCronJob(uint64_t jobId) = 0; // jobId 无效时静默忽略
    // 房间控制（endGame/kickPlayerFromRoom/dismissRoom/lockRoom/unlockRoom/setRoomMetadata/setRoomLabel 可在全局 strand 或对应房间 strand 调用；disconnectPlayer 仅允许在全局 strand 调用）
    virtual void endGame(int roomId, const std::vector<uint8_t>& resultData) = 0;
    virtual int startGame(int playerId) = 0; // 房主发起开局（§2.2：PREPARING -> PLAYING，房间满员且全员准备）。返回错误码：0 成功，2006 不在房间，2007 非房主，2009 游戏进行中，2015 未准备。可在全局 strand 或对应房间 strand 调用
    virtual void kickPlayerFromRoom(int roomId, int playerId, int reason) = 0;
    virtual void dismissRoom(int roomId, int reason) = 0; // reason 仅用于服务层审计日志（RoomEngine::dismiss_room 与 onRoomDestroyed 钩子均不接收 reason，仅接收 roomId）
    virtual void lockRoom(int roomId) = 0;
    virtual void unlockRoom(int roomId) = 0;
    virtual void setRoomMetadata(int roomId, const std::vector<uint8_t>& metadata) = 0;
    virtual void setRoomLabel(int roomId, const std::string& label) = 0;
    virtual bool isPlayerConnectedInRoom(int roomId, int playerId) = 0; // 返回 false 表示房间不存在或玩家不在该房间
    virtual void disconnectPlayer(int playerId) = 0;
    // 匹配控制（仅允许在全局 strand 调用）
    virtual void cancelMatch(int playerId) = 0;
    virtual int getMatchQueueSize() = 0;
    // ---------- 排行榜引擎 API（均仅允许在全局 strand 调用） ----------
    virtual void createLeaderboard(const std::string& name, int maxSize, const std::string& sortOrder = "desc", const std::string& resetSchedule = "") = 0;
    virtual void deleteLeaderboard(const std::string& name) = 0;
    virtual void incrementScore(const std::string& name, int playerId, int64_t delta, const std::vector<uint8_t>& metadata = {}) = 0;
    virtual void updateScore(const std::string& name, int playerId, int64_t score, const std::vector<uint8_t>& metadata = {}) = 0;
    virtual bool getScore(const std::string& name, int playerId, int64_t& outScore) = 0;
    virtual int  getRank(const std::string& name, int playerId) = 0;
    virtual std::vector<std::pair<int, int64_t>> getTopPlayers(const std::string& name, int count) = 0;
    virtual std::vector<std::pair<int, int64_t>> getSurroundingPlayers(const std::string& name, int playerId, int count) = 0;
    virtual std::vector<std::pair<int, int64_t>> getLeaderboardPage(const std::string& name, int offset, int count) = 0;
    virtual std::vector<int64_t> getScoresBatch(const std::string& name, const std::vector<int>& playerIds) = 0;
    virtual std::vector<int> getRanksBatch(const std::string& name, const std::vector<int>& playerIds) = 0;
    virtual int  getLeaderboardSize(const std::string& name) = 0; // 返回 -1 表示榜单不存在
    virtual std::vector<std::string> listLeaderboards() = 0;
    virtual void removePlayerFromLeaderboard(const std::string& name, int playerId) = 0;
    virtual void clearLeaderboard(const std::string& name) = 0;
    virtual void saveLeaderboardSnapshot() = 0;
    // 房间信息查询（均可在全局 strand 或对应房间 strand 内调用；在全局 strand 调用时返回一致性快照）
    virtual std::vector<int> getRoomPlayers(int roomId) = 0; // 房间不存在返回空 vector
    virtual int getRoomOwner(int roomId) = 0; // 返回 -1 表示房间不存在
    virtual int getRoomPlayerCount(int roomId) = 0; // 返回 0 表示房间不存在或无人
    virtual std::vector<uint8_t> getRoomMetadata(int roomId) = 0; // 房间不存在返回空 vector
    virtual std::string getRoomLabel(int roomId) = 0; // 房间不存在返回空字符串
    virtual std::vector<RoomSummary> getRoomList(const std::string& label, int minSize, int maxSize, int limit) = 0; // 仅允许在全局 strand 调用
    // 玩家信息查询（仅允许在全局 strand 调用）
    virtual int getPlayerRoomId(int playerId) = 0; // 返回 -1 表示未在房间
    virtual std::string getPlayerIp(int playerId) = 0;
    virtual bool isPlayerOnline(int playerId) = 0;
    virtual int64_t getServerTime() = 0; // 毫秒级系统时钟时间戳，用于展示与日志，禁止用于定时器/超时逻辑（应使用 startTimer）
    // 序列化（纯函数，可在任意 strand 调用）
    virtual std::shared_ptr<google::protobuf::MessageLite> decodeMessage(int msgId, const std::string& protoName, const std::vector<uint8_t>& data) = 0;
    virtual std::vector<uint8_t> encodeMessage(const std::string& protoName, const google::protobuf::MessageLite& msg) = 0;
    // 玩家数据管理（均可在全局 strand 或房间 strand 调用）
    virtual void markDirty(int playerId) = 0;
    virtual void savePlayerData(int playerId) = 0;
    virtual void batchSavePlayers(const std::vector<int>& playerIds) = 0;
    // 玩家资料（仅允许在全局 strand 调用；在线玩家从内存读取，离线玩家同步读取数据库）
    virtual void updateProfile(int playerId, const std::string& displayName, const std::string& avatarUrl, const std::string& language, const std::string& metadata = "") = 0;
    virtual PlayerProfile getPlayerProfile(int playerId) = 0;
    // 货币钱包（仅允许在全局 strand 调用；在线玩家从内存读取，离线玩家同步读取数据库）
    virtual std::string getWallet(int playerId) = 0;
    virtual bool updateWallet(int playerId, const std::string& currency, int64_t amount, const std::string& op) = 0; // 返回 false 表示余额不足（错误码 4001）或参数非法，true 表示成功
    virtual bool batchUpdateWallet(const std::vector<int>& playerIds, const std::string& currency, int64_t amount, const std::string& op) = 0; // 全部成功返回 true，任一玩家余额不足则整批失败返回 false（已扣减的自动回滚）
    virtual int purchaseItem(int playerId, const std::string& itemId, int64_t price, const std::string& currency, int64_t expectedVersion = -1) = 0; // 返回错误码：0 成功，4001 余额不足，5002 版本冲突，4003 钩子拒绝
    // 会话管理（仅允许在全局 strand 调用）
    virtual std::vector<SessionInfo> getActiveSessions(int playerId) = 0;
    virtual bool revokeSession(int playerId, const std::string& tokenHash) = 0; // 返回 false 表示会话不存在
    // 通知系统（sendNotification* 可在全局 strand 或房间 strand 调用；getNotifications/markNotificationsRead/deleteNotifications 仅允许在全局 strand 调用）
    virtual void sendNotification(int playerId, int code, const std::string& content, bool persistent) = 0;
    virtual void sendNotificationBatch(const std::vector<int>& playerIds, int code, const std::string& content, bool persistent) = 0;
    virtual std::vector<Notification> getNotifications(int playerId, int64_t cursor, int limit) = 0;
    virtual void markNotificationsRead(int playerId, const std::vector<int64_t>& notificationIds) = 0;
    virtual void deleteNotifications(int playerId, int64_t beforeTime) = 0;
    // 聊天频道（joinChannel/leaveChannel/sendChannelMessage 可在全局 strand 或房间 strand 调用；getChannelHistory 仅允许在全局 strand 调用）
    virtual void joinChannel(const std::string& channelId) = 0;
    virtual void leaveChannel(const std::string& channelId) = 0;
    virtual void sendChannelMessage(const std::string& channelId, const std::string& message) = 0;
    virtual std::vector<ChatMessage> getChannelHistory(const std::string& channelId, int64_t beforeTime, int count) = 0;
    // 锦标赛（均仅允许在全局 strand 调用）
    virtual std::string createTournament(const TournamentConfig& config) = 0; // 返回 tournamentId（UUID v4）
    virtual void cancelTournament(const std::string& tournamentId) = 0;
    virtual void joinTournament(const std::string& tournamentId) = 0;
    virtual void submitTournamentScore(const std::string& tournamentId, int playerId, int64_t score, const std::vector<uint8_t>& metadata) = 0;
    virtual TournamentInfo getTournamentInfo(const std::string& tournamentId) = 0; // tournamentId 不存在时返回的 TournamentInfo.tournamentId 为空字符串
    virtual std::vector<TournamentInfo> getTournamentList(int status) = 0; // status: 0-3 按状态过滤，-1 表示所有状态
    // 存储引擎（均仅允许在全局 strand 调用；写入异步投递 db_io，读取同步阻塞）
    virtual bool writeStorageObject(const std::string& collection, const std::string& key, const std::vector<uint8_t>& value, int permission, int64_t expectedVersion = -1) = 0; // 返回 false 表示版本冲突（5002）
    virtual bool readStorageObject(const std::string& collection, int ownerId, const std::string& key, std::vector<uint8_t>& outValue) = 0; // 返回 false 表示对象不存在或权限不足
    virtual std::vector<StorageObject> readStorageObjects(const std::string& collection, int ownerId, const std::vector<std::string>& keys) = 0;
    virtual std::vector<StorageObject> listStorageObjects(const std::string& collection, int ownerId, int limit, int64_t cursor) = 0;
    virtual void deleteStorageObject(const std::string& collection, const std::string& key) = 0;
    virtual void deleteStorageObjects(const std::string& collection, const std::vector<std::string>& keys) = 0;
    // 日志输出（可在任意线程调用）
    virtual void log(int level, const std::string& message) = 0;
    virtual bool wouldLog(int level) = 0; // 预检某级别是否会输出（§7），用于避免拼接昂贵日志字符串后被过滤的无效开销。任意线程
    virtual bool parseLevel(const std::string& name, int& outLevel) = 0; // 解析日志级别名称（"DEBUG".."FATAL"）为数值（§7），未知名称返回 false。任意线程
    // HTTP 请求（异步，可在任意 strand 调用，回调投递回调用方 strand）
    virtual void httpRequest(const HttpRequest& req, std::function<void(const HttpResponse&)> callback) = 0;
    // 账号管理（均仅允许在全局 strand 调用；deleteAccount 异步投递 db_io，exportAccount 同步读取数据库）
    virtual void deleteAccount(int playerId) = 0;
    virtual std::string exportAccount(int playerId) = 0;
    virtual int changePassword(int playerId, const std::string& oldPassword, const std::string& newPassword) = 0; // 修改密码（§2.1），验证旧密码后更新哈希、失效所有令牌并断开所有连接。bcrypt 计算在全局 strand 同步执行。返回错误码：0 成功，1002 新密码太弱，1004 玩家不存在，1010 服务器忙，1011 旧密码错误
    // 钱包账本（仅允许在全局 strand 调用，同步读取数据库）
    virtual std::vector<LedgerEntry> getWalletLedger(int playerId, int limit, int64_t cursor) = 0;
    // 房间信号（仅允许在全局 strand 调用，向房间发送自定义信号，触发 onRoomSignal 钩子）
    virtual bool sendRoomSignal(int roomId, const std::string& signalData) = 0;
    // 工具函数（纯函数，可在任意 strand 调用）
    virtual std::string generateUuid() = 0; // UUID v4，基于 OpenSSL RAND_bytes
    virtual int64_t getNextCronTime(const std::string& cronExpr, int64_t fromTimestamp) = 0; // 计算下次 Cron 触发时间，供业务层展示"下次重置时间"等场景使用
    virtual std::string base64Encode(const std::vector<uint8_t>& data) = 0;
    virtual std::vector<uint8_t> base64Decode(const std::string& str) = 0;
    virtual std::string sha256Hash(const std::string& input) = 0;
};
```

### 6.2 游戏逻辑宿主接口（IGameLogicHost）

用户必须实现以下钩子，框架在相应事件发生时调用：

```cpp
class IGameLogicHost {
public:
    virtual ~IGameLogicHost() = default;

    // 生命周期（ctx 作为所有钩子的第一个参数传入，参见 §6.5；
    //   onVersionCheck 的 ctx 来自握手连接，playerId=0、sessionId=0、clientIp/port 为连接对端）
    virtual bool onVersionCheck(const RuntimeContext& ctx, const std::string& clientVersion) = 0;
    virtual void onPlayerRegistered(const RuntimeContext& ctx, int playerId) = 0;
    virtual void onDeviceAuth(const RuntimeContext& ctx, const std::string& deviceId, int playerId) = 0;
    virtual void onCustomAuth(const RuntimeContext& ctx, const std::string& customId, int playerId) = 0;
    virtual void onPlayerLoaded(const RuntimeContext& ctx, int playerId, const std::vector<uint8_t>& data) = 0;
    virtual std::vector<uint8_t> onPlayerSave(const RuntimeContext& ctx, int playerId) = 0;

    // 房间事件
    virtual bool onBeforeRoomCreate(const RuntimeContext& ctx, int creatorId, const std::string& category, int maxPlayers, bool encrypted, const std::vector<uint8_t>& metadata, const std::string& label) = 0;
    virtual void onRoomCreated(const RuntimeContext& ctx, int roomId, const std::string& category, int maxPlayers, const std::vector<uint8_t>& metadata, const std::string& label) = 0;
    virtual void onRoomDestroyed(const RuntimeContext& ctx, int roomId) = 0;
    virtual bool onBeforePlayerEnterRoom(const RuntimeContext& ctx, int roomId, int playerId) = 0;
    virtual void onPlayerEnterRoom(const RuntimeContext& ctx, int roomId, int playerId) = 0;
    // kicked: true=被踢出，false=主动退出。返回 false 可拦截退出/踢人
    virtual bool onBeforePlayerLeaveRoom(const RuntimeContext& ctx, int roomId, int playerId, bool kicked) = 0;
    // kicked: true=被踢出(随后触发onPlayerKicked)，false=主动退出。房间销毁时不触发本钩子，仅触发 onRoomDestroyed。
    virtual void onPlayerLeaveRoom(const RuntimeContext& ctx, int roomId, int playerId, bool kicked) = 0;
    // kickerId 取自 RuntimeContext.playerId(即调用 kickPlayerFromRoom 的玩家)
    virtual void onPlayerKicked(const RuntimeContext& ctx, int roomId, int playerId, int kickerId, int reason) = 0;
    virtual void onRoomOwnerChanged(const RuntimeContext& ctx, int roomId, int newOwnerId) = 0;

    // 准备状态变更
    virtual void onPlayerReadyChanged(const RuntimeContext& ctx, int roomId, int playerId, bool isReady) = 0;

    // 对局事件
    virtual bool onBeforeGameStart(const RuntimeContext& ctx, int roomId, const std::vector<int>& playerIds) = 0;
    virtual void onGameStart(const RuntimeContext& ctx, int roomId, const std::vector<int>& playerIds) = 0;
    virtual void onGameEnd(const RuntimeContext& ctx, int roomId, const std::vector<uint8_t>& resultData) = 0;

    // 连接事件
    // intentional: true=主动登出(0x0004)或被顶替(单端登录)，false=网络断线(TCP断开/心跳超时)或shutdown断开
    // roomId: 玩家所在房间 ID，0 表示不在任何房间
    virtual void onPlayerDisconnected(const RuntimeContext& ctx, int playerId, int roomId, bool intentional) = 0;
    virtual void onPlayerReconnected(const RuntimeContext& ctx, int playerId, int roomId) = 0;

    // 定时器回调（ctx.executionMode="timer"/"cron"；ctx.playerId 为创建定时器的玩家，定时器创建时框架记录；
    //   roomId>0 表示房间定时器，ctx.roomId 与之一致；server-internal 定时器 playerId=0）
    virtual void onTimer(const RuntimeContext& ctx, uint64_t timerId) = 0;
    virtual void onCronJob(const RuntimeContext& ctx, uint64_t jobId) = 0;

    // 匹配事件
    virtual void onMatchEnqueued(const RuntimeContext& ctx, int playerId, int requiredPlayers, const std::vector<uint8_t>& userMatchData, const std::string& matchCriteria) = 0;
    // 返回单组匹配成功的玩家ID列表(大小须>=requiredPlayers 且 <=房间最大人数)，返回空vector表示本轮无匹配
    // requiredPlayers 为框架建议的最小匹配人数（取匹配池中多数玩家的 requiredPlayers），业务层可参考各 entry 的 requiredPlayers 字段做更细粒度判断
    virtual std::vector<int> onMatchRequest(const RuntimeContext& ctx, const std::vector<MatchEntrySummary>& entries, int requiredPlayers) = 0;
    // 返回放宽后的匹配条件，返回空字符串表示无条件匹配
    virtual std::string onMatchCriteriaExpand(const RuntimeContext& ctx, const std::string& currentCriteria, int round) = 0;
    // reason: 1=客户端主动取消，2=客户端断线，3=匹配超时，4=匹配成功后房间创建失败
    virtual void onMatchCanceled(const RuntimeContext& ctx, int playerId, int reason) = 0;
    virtual void onMatchSuccess(const RuntimeContext& ctx, const std::vector<int>& playerIds) = 0;

    // 服务器优雅关闭（ctx 全部字段为默认值/空）
    virtual void onServerShutdown(const RuntimeContext& ctx) = 0;

    // 聊天过滤钩子（可选实现，默认原样返回不过滤；返回空字符串表示丢弃该消息不广播）
    virtual std::string onChatMessage(const RuntimeContext& ctx, int playerId, const std::string& channelId, const std::string& message) { return message; }

    // 锦标赛事件
    virtual void onTournamentEnded(const RuntimeContext& ctx, const std::string& tournamentId) = 0;

    // 排行榜重置事件
    virtual void onLeaderboardReset(const RuntimeContext& ctx, const std::string& name) = 0;

    // 购买事件（在全局 strand 内同步执行，严禁调用 db_io 类 API）
    virtual bool onPurchaseItem(const RuntimeContext& ctx, int playerId, const std::string& itemId, int64_t price, const std::string& currency) = 0;

    // 房间信号（房间 strand 内执行，用于房间间通信或外部触发房间逻辑）
    virtual void onRoomSignal(const RuntimeContext& ctx, int roomId, const std::string& signalData) = 0;

    // RPC 请求处理（全局 strand 内执行，客户端通过自定义消息 ID 触发）
    // 返回响应数据，返回空 vector 表示无响应数据
    virtual std::vector<uint8_t> onRpcRequest(const RuntimeContext& ctx, int playerId, const std::string& rpcId, const std::vector<uint8_t>& payload) = 0;

    // 消息前置/后置钩子（可选实现，默认 before 放行、after 无操作）
    // before: 返回修改后的数据放行；返回空 vector 表示拦截（消息有效载荷不可能为空，故空 vector 专用于拦截语义）
    virtual std::vector<uint8_t> onBeforeMessage(const RuntimeContext& ctx, int playerId, int msgId, const std::vector<uint8_t>& data) { return data; }
    // after: 消息处理完成后异步调用，不可修改响应
    virtual void onAfterMessage(const RuntimeContext& ctx, int playerId, int msgId, const std::vector<uint8_t>& requestData, const std::vector<uint8_t>& responseData) {}
};
```

其中辅助结构体定义：
```cpp
struct MatchEntrySummary {
    int playerId;
    int requiredPlayers;  // 该玩家请求的所需人数
    int64_t enterTime;
    std::vector<uint8_t> userMatchData;
    std::string matchCriteria;
};

struct RoomSummary {
    int roomId;
    std::string category;
    int currentPlayers;
    int maxPlayers;
    int state;
    bool encrypted;
    bool locked;
    std::string label;
};

struct PlayerProfile {
    int playerId;
    std::string displayName;
    std::string avatarUrl;
    std::string language;
    std::string metadata;
};

struct Notification {
    int64_t id;
    int code;
    std::string content;
    int senderId;
    int64_t createdAt;
    bool read;
};

struct SessionInfo {
    std::string tokenHash;
    int64_t createdAt;
    int64_t lastActiveAt;
    std::string clientIp;
};

struct ChatMessage {
    int64_t id;
    std::string channelId;
    int senderId;
    std::string message;
    int64_t timestamp;
};

struct TournamentConfig {
    std::string name;
    std::string sortOrder;
    int64_t startTime;
    int duration;
    int maxAttempts;
    bool joinRequired;
    int maxPlayers;
    std::string resetSchedule;
};

struct TournamentInfo {
    std::string tournamentId;
    std::string name;
    int status;
    std::string sortOrder;
    int64_t startTime;
    int duration;
    int maxAttempts;
    bool joinRequired;
    int maxPlayers;
    int currentPlayers;
};

struct StorageObject {
    int64_t id;
    std::string collection;
    std::string key;
    int ownerId;
    std::vector<uint8_t> value;
    int permission;
    int64_t version;
    int64_t createdAt;
    int64_t updatedAt;
};

struct HttpRequest {
    std::string url;
    std::string method; // "GET", "POST", "PUT", "DELETE"
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;
    int connectTimeoutMs; // 连接超时，默认 3000
    int totalTimeoutMs;  // 总超时（含连接和传输），默认 10000
};

struct HttpResponse {
    int statusCode;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;
    std::string error; // 非空表示请求失败
};

struct LedgerEntry {
    int64_t id;
    int playerId;
    std::string currency;
    int64_t amount; // 正为增加，负为扣减
    std::string metadata; // JSON，记录变更原因（如 "purchase:item_001"）
    int64_t timestamp;
};
```

### 6.3 消息注册机制

三种开发方式统一使用主动注册模式。框架启动时对注册的消息 ID 做区间校验：**仅允许注册 `0x1000 – 0xFFFF` 区间**，注册框架保留/公共区间 ID 时直接报错并终止启动，防止业务层占用框架消息号导致协议冲突。**同一消息 ID 重复注册时，后注册的处理器覆盖先注册的，框架同时记录 WARNING 级别日志。** C++ 插件通过 `GalaxyAPI` 中的 `register_handler` 注册；Lua/TS 调用 `galaxy.registerHandler(msgId, callback)`。未注册消息将被丢弃并记录警告。

**RPC 注册**：除消息处理器外，业务层可注册 RPC 函数，客户端通过统一消息 ID `0x0F00` 发送 RPC 请求（payload 含 `rpcId` 字符串 + 自定义二进制数据），框架根据 `rpcId` 路由到 `onRpcRequest` 钩子。RPC ID 为 ASCII 字符串（**长度 1–64 字节**），在框架内全局唯一，重复注册时后注册覆盖先注册并记录 WARNING。RPC 响应最大 1MB。

**⚠️ rpcId 非法的后果是终止启动**：`register_rpc` 对 **空字符串、超过 64 字节、含非 ASCII 字符**三种情况均记 `LOG_FATAL` 并调用 `std::terminate()` **终止进程**（与 §6.4 `logic.type="cpp"` 加载失败同级），不是 WARN 也不是静默忽略（`galaxy_service.cpp:1328-1343`）。因此 rpcId 必须在插件开发期就保证合法，不能依赖运行期降级。

**两种路由机制的定位与选择**：
- **消息处理器（`0x1000+`）**：按数字消息 ID 路由，适合高频游戏内业务消息（对局操作、房间交互、战斗指令），性能最优，适合与 Protobuf 强类型消息绑定。
- **RPC（`0x0F00` + 字符串 rpcId）**：按字符串 ID 路由，适合低频但可读性要求高的场景（运维管理、GM 工具、支付回调、Web 后台接口），便于外部系统调用，且 rpcId 天然自文档化。RPC 路由开销略高于消息处理器（多一次字符串哈希查找），业务层应根据场景选择：高频游戏逻辑用消息处理器，低频管理操作用 RPC。
- 业务层可在两种机制间自由选择，框架不强制统一风格。

**Before/After 钩子**：业务层通过实现 `onBeforeMessage` / `onAfterMessage` 方法对所有已注册消息处理器生效（无需按消息 ID 逐一注册，钩子内部通过 `msgId` 参数区分不同消息）。Before 钩子在全局 strand 内**同步执行**于消息处理器之前，可修改消息数据或返回空 `vector` 拦截消息（拦截后处理器不执行，框架以原始请求消息 ID 返回响应，错误码为 `3`（消息被拦截））。After 钩子在消息处理器执行完成后异步调用（响应已发送给客户端），不可修改响应。Before/After 钩子默认实现为空（放行/无操作），业务层按需覆盖。**注意**：Before/After 钩子始终在全局 strand 执行，即使消息处理器在房间 strand 执行；因此 Before/After 钩子仅适合全局横切逻辑（如限流、审计日志），不适合访问房间内部状态。

**Before 钩子性能约束**：Before 钩子在全局 strand 内同步执行，**严禁执行任何耗时操作**（>1ms），包括同步 HTTP 请求、数据库读写、大规模循环遍历。框架对 Before 钩子执行时间进行监控：超过 5ms 打印 WARNING 日志（含消息 ID 和耗时），超过 10ms 打印 ERROR 日志。若业务层需要在消息处理前执行复杂逻辑，应通过异步方式拆分（如先缓存请求，在 After 钩子或独立定时器中处理）。

### 6.4 三种语言适配与示例代码

框架支持三种游戏逻辑开发方式，均通过统一的钩子接口与框架 API 交互：

- **C++ 插件**：纯 C ABI，导出所有钩子，通过 `GalaxyAPI` 函数表指针调用框架功能。**所有传入钩子的字符串、二进制指针，仅在当前钩子调用期间有效，插件如需长期使用必须自行拷贝，禁止缓存指针在钩子返回后继续访问。**
- **LuaJIT**：全局共享 `lua_State`，为每个房间创建协程。框架提供 `galaxy.*` API 及 `logInfo`/`logWarn`/`logError` 便捷方法。
- **TypeScript**：内嵌 QuickJS，多线程下每线程独立 `JsHost`。使用 `@galaxy/server` 类型定义编写。同样提供便捷日志方法。
- **字符串编码约定**：所有跨边界传递的字符串均为 UTF-8 编码。

**逻辑产物加载与路径解析**：`logic.type` 选定宿主后，`logic.path` 指向该宿主要加载的产物（C++ 插件为 `.so`/`.dll`，Lua 为脚本目录/入口，TypeScript 为编译后的 JS bundle）。同一时刻仅一种语言生效，**不存在三种语言三套路径配置**。`logic.path` 若为相对路径，启动时按**可执行文件所在目录**解析（而非当前工作目录），由平台适配层 `platform::executable_directory()` 提供跨平台支持（Linux `/proc/self/exe`、Windows `GetModuleFileNameW`、macOS `_NSGetExecutablePath`）。这使得默认值 `plugins/sample_cpp_plugin.so` 能定位到与 `galaxy_server` 同级的 `plugins/` 子目录，开发者从任意工作目录启动服务端均可正确加载。绝对路径原样使用；可执行文件目录无法确定时退化为原样使用路径。

**⚠️ `logic.type` 取值异常时的启动行为**（源码 `server_bootstrap.cpp`）：
- `"cpp"`：加载 C++ 插件宿主；加载失败（文件不存在/符号缺失/ABI 校验失败）时写 `LOG_FATAL` 并**中止进程**（FATAL 语义见 §7），不是"优雅退出码 1"。
- `"lua"` 或 `"ts"`：仅写 `LOG_WARN`（宿主尚未实现，延迟加载），**以 `host = nullptr` 继续启动**。
- **其他任何值（含拼写错误，如 `"CPP"`、`"c++"`）**：仅写 `LOG_WARN("unknown logic type ...")` 并**同样以 `host = nullptr` 继续启动**。
- **`host = nullptr` 的后果**：所有 `IGameLogicHost` 钩子退化为 no-op、`onMatchRequest` 永不撮合、业务消息无 handler——表现为"**服务器正常起来了、端口可连接、但游戏完全没反应**"。排查此类问题时**第一步应核对 `logic.type` 拼写**。

框架对外 C++ 头文件、C 插件头文件、Lua 骨架、TypeScript 骨架的完整代码详见 SDK 交付规范，此处不再展开。

### 6.5 运行时上下文（RuntimeContext）

框架在调用所有钩子和消息处理器时，通过统一的 `RuntimeContext` 结构体传递执行上下文信息，业务层可从中获取当前请求的玩家、会话、房间等信息。

> **定义位置**：`RuntimeContext` 定义在公共头文件 `include/galaxy/types.h` 中（与 `MatchEntrySummary` 等辅助结构体并列），因为 `IGalaxyService`（§6.1，消息处理器签名）与 `IGameLogicHost`（§6.2，钩子签名）均需引用它。此布局避免了在 `IGalaxyService.h` 与 `IGameLogicHost.h` 之间产生交叉包含。

```cpp
struct RuntimeContext {
    int playerId;           // 当前玩家 ID（服务端内部调用时为 0）
    int sessionId;          // 会话 ID（连接绑定，0 表示非连接上下文）
    std::string clientIp;   // 客户端 IP
    int clientPort;         // 客户端端口
    std::string executionMode; // 执行模式，框架实际赋值的全部取值见下方「executionMode 取值表」（共 19 种）
    int roomId;             // 当前房间 ID（仅房间上下文有效，否则 0）
    int64_t serverTime;     // 服务器当前时间戳（毫秒，系统时钟，与 getServerTime 一致）
    std::string serverVersion; // 框架版本号
};
```

- **C++ 插件**：`RuntimeContext` 作为所有钩子的第一个参数传入（参见 §6.2 钩子签名）。消息处理器（§6.3 注册的业务消息回调）同样以 `RuntimeContext` 为首参。此约定参考 Nakama 的 Runtime Context 设计——"All registered functions across all runtimes receive a context as the first argument"。
- **Lua/TypeScript**：`RuntimeContext` 映射为 `ctx` 全局表/对象，字段名采用各自语言命名约定（Lua: `ctx.player_id`、`ctx.room_id`；TS: `ctx.playerId`、`ctx.roomId`）。
- 框架保证 `RuntimeContext` 在钩子调用期间有效，业务层禁止缓存指针在钩子返回后继续访问。
- **executionMode 语义**：业务层可通过 `ctx.executionMode` 在同一钩子中区分调用来源。**框架当前实际赋值的取值共 19 种**（下表为源码全量 grep 结果，非推测）：

  | 取值 | 触发场景 |
  |---|---|
  | `version_check` | `onVersionCheck`（连接握手） |
  | `register` | `onPlayerRegistered` |
  | `device_auth` | `onDeviceAuth` |
  | `custom_auth` | `onCustomAuth` |
  | `load` | `onPlayerLoaded` |
  | `save` | `onPlayerSave` |
  | `room` | 房间类钩子（创建/进入/离开/踢人/准备/开局/结束/房主变更/信号） |
  | `disconnect` | `onPlayerDisconnected` / `onPlayerReconnected` |
  | `timer` | `onTimer` |
  | `cron` | `onCronJob` |
  | `matchmaker` | `onMatchEnqueued` / `onMatchRequest` / `onMatchCriteriaExpand`（撮合过程） |
  | `match` | `onMatchSuccess` / `onMatchCanceled`（撮合已决） |
  | `chat` | `onChatMessage` |
  | `purchase` | `onPurchaseItem` |
  | `leaderboard_reset` | `onLeaderboardReset` |
  | `tournament` | `onTournamentEnded` |
  | `rpc` | `onRpcRequest`（客户端 RPC，`0x0F00`） |
  | `before` | `onBeforeMessage` |
  | `after` | `onAfterMessage` |

  **⚠️ 两处历史错误已更正**：① 是 `tournament`，**不是** 早前文档写的 `tournament_end`；② **不存在 `run_once`** 取值——该词仅出现在 `IGameLogicHost.h` 的一句注释里，源码从未赋值（A1）。
- **API 参数约定**：部分 API 省略 `playerId` 参数（如 `joinChannel`、`leaveChannel`、`sendChannelMessage`、`joinTournament`、`writeStorageObject`、`deleteStorageObject`），隐式使用调用上下文中的调用者身份（`currentCallerPlayerId()`：由 `dispatch_business_message` 入口的 `CallerStrandScope` 按当前 session 安装，返回即恢复；`setCurrentContext` 不写身份）。这些 API 仅在玩家消息派发上下文中可用；在定时器/Cron/房间钩子等系统上下文（`playerId == 0`）中调用将被拒绝（返回错误或 `false` 并记 WARNING），不会读到残留的其他玩家身份。需操作其他玩家或无上下文调用的 API（如 `submitTournamentScore`、`readStorageObject`、`updateWallet`）则显式接收 `playerId`/`ownerId` 参数。
- **调用方 strand 桥接**：部分 `IGalaxyService` API（如 `httpRequest`、`startTimer`）不接收 `RuntimeContext` 参数，但需要确定调用方所在 strand 以履行 strand 亲和性契约（如 `httpRequest` 的"回调投递回调用方 strand"，§6.1 L785）。框架通过 thread_local 调用方上下文桥接（`src/core/caller_context.hpp` 的 `CallerStrandInfo`）实现：`GalaxyServiceImpl::setCurrentContext` 在全局 strand 钩子入口设置 `on_room_strand=false`；`RoomEngine::dispatch_on_*` 在房间 strand 钩子入口通过 `CallerStrandScope` RAII 设置 `on_room_strand=true` 与 `room_id`；`dispatch_business_message` 入口再通过 `CallerStrandScope` 安装当前 `player_id`/`session_id` 身份，返回即恢复（`onTimer`/`onCronJob` 回调内显式安装系统上下文身份 0）。由于 Boost.Asio strand 单线程串行执行（§3.1），thread_local 在 strand 内安全。`httpRequest` 读取该信息将回调投递到调用方 strand（房间 strand 优先，房间已解散则回退全局 strand 以避免响应丢失）；`currentCallerPlayerId()` 读取 `player_id`（无身份即 0）。

### 6.6 SDK 组成与交付规范

| 语言 | 交付物 | 说明 |
|------|--------|------|
| C++ 插件 | `galaxy_plugin.h` | 纯 C ABI 头文件，含 Doxygen 注释，覆盖所有 API 与钩子 |
| Lua 脚本 | `galaxy.lua` 类型注解文件 | EmmyLua 注解规范，必填钩子缺失启动报错 |
| TypeScript 脚本 | `index.d.ts` 类型定义文件 | 必填钩子以 `export` 导出，命名完全一致 |
| 通用 | 最小可运行示例 | 覆盖登录、进房、开局、结算、聊天、通知、存储、RPC、HTTP请求核心流程。示例工程位于根目录 `examples/`（唯一维护源，如 `examples/sample_cpp_plugin/`），**不随 SDK 目录打包**——SDK 仅交付上表各语言契约文件，示例用法由独立文档说明 |

**SDK 契约文件维护规范**：`galaxy_plugin.h`（C++ 插件）、`galaxy.lua`（Lua）、`index.d.ts`（TypeScript）均为对外交付的契约文件，是插件开发者唯一的接口参考。**任何接口变更（新增/修改/删除 API、钩子、结构体字段）必须同步更新对应的 Doxygen 注释/类型注解**，确保文档与代码始终一致。审查检查点必须验证契约文件的文档完整性（ MISSING / UNDOCUMENTED / CONFLICT 三场景）。Doxygen 注释使用 `/** @brief @param @return */` 块格式，结构体字段使用 `/**< */` 或 `///<` 行内注释。

### 6.7 C 插件 SDK 核心契约

1. **ABI 对齐与调用约定**：`galaxy_plugin.h` 头文件全局启用 8 字节自然对齐，使用 `#pragma pack(push, 8)` / `#pragma pack(pop)` 包裹所有结构体定义。所有钩子与 API 函数指针显式使用 `GALAXY_CDECL` 宏。枚举固定为 32 位 int——C++ 下以 `enum : int32_t` 显式钉死底层类型；C 无等价语法（C23 前）且本头文件必须可被纯 C 编译（`examples/test_plugin/bad_plugin*.c` 为 C 编译单元），故 C 侧保留经典 `enum` 并依靠 `typedef int32_t GalaxyLogLevel` 与函数签名保证 32 位边界。两种语言下 `sizeof` 均为 4，实测一致。
2. **内存管理**：跨边界动态内存必须使用 `galaxy_malloc` / `galaxy_free`。钩子返回的动态内存所有权随调用转移给框架。
3. **API 指针有效期**：`GalaxyAPI` 指针在插件整个生命周期内有效。
4. **ABI 兼容性规则**：主版本号不变时，结构体和钩子函数只能在末尾追加。
5. **文件引用限制**：只能引用 `sdk/sdk-cpp/galaxy_plugin.h`。
6. **`get_api` 接口说明**：用于框架后续扩展新 API 子集以保持 ABI 兼容。
7. **入口符号导出**：插件入口函数 `galaxy_plugin_init` / `galaxy_plugin_shutdown` 必须显式标注 `GALAXY_PLUGIN_EXPORT` 宏（Windows 下展开为 `__declspec(dllexport)`，POSIX 下展开为 `__attribute__((visibility("default")))`）。插件以 MODULE 库形式构建，在推荐的隐藏可见性预设（`CXX_VISIBILITY_PRESET=hidden`）下，未标注 `GALAXY_PLUGIN_EXPORT` 的符号对宿主的 `dlsym` / `GetProcAddress` 不可见，会导致插件加载失败。该宏与 `GALAXY_CDECL` 共同保证入口符号在所有平台、所有可见性预设下均可被宿主解析。
8. **⚠️【宿主与插件是两份独立的 protobuf 副本】**：宿主 `galaxy_server` 静态链接一份 `libprotobuf-lite`（§1.2 固定 `protobuf_BUILD_SHARED_LIBS=OFF`），插件 `.so` 也静态链接自己的一份；宿主以 `dlopen(path, RTLD_NOW | RTLD_LOCAL)` 加载插件（`platform.cpp`）——`RTLD_LOCAL` 意味着插件符号**不会**被合并进宿主全局符号表，两份 protobuf 的符号互不可见，各自拥有**独立的 DescriptorPool、独立的 vtable、独立的生成类注册**。由此产生两条硬约束：
   - **禁止将 `decodeMessage` 返回的 `shared_ptr<MessageLite>` 向下转型为插件自己生成的类**（如 `static_cast<MyMsg*>(msg.get())`），跨副本转型是 C++ 未定义行为，表现为随机崩溃、字段错位或静默数据损坏；
   - 插件收发 `0x0000–0x0FFF` 框架内置消息时，也应**自行 `ParseFromArray` / `SerializeToString`**（用插件链接的那份 protobuf 解析字节即可），彻底绕开 `decodeMessage` / `encodeMessage`；`encodeMessage` 同样只接受宿主副本的 `MessageLite`。
9. **PIC 编译约束覆盖整条依赖链**：插件是 MODULE 共享库，其所链接的任何静态库都必须以位置无关代码（`-fPIC`，即 `CMAKE_POSITION_INDEPENDENT_CODE=ON`）编译。除 `libprotobuf-lite` 外，**abseil-cpp、utf8_range 作为 protobuf 的依赖链必须一同 PIC 编译**，否则链接阶段报 "recompile with -fPIC"。整条依赖链应统一加 PIC 选项一次性重建入库。

---

## 7. 日志系统

- 独立日志线程 `log_io`，异步写入。提供流式宏（`LOG_INFO` 等）。日志线程内部维护一个周期性 `steady_timer`（间隔由 `logging.file.flush_interval_sec` 控制，默认 3 秒），驱动队列排空与文件 flush；生产者写入日志时额外 `post` 一次即时排空以降低延迟。
- 游戏逻辑可通过 API `log(level, message)` 输出。**`log` API 的 `level` 枚举约定**：`0=DEBUG, 1=INFO, 2=WARN, 3=ERROR, 4=FATAL`。日志 API 不受主线程调用约束，允许在任意线程中安全调用。框架额外提供 `would_log(level)` 预检 API（避免无效日志字符串拼接开销）与 `parse_level(string, level&)` 级别字符串解析 API。三个 API 在 cpp 宿主上均已实现（`cpp_host.cpp` 中的 `thunk_log` / `thunk_would_log` / `thunk_parse_level`）。**Lua/TS 的 `logInfo`/`logWarn`/`logError` 便捷方法尚未实现**——Lua/TS 宿主本身处于 deferred 状态（`logic.type` 为 `lua`/`ts` 时仅打印警告并以 `host=nullptr` 继续运行，见 §3.2），相关便捷方法随宿主一起延期。
- **日志开关**：通过配置项 `logging.enabled` 全局控制日志系统的启用/禁用。禁用后所有日志输出静默丢弃，日志线程不启动，不创建日志文件。各后端（控制台、文件）可独立控制开关（`logging.console.enabled`、`logging.file.enabled`）。运行时可通过 `reload` 命令动态切换日志级别与控制台开关，文件后端开关需重启生效。
- **日志输出强制约束**：
  - 禁止在任何级别日志中输出密码哈希、明文密码、完整令牌、用户敏感业务数据等信息。
  - 日志格式由框架统一格式化（含时间戳（**本地时区**，格式 `YYYY-MM-DD HH:MM:SS.mmm`）、级别、模块、线程标识），业务层仅需传入内容文本，禁止自行拼接格式前缀。
    > **全框架时区口径（统一约定）**：**对内（时间值）一律 Unix epoch 毫秒 / 单调钟，与时区无关，禁止做时区转换；对外（给人看、给人配）一律本地时间。**
    > - 对外三处（口径一致）：① 本日志时间戳（`logger.cpp`，`localtime_r/s`）；② 启动 banner（server_bootstrap.cpp 的 `local_time_string()`，`std::localtime`）；③ **cron 表达式**（`cron_parser.cpp` 的 `to_local_tm()`，标准 UNIX crontab 语义）。
    > - 对内（**不得**改时区）：所有 `system_clock` epoch 毫秒（`ctx.serverTime`、协议 `timestamp` 字段、数据库 `created_at`/`updated_at`）、所有 `steady_clock` 单调钟（定时器 / 超时 / 心跳 / 心跳扫描）。这些是绝对时间点或时长，本身不携带时区，转换即引入 bug。
    > - 本地时区由进程 `TZ` 环境变量 / 系统时区设置决定；容器未设 `TZ` 时按 UTC 显示（需设 `TZ=Asia/Shanghai`）。
    > - **DST 边界**：cron 在本地时间语义下，实行夏令时的时区存在已知边界（春季拨快时被跳过的本地小时不触发；秋季拨慢时重复的本地小时可能触发两次）。中国（UTC+8，无 DST）不受影响。
  - 日志文件权限限制为 owner-only（POSIX `chmod 0600`），防止其他用户读取敏感运行时信息。
- **FATAL 级别终止约定**：`LOG_FATAL` 写入日志记录后，框架同步 flush 所有 sink 确保记录落盘，随后调用 `std::abort()` 终止进程（产生 core dump 供事后调试）。FATAL 表示不可恢复的严重错误（如不变量破坏、内存损坏、关键资源耗尽），继续运行将导致数据损坏或安全问题。禁止在可恢复的错误路径使用 FATAL 级别。
- **日志文件轮转**：文件 sink 在每次写入前检查当前文件大小，达到 `logging.file.max_file_size_mb`（默认 10 MB）即执行一次滚动：历史文件依次改名（`.1` → `.2` → …），保留至多 `max_roll_files` 个（默认 5）。**`max_roll_files = 0` 是特殊值**：不保留任何历史文件，当前文件达到上限后直接截断重写。
- **`logging.enabled=false` 的完整性**：禁用时不仅启动阶段不创建 sink，`reload` 命令也不会重建任何 sink（源码在 `set_console_enabled()` 入口处短路），因此不会出现"禁用后又被 `reload` 建出空日志文件"的情况。

---

## 8. 框架配置（仅基础设施参数）

```json
{
  "server": {
    "worker_threads": 1,
    "compute_threads": 1,
    "http_enabled": false,
    "http_threads": 2,
    "http_max_concurrent": 100,
    "http_max_response_size": 16777216,
    "http_https_verify_peer": true,
    "max_message_size": 1048576,
    "handshake_timeout_sec": 10,
    "max_timers": 10000,
    "shutdown_timeout_sec": 30,
    "global_strand_warn_threshold": 500,
    "tcp": {
      "enabled": true,
      "port": 7777,
      "tls_cert": "certs/server.crt",
      "tls_key": "certs/server.key"
    },
    "ws": {
      "enabled": true,
      "port": 7778,
      "tls_cert": "certs/server.crt",
      "tls_key": "certs/server.key",
      "max_frame_size": 1048576,
      "allowed_origins": []
    },
    "heartbeat_interval_sec": 5,
    "heartbeat_timeout_sec": 120
  },
  "security": {
    "access_token_expire_sec": 3600,
    "refresh_token_expire_sec": 2592000,
    "bcrypt_cost": 12,
    "compute_max_queue_size": 256,
    "email_lock_threshold": 5,
    "email_lock_window_min": 15,
    "email_lock_duration_min": 15,
    "ip_lock_threshold": 30,
    "ip_lock_window_min": 15,
    "ip_lock_duration_min": 15
  },
  "logic": {
    "type": "cpp",
    "path": "plugins/sample_cpp_plugin.so"
  },
  "matchmaker": {
    "interval_sec": 1,
    "timeout_sec": 120,
    "default_required_players": 2,
    "criteria_expand_interval_sec": 10,
    "criteria_expand_max_rounds": 5
  },
  "room": {
    "max_players_limit": 8,
    "prepare_timeout_minutes": 5,
    "all_disconnect_timeout_sec": 120,
    "prepare_disconnect_grace_sec": 60,
    "signal_max_length": 1024
  },
  "chat": {
    "global_cooldown_sec": 5,
    "max_message_length": 4096,
    "message_retention_days": 7,
    "max_dm_channels_per_player": 100
  },
  "leaderboard": {
    "snapshot_interval_sec": 300,
    "snapshot_strict_version": true,
    "reset_check_interval_sec": 60,
    "snapshot_path": "data/leaderboard_snapshot.dat"
  },
  "notification": {
    "max_retention_days": 30,
    "cleanup_interval_sec": 86400
  },
  "database": {
    "path": "data/galaxy.db",
    "wal_mode": true,
    "wal_autocheckpoint": 2000,
    "sync_interval_sec": 300,
    "critical_debounce_ms": 100,
    "max_queue_size": 1000,
    "save_block_timeout_ms": 500
  },
  "logging": {
    "enabled": true,
    "global_level": "INFO",
    "console": { "enabled": true, "color": true },
    "file": {
      "enabled": true,
      "path": "logs/server.log",
      "max_file_size_mb": 10,
      "max_roll_files": 5,
      "flush_interval_sec": 3
    }
  }
}
```

**配置格式强制约定**：
- 框架配置文件统一使用 JSON 格式，禁止引入 INI、YAML、TOML 等。
- 所有配置项必须在方案定义的范围内，新增基础设施配置项需同步更新本方案。
- **配置项数值必须包含合法上下界校验，超出边界直接终止启动，禁止静默降级。**

**关键配置项说明**（新增/变更项）：
- `security.access_token_expire_sec`：访问令牌有效期（默认 3600 秒 = 1 小时）。
- `security.refresh_token_expire_sec`：刷新令牌有效期（默认 2592000 秒 = 30 天）。
- `server.global_strand_warn_threshold`：全局 strand 任务队列告警阈值（默认 500），超过时打印 WARNING 日志。
- `server.http_enabled`：HTTP 客户端启用开关（默认 `false`）。默认不构造 `HttpClient`、不启动 HTTP 线程池，`httpRequest` 调用同步在调用方 strand 内以 `error = "http_disabled"` 返回。需要对接第三方服务（OAuth 登录/支付验证/推送/外部 API）的游戏置为 `true`，可按需节省 `http_threads` 个线程（默认禁用即 0 线程）。禁用时 `http_threads` / `http_max_concurrent` / `http_max_response_size` 被忽略且不做校验。HTTP 客户端是框架内置的通用能力（对标 Nakama `nk.HttpRequest`），具体的第三方对接策略（用哪个 provider、怎么校验）由插件在 `onCustomAuth` / `onPurchaseItem` / `onDeviceAuth` 等钩子中通过 `httpRequest` 自行实现。
- `server.http_threads`：HTTP 异步请求线程池大小（默认 2），用于执行 `httpRequest` API 的外部 HTTP/HTTPS 请求。
- `server.http_max_concurrent`：HTTP 线程池最大并发请求数（默认 100），超过时新请求立即返回 `error = "too_many_requests"`。
- `server.http_max_response_size`：HTTP/HTTPS 响应体大小上限（默认 16 MB，最小 1），超过即以 `error = "response_too_large"` 中止。
- `server.http_https_verify_peer`：HTTPS 对端证书校验开关（默认 `true`，加载系统默认 CA 路径）。设为 `false` 仅用于开发期自签证书调试，生产环境禁止关闭。
- `server.shutdown_timeout_sec`：shutdown 标准关闭流程的超时阈值（默认 30 秒），超时后跳过非核心数据保存、强制退出，避免大规模玩家场景下进程被系统杀死。
- `logic.path`：插件库路径，默认值 `plugins/sample_cpp_plugin<后缀>`。**后缀随平台变化**（Linux `.so` / Windows `.dll` / macOS `.dylib`），由 CMake 注入的 `GALAXY_PLUGIN_SUFFIX` 决定，不应硬编码。上方 JSON 示例按 Linux 写出。
- `matchmaker.criteria_expand_interval_sec` / `criteria_expand_max_rounds`：匹配条件扩展间隔与最大轮次。
- `chat.message_retention_days`：聊天消息保留天数（默认 7 天）。
- `chat.max_dm_channels_per_player`：每个玩家同时活跃的私聊频道数量上限（默认 100），防止恶意创建海量频道。
- `chat.cleanup_interval_sec`：聊天消息保留清理任务的调度间隔（默认 3600 秒），框架按此周期清理超过 `message_retention_days` 的消息。
- `leaderboard.reset_check_interval_sec`：排行榜重置调度检查间隔（默认 60 秒），框架按此周期检查所有已配置 `resetSchedule` 的排行榜是否需要触发重置。
- `leaderboard.snapshot_strict_version`：快照恢复时是否严格校验次版本号（默认 `true`）。`true` 时次版本不同放弃恢复；`false` 时尝试兼容恢复。
- `notification.max_retention_days` / `cleanup_interval_sec`：通知保留天数与清理间隔。
- `database.wal_autocheckpoint`：WAL 自动检查点页数阈值（默认 2000），由 `db_io` 线程在写操作内部同步触发检查点，不涉及额外线程。
- `database.max_queue_size`：`db_io` 任务队列最大长度，队列满时脏队列跳过重试、即时保存阻塞等待超时、持久化通知丢弃并记录日志、钱包账本丢弃并记录日志。

## 9. 项目工程结构与构建规范

### 9.1 工程目录结构

#### 9.1.1 目录树

```
GalaxyFramework/
├── cmake/                       # CMake 模块：GalaxyPlatform.cmake、FindXXX.cmake、生成头模板
├── third_party/                 # 第三方依赖（见 §1）
│   ├── src/                     # 子模块源码（boost、openssl、protobuf、abseil-cpp、sqlite3、
│   │                            #   luajit、quickjs、zlib、nlohmann_json；libbcrypt 随主库入库）
│   ├── build-debug/             # Debug 构建目录（命令行 -B 指定）
│   ├── build-release/           # Release 构建目录
│   ├── install/                 # 安装目录（{构建类型}/{库名}/{三元组}/）
│   └── CMakeLists.txt           # 第三方库统一构建脚本
├── proto/framework/             # 框架内置消息 proto
├── src/                         # 框架实现
│   ├── core/                    # log/ config/ concurrency/ utils（含 platform 适配层、cron）
│   ├── net/ db/ storage/        # 网络层 / 数据库层 / 存储引擎
│   ├── account/ room/ match/    # 账号 / 房间 / 匹配
│   ├── leaderboard/ tournament/ # 排行榜 / 锦标赛
│   ├── chat/ notification/ http/# 聊天 / 通知 / HTTP 异步客户端
│   ├── service/                 # 聚合层（含 galaxy_bootstrap：启动/关闭与控制台线程）
│   ├── host/cpp_host/           # C++ 插件宿主（已实现）
│   └── server_main.cpp          # main() trampoline，仅转发至 galaxy::run_server()
├── include/galaxy/              # 内部公共 C++ 接口，不对外发布
├── sdk/sdk-cpp/                 # C++ 插件契约 galaxy_plugin.h
├── tests/blackbox/              # Python 黑盒验收脚本（独立可执行）
├── docs/                        # 设计文档与验收清单
├── examples/                    # 示例工程（每个示例为独立 CMake 项目）
│   ├── sample_cpp_plugin/       # C++ 插件示例
│   ├── test_plugin/             # 验收测试专用插件
│   ├── build-{构建类型}/{demo名}/    # 示例构建目录
│   └── install-{构建类型}/           # 示例安装目录（内部按 {demo名}/{三元组}/）
├── build-debug/ build-release/  # 主工程构建目录（命令行 -B 指定）
├── install-debug/ install-release/  # 主工程安装目录（命令行 --prefix 指定）
└── CMakeLists.txt               # 顶层构建脚本
```

> Lua/TypeScript 宿主（`src/host/lua_host/`、`src/host/ts_host/`）属延后项，不列占位（见 9.1.5）。`tools/`、`scripts/` 当前不存在。

#### 9.1.2 目录职责

- **构建目录** `build-debug/`、`build-release/`：承载全部构建产物。可执行文件落 `build/bin/galaxy_server`，模块静态库落 `build/lib/libgalaxy_*.a`（由 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` / `CMAKE_ARCHIVE_OUTPUT_DIRECTORY` 设置，均在构建目录内）。
- **安装目录** `install-debug/`、`install-release/`：承载已部署的可执行文件与插件。二者职责严格分离。
- **运行时目录** `config/`、`data/`、`logs/`：不是安装产物、不在源码树中，位于安装目录的 `{三元组}/` 下——`data/`、`logs/` 运行时自动生成，`config/` 由用户编写。
- **`build-tsan/`**：数据竞争检测用 Release + `-DGALAXY_ENABLE_TSAN=ON` 的独立目录，是 Release 变体而非新构建类型，被 `.gitignore` 的 `/build-*/` 覆盖。

> **并行度提示**：Debug 默认开 ASAN/UBSAN，内存峰值显著高于 Release。内存受限环境建议显式降并行度（如 `cmake --build build-debug -j2`）。

#### 9.1.3 构建、安装、解耦三原则（红线）

1. **构建目录由命令行决定**：项目源码无权干涉 `cmake -B <dir>` 的位置，禁止在 CMake 脚本中把 `CMAKE_BINARY_DIR` / `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 等重定向到源码树固定位置。文档只约定 `build-debug/`、`build-release/` 命名。
2. **安装根目录由命令行决定**：项目源码无权写死 `cmake --install --prefix <dir>`，能管的是**前缀内部的相对结构**（`install(TARGETS ... DESTINATION <相对路径>)`）。三处内部布局：
   - 主工程：`{三元组}/`
   - `examples/` 各 demo：`{demo名}/{三元组}/`（demo 名由 CMake 从源码目录名提取，不硬编码），安装前缀只到 `examples/install-{构建类型}/`
   - `third_party/`：`{构建类型}/{库名}/{三元组}/`，根目录由 `GALAXY_THIRD_PARTY_INSTALL_ROOT` 指定，两阶段必须传同一个值（见 §1.2）
3. **框架与插件编译完全解耦**：主框架与每个示例各是独立 CMake 项目（各自 `project()`、构建目录、install 规则）。主框架不 `add_subdirectory(examples)`，示例不安装到主工程安装目录。

#### 9.1.4 安装规则

- 框架主体**仅安装 `galaxy_server`** 至 `${GALAXY_PLATFORM_TRIPLE}` 目录。闭源项目，不安装头文件、静态库或导出集。
- 运行时为「主程序 + 同级插件资源」布局：`galaxy_server` 与 `plugins/` 同级，使默认 `logic.path = "plugins/sample_cpp_plugin" GALAXY_PLUGIN_SUFFIX` 相对可执行文件目录解析、零配置加载。
- **`plugins/` 不是主工程安装产物**：主工程 CMake 不安装任何插件，需开发者从 `examples/install-{构建类型}/{demo名}/{三元组}/plugins/` 手动复制。
- 安装由 `cmake --install <build-dir> --prefix <prefix>` 触发，前缀命令行决定。

#### 9.1.5 代码边界与延后项

**代码边界规则**

- `src/` 禁止引用 `examples/`。
- `include/galaxy/` 不随 SDK 对外发布。
- C++ 插件开发者只能引用 `sdk/sdk-cpp/galaxy_plugin.h`。

**延后项（当前轮次明确不实现）**

以下条目**当前不实现、不验证**，待 C++ 插件宿主稳定后再启动；验收范围以 `功能验收测试方案.md`「硬性排除」为准。

| 延后项 | 涉及路径 | 触发开关 |
|--------|---------|---------|
| Lua 脚本宿主 | `src/host/lua_host/`、`sdk/sdk-lua/`、`examples/sample_lua_game/` | `GALAXY_ENABLE_LUA` |
| TypeScript 脚本宿主 | `src/host/ts_host/`、`sdk/sdk-ts/`、`examples/sample_ts_game/` | `GALAXY_ENABLE_TS` |

两个开关仍默认 `ON` 并写入 `galaxy_config.h`，其依赖库（LuaJIT、QuickJS）随之正常定位安装；置 `OFF` 会跳过该脚本运行时的产物预检与定位（配置期打印 skip 提示）。默认构建仍需两者齐备。

#### 9.1.6 示例工程与 SDK 交付

- **唯一源码原则**：根目录 `examples/` 为唯一维护源。
- **SDK 不含示例**：`sdk/` 只存各语言契约文件，无 `examples/` 子目录。
- **独立 CMake 项目**：每个示例自带 `project()` 与 `CMakeLists.txt`；主框架不 `add_subdirectory(examples)`；示例不链接框架任何库，仅引用 `galaxy_plugin.h`。
- **独立构建与安装**：构建目录 `build-{构建类型}/{demo名}/`、安装目录 `install-{构建类型}/`（内部再按 `{demo名}/{三元组}/` 拼接），使多个 demo 共享同一前缀、互不干扰；C++ 插件 demo 安装至 `{demo名}/{三元组}/plugins/`。

#### 9.1.7 Protobuf 与生成物

- 框架 proto 存于 `proto/framework/`，游戏业务 proto 由用户自行维护。
- 生成的 C++ 代码与三个生成头（`galaxy_version.h` / `galaxy_export.h` / `galaxy_config.h`）同在 `${CMAKE_BINARY_DIR}/generated/` 下，属主工程构建产物。
- protoc 以 `--proto_path=<project>/proto` 调用，输出**保持 proto 在 `proto/` 下的相对目录结构**（`framework/framework.proto` → `generated/framework/framework.pb.h`），故声明给 Ninja 的 OUTPUT 路径必须与之镜像，否则会去编译不存在的扁平文件。

### 9.2 CMake 分层构建规范

#### 9.2.1 CMake 版本、生成器与构建选项

- **最低 CMake 版本** `3.20`（`cmake_minimum_required` 硬下限）。更高版本可用，但上限未做回归验证——仓库当前无 CI，实测通过的版本见 §9.3。
- **生成器**：当前支持**单配置生成器**（Ninja、Unix Makefiles），每构建类型一个独立目录。推荐 Ninja（≥ 1.11）。多配置生成器（MSVC `CMAKE_CONFIGURATION_TYPES`、Ninja Multi-Config）后续再支持。CMake 脚本不得硬编码生成器。
- **编译器**：不 `set(CMAKE_CXX_COMPILER ...)`，依赖 CMake 平台默认检测；按 `CMAKE_CXX_COMPILER_ID`（`GNU`/`Clang`/`AppleClang`/`MSVC`）切换编译选项与三元组编译器维度。**最低版本在配置期硬校验**，不满足直接 `FATAL_ERROR`：GCC/MinGW ≥ 8.1、Clang ≥ 10、AppleClang ≥ 12、MSVC ≥ 19.20（2019 v142）。

**构建选项**（变更自动触发重编译）：

| 选项 / 变量 | 默认值 | 说明 |
|---|---|---|
| `GALAXY_ENABLE_WS` | `ON` | WebSocket 支持 |
| `GALAXY_ENABLE_LUA` | `ON` | Lua 脚本宿主（实现延后，见 9.1.5） |
| `GALAXY_ENABLE_TS` | `ON` | TypeScript 脚本宿主（实现延后，见 9.1.5） |
| `GALAXY_ENABLE_TSAN` | `OFF` | ThreadSanitizer（仅 Release，与 Debug 的 ASAN/UBSAN 互斥） |
| `USE_DEBUG_3RD` | `OFF` | Debug 主工程是否链接 Debug 第三方库（见 9.2.6） |
| `GALAXY_THIRD_PARTY_INSTALL_ROOT` | `third_party/install/` | 第三方安装根目录，两阶段须一致（§1.2） |
| `GALAXY_THIRDPARTY_BUILD_JOBS` | 逻辑 CPU 数 | 原生 make 类库并行度，`0` 为串行（§1.6.5） |
| `GALAXY_PCH_HEADER` | 由 `galaxy_core` 设置 | PCH 头文件路径 |

框架**不设白盒单元测试**（无 `GALAXY_BUILD_TESTS` 选项），验收由黑盒脚本与代码审查承担，见 9.2.7。

#### 9.2.2 分层规则与目标模型

- 仅顶层 `CMakeLists.txt` 负责全局配置（最小 CMake 版本、项目名、C++17、全局选项、子目录添加）。
- `src/` 每个功能模块独立 `CMakeLists.txt`，定义为静态库（`STATIC`），统一 `galaxy_` 前缀。
- `galaxy_server` 在顶层**只链接一个聚合库 `galaxy_bootstrap`**，由后者以 `PUBLIC` 传递拉取 `galaxy_cpp_host`、`galaxy_service` 及全部引擎/核心模块；`galaxy_server` 自身不含业务源文件，也不逐个罗列模块库。
- 编译选项、头文件路径、链接依赖一律用 `target_*` 按目标设置，**禁止**全局 `include_directories`、`add_compile_options`、`link_libraries`。
- `third_party/`、`examples/` 各自独立构建脚本，均不被 `add_subdirectory` 引入。

**预编译头（PCH）**：`galaxy_core` 是唯一生成 PCH 的模块（`src/core/galaxy_core_pch.hpp`），其余模块 `target_precompile_headers(... REUSE_FROM galaxy_core)`。只放第三方依赖头文件与稳定公共基础头，业务模块头文件禁止加入。PCH 要求所有消费方同一 C++ 标准——这是 §1.6.2 固定第三方库 `-DCMAKE_CXX_STANDARD=17` 的原因。

#### 9.2.3 完整编译指南（唯一命令出处）

本节是本项目的**唯一编译命令出处**，覆盖从零到可运行服务的全部步骤。构建目录与安装前缀均为命令行参数，文档只约定命名。

**第 0 步：确认工具链**

- CMake ≥ 3.20、Ninja ≥ 1.11、C++ 编译器（版本下限见 9.2.1，实测环境见 §9.3.1）。
- Linux 需 `tclsh`（SQLite3 生成 amalgamation）；Windows 需 MSYS2 UCRT64 环境 + `perl` + `tcl`（见 §9.3.3）。

**第 1 步：取源码与子模块**

```bash
git clone <仓库地址> && cd GalaxyFramework
git submodule update --init --recursive   # Boost 为 superproject，必须带 --recursive
```

若仓库内已含 `third_party/install/release/` 产物集，可跳过子模块直接构建主工程（见 §1.2.2）。

**第 2 步：构建第三方库（阶段零，独立 CMake 项目，必须最先执行）**

```bash
cmake -G Ninja -B third_party/build-release -S third_party \
      -DCMAKE_BUILD_TYPE=Release \
      -DGALAXY_THIRDPARTY_BUILD_JOBS=4
cmake --build third_party/build-release -j
```

- **`-G Ninja`**：显式指定单配置生成器。CMake 脚本不硬编码生成器，未指定时用 CMake 自身默认值（Windows 上可能是 Visual Studio），故建议显式给出；也可写 `-G "Unix Makefiles"`。
- **`-DGALAXY_THIRDPARTY_BUILD_JOBS=N`**：OpenSSL 内部裸 `make` 的并行度（当前仅 OpenSSL 使用）。默认取逻辑 CPU 数（`ProcessorCount`，检测失败兜底 2）。**内存受限机器必须显式调小**：它控制 OpenSSL 数千个编译单元的并发，跑满会在 Windows 上触发 `cc1.exe: out of memory`、`cannot execute 'as.exe': CreateProcess`、`Win32 error 1455 (ERROR_COMMITMENT_LIMIT)`。取 `2`/`4` 稳妥，`0` 为串行（最慢但最保险）。
  > 顶层 `cmake --build -jN` 只限制 Ninja，传不到 ExternalProject 内部的 `make`——两个库各自是一条形边，Ninja 只跑一次 BUILD_COMMAND，故**两层并行度互相独立**，只调顶层 `-j` 无效。
- **`-DCMAKE_BUILD_TYPE`**：`Debug` / `Release`，未指定时兜底 `Release`。

需要第三方库源码级调试时（`USE_DEBUG_3RD=ON`），再同样构建一份 `-DCMAKE_BUILD_TYPE=Debug`。

配置阶段会打印每个库的产物集检测结果：全部 `product set complete, skipping` 即齐备；出现 `missing: ...` 则会自动构建该库。

> **Windows / 内存受限环境**建议按 target 逐个构建，便于定位失败点并对特定库调整并行度（完整清单见 `test-step1.md`）：
>
> ```bash
> cmake --build third_party/build-release --target zlib          -j4
> cmake --build third_party/build-release --target abseil-cpp    -j4
> cmake --build third_party/build-release --target protobuf      -j4
> cmake --build third_party/build-release --target nlohmann_json -j4
> cmake --build third_party/build-release --target boost         -j4
> cmake --build third_party/build-release --target openssl       -j2   # 内存敏感
> cmake --build third_party/build-release --target sqlite3       -j4
> cmake --build third_party/build-release --target libbcrypt     -j4
> cmake --build third_party/build-release --target luajit        -j4
> cmake --build third_party/build-release --target quickjs       -j4
> ```

单个库需要彻底重来时（改了构建参数、产物不对），用 `FORCE_REBUILD_{库名}` 三步命令，见 §1.3.2。

**第 3 步：构建主工程（阶段一）**

```bash
cmake -G Ninja -B build-release -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
```

- Debug 同理（`-B build-debug -DCMAKE_BUILD_TYPE=Debug`）。Debug 默认开 ASAN/UBSAN，内存峰值显著高于 Release，内存受限环境降到 `-j2`。
- 可选开关：`USE_DEBUG_3RD`（见 9.2.6）、`GALAXY_ENABLE_WS`、`GALAXY_ENABLE_LUA`、`GALAXY_ENABLE_TS`、`GALAXY_ENABLE_TSAN`（见 9.2.1）。
- 若未执行第 2 步，配置阶段会报「请先执行 third_party 构建」。

**第 4 步：安装主工程（阶段二）**

```bash
cmake --install build-release --prefix install-release
# 产物：install-release/{平台}-{架构}-{编译器}/galaxy_server
```

只安装 `galaxy_server`，**不安装任何插件**（见 9.1.4）。

**第 5 步：构建并安装 C++ 插件（独立 CMake 项目）**

```bash
cmake -G Ninja -B examples/build-release/sample_cpp_plugin \
      -S examples/sample_cpp_plugin -DCMAKE_BUILD_TYPE=Release
cmake --build examples/build-release/sample_cpp_plugin -j
cmake --install examples/build-release/sample_cpp_plugin --prefix examples/install-release
# 产物：examples/install-release/sample_cpp_plugin/{平台}-{架构}-{编译器}/plugins/sample_cpp_plugin<suffix>
```

多个 demo 共享同一个 `install-release/` 前缀，内部按 `{demo名}/{三元组}/` 隔离，互不干扰。

**第 6 步：准备运行时目录**

`config/`、`data/`、`logs/` 不是安装产物，需自行准备（`data/`、`logs/` 运行时也会自动生成）：

```bash
cd install-release/{平台}-{架构}-{编译器}
mkdir -p config data logs plugins
cp <仓库根>/examples/install-release/sample_cpp_plugin/{平台}-{架构}-{编译器}/plugins/* plugins/
echo '{}' > config/server.json
```

- **`config/server.json` 必须存在**，否则抛 `ConfigError("config file not found: ...")` 并退出；默认路径为相对当前工作目录的 `config/server.json`，可用 `--config <path>` 或 `-c <path>` 指定其他路径。
- **所有字段都有默认值**（`load_config()` 先取 `default_config()` 再用 JSON 覆盖），故最小配置 `{}` 即可启动。
- 默认 `logic.path` 为 `"plugins/sample_cpp_plugin" GALAXY_PLUGIN_SUFFIX`，相对可执行文件目录解析，因此插件放在同级 `plugins/` 下即可零配置加载（见 §9.5.6）。

**第 7 步：运行**

```bash
cd install-release/{平台}-{架构}-{编译器}
./galaxy_server
```

**重建第三方产物集**（换机器、升级库版本、或产物集不可用时）：执行第 1、2 步，然后按 §9.3.5 采集环境快照、生成产物指纹，一并随仓库提交：

```bash
find third_party/install/release -type f -print0 | sort -z | xargs -0 sha256sum \
  > third_party/install/release.SHA256
```

他人在自己机器上跑一遍采集脚本逐项比对，即可判断能否直接复用产物集，无需反复询问编译器与 glibc 版本。

#### 9.2.4 编译选项、C++ 标准与消毒器

- **C++ 标准**：严格 C++17，禁用 C++20 及以上特性。由顶层 `CMAKE_CXX_STANDARD 17` + `STANDARD_REQUIRED ON` + `EXTENSIONS OFF` 设置，并经 `galaxy_common` 的 `target_compile_features(cxx_std_17)` 传递——**不在编译选项里重复传 `-std=c++17`**。

**编译选项**（全部挂在 `galaxy_common` INTERFACE 库上）：

| 编译器 | 选项 |
|---|---|
| GCC / Clang / MinGW | `-Wall -Wextra -Wpedantic -Werror`、`-fstack-protector-strong`、`-D_FORTIFY_SOURCE=2`（仅非 Debug）、`BOOST_ASIO_NO_EXCEPTIONS` |
| Unix 补充 | `-fPIC` |
| MinGW 补充 | `-D_FILE_OFFSET_BITS=64`、链接 `-shared-libgcc` |
| MSVC | `/W4 /WX /GS /DYNAMICBASE /NXCOMPAT` |

`-Werror` 对框架核心代码强制，第三方依赖目录豁免。`-D_FORTIFY_SOURCE=2` 需优化支持、与 Debug 的 `-O0` + ASAN 冲突，故用 `$<NOT:$<CONFIG:Debug>>` 控制。MinGW 只传 `-shared-libgcc`（GCC 无 `-shared-libstdc++` 选项；共享 libgcc 是插件 DLL 异常跨边界传播所必需）。

**构建类型**：官方四种（`Debug`、`Release`、`RelWithDebInfo`、`MinSizeRel`），禁止自定义；当前实现 Debug / Release，其余配置阶段 `FATAL_ERROR`。未指定时兜底 Release。Linux/macOS 启用安装 RPATH。Debug 额外定义 `GALAXY_DEBUG_BUILD`（经 `$<$<CONFIG:Debug>:GALAXY_DEBUG_BUILD>` 附加到 `galaxy_common`）。

**消毒器**：

- **Debug 默认开 ASAN + UBSAN**，其他构建类型强制关闭；编译与链接两侧都要带 `-fsanitize=address,undefined`，由顶层统一配置，禁止各模块自行修改。
- **TSAN** 用 `GALAXY_ENABLE_TSAN` 单独开启，**仅允许 Release**（-O0 下误报过多），与 Debug 的 ASAN/UBSAN 互斥，配置阶段校验。TSAN 构建额外加 `-Wno-error=tsan`：GCC 13 的 `libstdc++` 在 `<atomic>` 用 `atomic_thread_fence`，TSAN 不建模，`-Wtsan` 会在 `-Werror` 下中断编译；降级为警告后真实竞争仍由 TSAN 运行时报告。

#### 9.2.5 生成头与导出宏约定

- **版本号**：`GALAXY_VERSION_MAJOR/MINOR/PATCH` 在顶层定义，经 `configure_file` 生成 `galaxy_version.h`，**禁止源码硬编码版本号**。版本规则见 9.4。
- **导出宏**：生成头 `galaxy_export.h` 提供 `GALAXY_API`（对外接口）与 `GALAXY_LOCAL`（内部实现）；Windows 对应 `__declspec(dllexport/import)`，Linux/macOS 对应 `__attribute__((visibility("default"/"hidden")))`。**禁止各模块自行定义导出宏**。`enum` 一律不加（见 §9.5.4）。按 §9.2.2 框架模块均为静态库（`STATIC`），Windows 下静态链接无需导出/导入修饰，`GALAXY_API` 在未定义 `GALAXY_SHARED` 时展开为空（避免静态库目标文件中的 `__declspec(dllexport)` 把框架符号写入 `galaxy_server.exe` 的 PE 导出表，见 §1.7 与验收项 E-21）；仅当实际构建 DLL 时定义 `GALAXY_SHARED`（产出方另定义 `GALAXY_EXPORTS`）才启用 `__declspec(dllexport/import)`。Linux/macOS 仍为 `__attribute__((visibility("default"/"hidden")))`。
- **C 插件 SDK 例外**：`sdk/sdk-cpp/galaxy_plugin.h` 的 `GALAXY_PLUGIN_EXPORT` 属 C 插件 ABI 契约（§6.7 契约 7），框架核心模块不得使用。
- **特性开关**：生成头 `galaxy_config.h` 经 `#cmakedefine` 把 `GALAXY_ENABLE_WS`、`GALAXY_ENABLE_LUA`、`GALAXY_ENABLE_TS` 物化为编译期宏，并写入 `GALAXY_PLUGIN_SUFFIX`（来自 `CMAKE_SHARED_MODULE_SUFFIX`，见 §9.5.6）；**禁止在源码中硬编码特性开关**。
- `GALAXY_DEBUG_BUILD` 不在 `galaxy_config.h` 中——它依赖构建类型，而 `configure_file` 产不出按配置变化的头，故走生成器表达式（见 9.2.4）。

#### 9.2.6 第三方库链接配置策略

第三方库全为静态库（仅头文件库除外），Debug 版本体积巨大。主工程的 `CMAKE_BUILD_TYPE` 与实际链接的第三方库构建类型通过 `USE_DEBUG_3RD` **解耦**：该开关默认 `OFF`，使新环境拉取后默认链接 Release 库。

**链接配置变量 `GALAXY_3RDPARTY_CONFIG`**（取值 `release` / `debug`）推导规则：

- `CMAKE_BUILD_TYPE=Release` → 恒为 `release`（不受开关影响，确保发布 ABI 安全与性能）。
- `CMAKE_BUILD_TYPE=Debug` + `USE_DEBUG_3RD=ON` → `debug`（含完整符号，可进库源码调试）。
- `CMAKE_BUILD_TYPE=Debug` + `USE_DEBUG_3RD=OFF`（默认）→ `release`。

**实现机制**：

1. **路径变量选安装树**：把 `${GALAXY_3RDPARTY_CONFIG}` 拼入 `CMAKE_PREFIX_PATH`（见 §1.4），IMPORTED 目标自带对应构建类型的 `IMPORTED_LOCATION`，无需为 abseil 的 93 个目标逐个设置。
2. **全局配置映射**：`Debug` + `USE_DEBUG_3RD=OFF` 时设 `CMAKE_MAP_IMPORTED_CONFIG_DEBUG Release`，一行覆盖全部 IMPORTED 目标，使其重映射到 `IMPORTED_LOCATION_RELEASE`。**仅此场景设置**。
3. **无 CMake config 的库**（zlib/sqlite3/openssl/luajit/quickjs/libbcrypt）：`find_library` 在已含选定安装树的 `CMAKE_PREFIX_PATH` 搜索；创建 IMPORTED 目标时**必须用配置特定的 location**（`IMPORTED_LOCATION_RELEASE` / `IMPORTED_LOCATION_DEBUG` 并设 `IMPORTED_CONFIGURATIONS`）——用无后缀的 `IMPORTED_LOCATION` 会在全局 MAP 生效时报「IMPORTED_LOCATION not set for imported target configuration Debug」。
4. **仅头文件库**（boost/nlohmann_json）：前缀恒为 `release/`，不受开关影响。
5. **禁止**：用 `$<CONFIG>` 生成器表达式拼库路径；手动 `add_definitions(-D_DEBUG)`；逐目标设 `MAP_IMPORTED_CONFIG`（用全局变量替代）。

**研发工作流**：

下表只列该场景相对 §9.2.3 第 3 步**额外/改动的那个参数**，完整命令见 §9.2.3：

| 阶段 | 附加参数 | 主工程 | 链接的第三方库 | 前置条件 |
| :--- | :--- | :--- | :--- | :--- |
| 前期开发（默认） | `-DUSE_DEBUG_3RD=OFF` | Debug | Release | 已构建 Release 产物 |
| 后期源码调试 | `-DUSE_DEBUG_3RD=ON` | Debug | Debug | 已构建 Debug 产物 |
| 正式发版 | 无需该开关（传了也无效） | Release | Release | 已构建 Release 产物 |

前期可删除 `third_party/install/debug/` 省磁盘（该树永不被访问，不存在也不报错）；需源码调试时先重建 Debug 产物再切 `USE_DEBUG_3RD=ON`。

> **已知折中**：`USE_DEBUG_3RD=OFF` 时主工程 Debug 单元不定义 `NDEBUG`（`assert` 激活）而 Release 第三方库以 `-DNDEBUG` 编译。这是该模式的固有折中——`NDEBUG` 不改变 ABI 布局，abseil/protobuf/openssl 用自身错误处理而非 `assert`。缓解：黑盒验收须含跨接口传递较大 `std::string`/`std::vector` 的用例作为冒烟门禁。

Linux/GCC 下 `libstdc++` 恒为共享运行时，无 CRT 二分风险；MinGW 靠 `-shared-libgcc` + 默认共享 libstdc++ 保持一致。

#### 9.2.7 验收测试与构建的关系

框架不设白盒单元测试，验收靠两类手段（用例清单见 `功能验收测试方案.md`）：

- **黑盒测试（B 类）**：`tests/blackbox/` 下 `test_<章节号>_<功能简称>.py`，仅用 Python 标准库，经 TCP/TLS 与手写 WebSocket 帧连接**已安装的** `galaxy_server`，校验响应帧与数据库状态。每脚本独立可执行（自带 `record()` 与 `main()`），打印 `Summary` 并以退出码 `0`/`1` 表示结果，**不经 CTest、不经 CMake 编译**。测试插件 `examples/test_plugin/` 提供内部行为的可观测入口。
- **代码审查（CR 类）**：人工对照方案书技术路线（线程模型、strand 隔离、数据结构、钩子机制等）验证实现合规性。

因此 `tests/` 不是 CMake 工程：主工程不 `add_subdirectory(tests)`、无 `enable_testing()`、无 `add_test()`。黑盒脚本不随 SDK 发布。

### 9.3 编译环境与兼容性

本节记录**经实测确认**的编译环境。仓库中不存在对应平台三元组的产物集，即视为该平台未验证、不在支持范围。

#### 9.3.1 已验证的编译环境

| 操作系统 | 版本 | 编译器 | 编译器版本 | C 运行时 | 平台三元组 |
|---|---|---|---|---|---|
| Linux | Ubuntu 24.04.x LTS (noble) | GCC（系统默认） | 13.3.0（Ubuntu 13.3.0-6ubuntu2~24.04.1） | glibc 2.39 | `linux-x64-gcc` |
| Windows | Windows 10/11 x64 | MinGW-w64 GCC（MSYS2 UCRT64） | 16.2.0（Rev3, Built by MSYS2 project） | UCRT | `windows-x64-mingw` |

macOS 与 MSVC 目前**未验证、不在支持范围**：仓库中没有 `macos-*-clang` 或 `windows-x64-msvc` 产物集，也从未做过全量构建与回归。

**Linux 证据来源**（从仓库内产物集反推）：

- 各静态库与 `protoc` 的 `.comment` 段均为 `GCC: (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0`。
- `protoc-35.1.0` 的动态符号版本需求上限为 `GLIBC_2.38` 与 `GLIBCXX_3.4.32`。
- 实测：Ubuntu 22.04（glibc 2.35 / libstdc++ GCC 11.4）执行该 protoc 直接失败于 `version 'GLIBC_2.38' not found` 与 `version 'GLIBCXX_3.4.32' not found`。
- 产物集目录为 `install/release/<lib>/linux-x64-gcc/`。

**Windows 证据来源**：产物集 `.a`/`.exe` 内含 `GCC: (Rev3, Built by MSYS2 project) 16.2.0`；`protoc.exe` 依赖 `api-ms-win-crt-*.dll`（UCRT）、`libgcc_s_seh-1.dll`（SEH 异常模型）、`libwinpthread-1.dll`（POSIX 线程模型），与 `test-step1.md` 的 UCRT64 要求吻合。

**Windows 工具链实测快照**（开发者在 UCRT64 终端实测汇报）：

| 组件 | 实测值 |
|---|---|
| MSYS2 运行时 | `3.6.10-da84778c.x86_64` |
| GCC | `16.2.0`（`gcc -dumpmachine` = `x86_64-w64-mingw32`），包 `mingw-w64-ucrt-x86_64-gcc 16.2.0-3` |
| UCRT 运行时 | `mingw-w64-ucrt-x86_64-crt 14.0.0.r375.g9c1abbbf5-1` |
| CMake | `4.4.3`（`/ucrt64/bin/cmake`，包 `mingw-w64-ucrt-x86_64-cmake 4.4.3-2`） |
| Ninja | `1.13.2`（包 `mingw-w64-ucrt-x86_64-ninja 1.13.2-1`） |
| dlfcn（QuickJS 用） | `mingw-w64-ucrt-x86_64-dlfcn 1.4.2-1` |
| perl（OpenSSL 用） | `5.42.3-1` |
| tcl（SQLite3 用） | `8.6.12-3` |
| 主工程生成器 | Ninja（单配置） |
| Python（仅黑盒测试） | 尚未使用，暂无实测版本 |
| Debug 产物集 | 从未构建（仓库内只有 `release/` 树） |

> Linux 侧的 CMake / Ninja 版本无法从产物集反推，须在下次重建产物集时按 9.3.5 记录；当前 Linux 记录中只有编译器与 C/C++ 运行时是硬证据。

#### 9.3.2 运行机最低要求

- **glibc ≥ 2.38；libstdc++ ≥ `GLIBCXX_3.4.32`**（GCC ≥ 13.2 的运行时）。低于此基线的发行版——**Ubuntu 22.04 及更早、Debian 12 及更早、CentOS/RHEL 全系**——**无法直接使用仓库内的 Linux 产物集**，只能本地重建（流程见 §9.2.3 第 2 步）。这是外部开发者「拿到源码编不起来」的根因。
- 架构：官方支持 x86_64 与 arm64；`arm64` 目前无产物集，属「可构建但未提供产物」。
- Windows：Windows 10 x64 及以上；运行时 DLL（`libgcc_s_seh-1.dll`、`libstdc++-6.dll`、`libwinpthread-1.dll`）随 MinGW 工具链分发，部署时需一并提供或静态化。

#### 9.3.3 构建工具要求

| 工具 | 版本要求 | 用途 | 备注 |
|---|---|---|---|
| CMake | ≥ 3.20 | third_party 与主工程 | Windows 必须为 `/ucrt64/bin/cmake`，**不能**是 MSYS 的 `/usr/bin/cmake`（后者会去找 MSYS 的 gcc，产物错误依赖 MSYS 运行时） |
| Ninja | ≥ 1.11（推荐 1.13.2） | 单配置生成器 | 也可 Unix Makefiles |
| C/C++ 编译器 | 见 9.3.1 | 编译 | 配置期硬校验下限（见 9.2.1） |
| perl | 可用即可（实测 5.42.3） | OpenSSL `Configure` | MSYS2：`pacman -S perl` |
| tclsh | Tcl ≥ 8.5（实测 8.6.12） | SQLite3 生成 amalgamation | MSYS2：`pacman -S tcl` |
| git | 可用即可 | 拉取子模块 | |
| python3 | ≥ 3.8 | 黑盒验收脚本 | 仅测试需要 |

**Windows 专属约束**：MSYS2 **UCRT64** 环境，需安装 `mingw-w64-ucrt-x86_64-toolchain`、`-cmake`、`-ninja`、`-dlfcn`、`perl`、`tcl`；全程在同一 UCRT64 终端操作（不与 MINGW64 混用）；禁用基于 MSVCRT 的 MinGW、禁用 win32 线程模型、异常模型 SEH。详细步骤见 `test-step1.md`。

#### 9.3.4 工具链版本漂移与锁定

- **Linux**：Ubuntu 24.04 的 GCC 会在小版本内漂移（13.3.0 → 13.3.x），ABI 兼容，但产物集一旦重建即需重新记录环境。
- **Windows**：MSYS2 为滚动发行，GCC 大版本会跳变（当前 16.2.0），跨大版本重建的产物**不保证与旧产物 ABI 兼容**。
- **强制要求**：每次重建产物集时，把环境快照写入 `third_party/install/ENVIRONMENT-<三元组>.md` 并随仓库提交，同时生成产物指纹（采集脚本见下，构建命令见 §9.2.3）。

#### 9.3.5 环境记录规范

每次重建第三方产物集，必须记录以下 11 项（缺一不可）：

1. **记录日期 + 产物集标识**（如 `2026-09-17 / linux-x64-gcc / rev-1`）
2. **操作系统**：发行版 + 版本 + `uname -r`
3. **C 运行时**：Linux `ldd --version`；Windows `pacman -Q mingw-w64-ucrt-x86_64-crt`
4. **C++ 运行时**：`strings /usr/lib/x86_64-linux-gnu/libstdc++.so.6 | grep -oE 'GLIBCXX_[0-9.]+' | sort -uV | tail -1`
5. **编译器**：`gcc --version` 首行完整字符串 + `gcc -dumpmachine`
6. **构建工具**：`cmake --version`、`ninja --version`、`make --version`
7. **辅助工具**：`perl --version`、`echo 'puts [info patchlevel]' | tclsh`、`git --version`、`python3 --version`
8. **平台三元组**：`GALAXY_PLATFORM_TRIPLE`（构建日志首行会打印）
9. **10 个第三方库的实测版本**
10. **关键 CMake 参数**：`CMAKE_BUILD_TYPE`、`GALAXY_THIRD_PARTY_INSTALL_ROOT`、`USE_DEBUG_3RD`、`GALAXY_THIRDPARTY_BUILD_JOBS`
11. **产物集指纹与验证结论**：产物树 SHA-256 清单 + 「主工程 Debug/Release 构建通过 + 黑盒脚本全绿」

**Linux 一键采集脚本**

```bash
{
  echo "date: $(date -Iseconds)"
  echo "os: $(. /etc/os-release; echo "$PRETTY_NAME")"
  echo "kernel: $(uname -r)"
  echo "triplet: linux-$(uname -m | sed 's/x86_64/x64/;s/aarch64/arm64/')-gcc"
  echo "gcc: $(gcc --version | head -1)"
  echo "gcc_target: $(gcc -dumpmachine)"
  echo "glibc: $(ldd --version | head -1)"
  echo "glibcxx: $(strings /usr/lib/x86_64-linux-gnu/libstdc++.so.6 | grep -oE 'GLIBCXX_[0-9.]+' | sort -uV | tail -1)"
  echo "cmake: $(cmake --version | head -1)"
  echo "ninja: $(ninja --version)"
  echo "perl: $(perl --version | sed -n '2p')"
  echo "tcl: $(echo 'puts [info patchlevel]' | tclsh)"
  echo "python3: $(python3 --version)"
} | tee third_party/install/ENVIRONMENT-linux-x64-gcc.md
```

**Windows 一键采集脚本**（MSYS2 UCRT64 终端）

```bash
{
  echo "date: $(date -Iseconds)"
  echo "windows: $(cmd //c ver 2>/dev/null | tr -d '\r')"
  echo "msys2: $(uname -r)"
  echo "triplet: windows-x64-mingw"
  echo "gcc: $(gcc --version | head -1)"
  echo "gcc_target: $(gcc -dumpmachine)"
  echo "cmake: $(cmake --version | head -1)  ($(which cmake))"
  echo "ninja: $(ninja --version)"
  echo "ucrt: $(pacman -Q mingw-w64-ucrt-x86_64-crt 2>/dev/null)"
  echo "pkgs:"; pacman -Q mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
        mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-dlfcn perl tcl
  echo "perl: $(perl --version | sed -n '2p')"
  echo "tcl: $(echo 'puts [info patchlevel]' | tclsh)"
} | tee third_party/install/ENVIRONMENT-windows-x64-mingw.md
```

### 9.4 版本号规则

- 语义化版本 `主版本.次版本.修订号`。主版本号变更表示 ABI 不兼容。SDK 与框架版本号强绑定。插件初始化时校验主版本号。

### 9.5 跨平台编码规范

#### 9.5.1 平台判断与条件编译

- 平台判断必须用标准编译器宏：`_WIN32`（Windows）、`__linux__`（Linux）、`__APPLE__`（macOS），禁止非标准宏。
- 平台条件编译**只允许出现在平台适配层与 CMake 配置中**，核心业务代码内不允许出现平台相关 `#ifdef`。平台知识优先落到 CMake/生成头（如 `GALAXY_PLUGIN_SUFFIX`，见 §9.5.6）。
- 功能开关类条件编译必须走 CMake 生成头宏（见 §9.2.5），禁止代码中手动定义。

#### 9.5.2 平台适配层架构

所有 POSIX 专属、Win32 专属的系统调用不得出现在 `src/` 核心业务模块中，必须收敛到 `src/core/utils/platform/` 适配层；上层只调适配层接口。

- **进程信号处理**收敛于适配层，上层只接收标准化的「退出请求」回调。
- **网络错误码统一抽象**：由适配层转换为框架标准错误枚举，禁止业务代码直接调 `WSAGetLastError` 或访问 `errno`。
- **平台专属头文件**只在适配层内包含，不外泄到业务代码。

**适配层内的三处 MinGW 陷阱**（Linux 侧静默通过、Windows 侧报 `-Werror` 才暴露，`platform.cpp` 为典型）：

1. **`#pragma comment(lib, ...)` 必须限定 MSVC**：GCC/MinGW 无 auto-link，遇该 pragma 报 `[-Wunknown-pragmas]`，`-Werror` 下编译失败。须用 `#if defined(_MSC_VER)` 包裹；MinGW 侧改由 CMake 的 `if(MINGW)` 分支链接系统库（见 §1.6.4）。
2. **Winsock 没有 `WSAEPIPE`**：`EPIPE` 是 POSIX 概念（Windows 亦无 `SIGPIPE`），语义最接近的是 `WSAESHUTDOWN`（10058），`map_socket_error()` 的 Windows 分支用它映射，使 `NetError::BrokenPipe` 在 Windows 上仍可达。
3. **`_kbhit` / `_getch` 需要 `<conio.h>`**：这两个控制台轮询函数是 MinGW/MSVC 的 `<conio.h>` 专有声明，不属于 `<windows.h>` 或 `<io.h>`。

#### 9.5.3 MinGW 专属约束

- 线程模型必须 POSIX，**禁用 `win32` 线程模型**。
- **运行时必须 UCRT**，禁用基于 MSVCRT 的 MinGW。
- 运行库统一动态链接（`-shared-libgcc`），避免内存跨边界释放，并保证插件 DLL 内抛出、宿主内捕获的异常经共享 unwinder 传播。不存在 `-shared-libstdc++` 选项（见 9.2.4）。
- 异常模型统一 SEH（64 位）。
- 禁止 MSVC 专属的 `#pragma comment(lib, ...)`（须用 `#if defined(_MSC_VER)` 限定，原因见 §9.5.2）。
- 核心代码必须同时兼容 MSVC 与 MinGW-w64，禁止依赖编译器专属非标准扩展。

#### 9.5.4 整型与枚举宽度

- 跨 ABI 边界与序列化边界（网络帧、插件接口、持久化格式）的整型必须用固定宽度类型（`int32_t`、`uint64_t`、`size_t` 等），禁止假设 `int`、`long` 的字节长度。进程内普通计数与状态码允许用 `int`（如 `include/galaxy/types.h` 的 `state`/`code`/`status`）。
- 出现在**线上帧与协议**中的枚举必须显式指定底层宽度（`uint8_t` / `uint32_t`，如 `SerializationType : uint8_t`、`SortOrder : uint8_t`）；内部枚举用 `int`（如 `Level : int`、`RoomState : int`）即可。
- 结构体对齐统一用 `#pragma pack` 标准语法（C 插件 ABI 契约为 8 字节自然对齐）。
- 函数调用约定仅允许在 C 插件 ABI 接口处用 `GALAXY_CDECL` 宏，核心代码不得出现调用约定关键字。
- **枚举声明一律不加 `GALAXY_API`**：GCC/MinGW 仅对函数、变量、类/结构体支持 `__declspec(dllexport)`，用在 `enum` 上会产生 `[-Wattributes]` 警告、`-Werror` 下编译失败（MSVC 同）；Linux 分支 GCC 对该属性静默忽略，故只在 Windows 暴露。且 `enum` 是纯类型声明、不产生符号，本就没有可导出之物。`class` / `struct` / 自由函数仍照常使用。

#### 9.5.5 文件系统与路径规范

所有路径操作统一用 `std::filesystem`，禁止硬编码路径分隔符。配置、数据、日志目录均通过配置项传入，禁止硬编码绝对路径。

#### 9.5.6 插件动态库后缀必须平台化

`logic.path` 默认值原先在 `config_loader.hpp` 中硬编码为 `"plugins/sample_cpp_plugin.so"`——该值在 Windows 上不可能存在（MODULE 库后缀为 `.dll`），而 `logic.type` 默认 `"cpp"`、加载失败即 `LOG_FATAL` 终止启动，导致**框架在 Windows 上装好后开箱即无法启动**。修正方式：

1. CMake 把 `CMAKE_SHARED_MODULE_SUFFIX`（Linux/macOS `.so`、Windows `.dll`）写入生成头 `galaxy_config.h` 的 `GALAXY_PLUGIN_SUFFIX`（见 §9.2.5）。
2. 源码用字符串字面量拼接 `"plugins/sample_cpp_plugin" GALAXY_PLUGIN_SUFFIX`。

平台知识留在 CMake/生成头，核心代码不出现平台 `#ifdef`。

#### 9.5.7 编码与其他

- 所有源码文件、配置文件、脚本文件统一 UTF-8 无 BOM 编码。
