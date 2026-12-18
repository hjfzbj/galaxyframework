# GalaxyFramework - top-level CMake build.
#
# Implements section 9.2 "CMake layered build specification" of
# server_design.md. Only this file holds global configuration: minimum CMake
# version, project name, C++ standard, global compile options, subdirectory
# additions. Every module under src/ owns its own CMakeLists.txt and is built
# as a STATIC library with the `galaxy_` prefix. The final executable
# `galaxy_server` links those module libraries and carries no business source
# files of its own.
#
# Two-phase build (section 1.2): third_party/ must be built first, then this
# main project locates the installed artifacts via CMAKE_PREFIX_PATH.

cmake_minimum_required(VERSION 3.20)

project(GalaxyFramework CXX)

# -----------------------------------------------------------------------------
# C++17 standard. Hard boundary: no C++20 features allowed (section 9.2).
# Extensions off so only standard C++ is accepted.
# -----------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# -----------------------------------------------------------------------------
# Compiler minimum version enforcement (section 9.3). The framework officially
# supports the minimum versions documented in server_design.md section 9.3; older
# compilers are rejected at configure time with a targeted error rather than
# failing later with cryptic C++17 / library errors.
#   GCC / MinGW-w64 GCC : 8.1+   (MinGW reports CMAKE_CXX_COMPILER_ID "GNU")
#   Clang               : 10+
#   Apple Clang         : 12+
#   MSVC                : 2019 (v142, _MSC_VER>=1920 -> VERSION>=19.20)+
# Higher same-family versions are downward-compatible (section 9.3) and pass
# this check; only versions below the floor are rejected.
# -----------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 8.1)
        message(FATAL_ERROR
            "GCC ${CMAKE_CXX_COMPILER_VERSION} is too old (section 9.3). "
            "Minimum supported GCC is 8.1; recommended 14.x/15.x.")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 10)
        message(FATAL_ERROR
            "Clang ${CMAKE_CXX_COMPILER_VERSION} is too old (section 9.3). "
            "Minimum supported Clang is 10; recommended 18.x/19.x.")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12)
        message(FATAL_ERROR
            "Apple Clang ${CMAKE_CXX_COMPILER_VERSION} is too old (section 9.3). "
            "Minimum supported Apple Clang is 12; recommended 16+.")
    endif()
elseif(MSVC)
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19.20)
        message(FATAL_ERROR
            "MSVC ${CMAKE_CXX_COMPILER_VERSION} is too old (section 9.3). "
            "Minimum supported MSVC is 2019 (v142, _MSC_VER>=1920); "
            "recommended 2022 (v143).")
    endif()
endif()

# -----------------------------------------------------------------------------
# Build options (section 9.2). Changing an option auto-triggers recompile.
# -----------------------------------------------------------------------------
option(GALAXY_ENABLE_WS    "Enable WebSocket support"         ON)
option(GALAXY_ENABLE_LUA   "Enable Lua script host"           ON)
option(GALAXY_ENABLE_TS    "Enable TypeScript script host"    ON)
# NOTE: there is deliberately no GALAXY_BUILD_TESTS option. Per the acceptance
# test plan (功能验收测试方案.md, see docs/), the framework is validated by
# black-box tests (tests/blackbox/, standalone Python scripts driven over
# TCP/TLS/WebSocket) plus code review — white-box C++ unit tests were dropped.
# tests/ therefore contains no CMake project and is never added to this build.
# ThreadSanitizer build (for E-09/E-22 data-race detection). Mutually
# exclusive with the Debug ASAN+UBSAN convention: TSAN must be used with
# Release (TSAN under -O0 produces excessive false positives). Configure
# with: cmake -B build-tsan -DCMAKE_BUILD_TYPE=Release -DGALAXY_ENABLE_TSAN=ON
option(GALAXY_ENABLE_TSAN  "Enable ThreadSanitizer (Release-only, exclusive with ASAN)" OFF)
# Section 9 third-party linking config strategy: when the main project is built
# as Debug, this switch selects whether Debug or Release third-party static
# libraries are linked. OFF (default) links Release third-party libs (saves
# disk and link time during early development); ON links Debug third-party libs
# (full symbols, source-level debugging into third-party code). Has no effect
# when CMAKE_BUILD_TYPE=Release — Release main always links Release third-party.
option(USE_DEBUG_3RD "Link debug third-party static libs in Debug main build" OFF)

# -----------------------------------------------------------------------------
# Build configuration (section 9.1/9.2: single-config generator).
#
# This project uses a single-config generator (Ninja, Unix Makefiles): each
# build type corresponds to an independent build directory (build-debug/ or
# build-release/), selected via -DCMAKE_BUILD_TYPE=Debug|Release on the
# command line. Multi-config generators (Ninja Multi-Config, MSVC) are future
# work and must not conflict with this single-config implementation
# (section 9.2).
#
# Only Debug and Release are currently implemented (section 9.2); RelWithDebInfo
# and MinSizeRel are future work. Build type defaults to Release when unset.
# -----------------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release)
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR
        "Unsupported CMAKE_BUILD_TYPE='${CMAKE_BUILD_TYPE}'. "
        "Only Debug and Release are currently implemented; "
        "RelWithDebInfo / MinSizeRel will be supported later.")
endif()

# -----------------------------------------------------------------------------
# Third-party linking config derivation (section 9 "第三方库链接配置策略").
#
# GALAXY_3RDPARTY_CONFIG selects which install tree (release/ or debug/)
# third-party libraries are consumed from. It is DECOUPLED from the main
# project's own CMAKE_BUILD_TYPE: a Debug main build may link either Release
# third-party libs (USE_DEBUG_3RD=OFF, the default) or Debug third-party libs
# (USE_DEBUG_3RD=ON); a Release main build always links Release third-party
# libs regardless of the switch.
#
# Derivation rules (section 9):
#   CMAKE_BUILD_TYPE=Release                 -> release (switch ignored)
#   CMAKE_BUILD_TYPE=Debug + USE_DEBUG_3RD=ON  -> debug
#   CMAKE_BUILD_TYPE=Debug + USE_DEBUG_3RD=OFF -> release (default)
# -----------------------------------------------------------------------------
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(GALAXY_3RDPARTY_CONFIG "release")
elseif(CMAKE_BUILD_TYPE STREQUAL "Debug")
    if(USE_DEBUG_3RD)
        set(GALAXY_3RDPARTY_CONFIG "debug")
    else()
        set(GALAXY_3RDPARTY_CONFIG "release")
    endif()
endif()
# Project-level variable: the CMAKE_BUILD_TYPE the third_party project must be
# built with to produce the GALAXY_3RDPARTY_CONFIG install tree. Used in error
# messages so users know which build type to pass when rebuilding third-party.
if(GALAXY_3RDPARTY_CONFIG STREQUAL "release")
    set(GALAXY_3RDPARTY_BUILD_TYPE "Release")
else()
    set(GALAXY_3RDPARTY_BUILD_TYPE "Debug")
endif()
message(STATUS "GalaxyFramework build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "GalaxyFramework third-party linking config: ${GALAXY_3RDPARTY_CONFIG}"
    " (USE_DEBUG_3RD=${USE_DEBUG_3RD})")

# Global IMPORTED config mapping (section 9 "全局配置映射"). When the main
# build is Debug but links Release third-party libs, set
# CMAKE_MAP_IMPORTED_CONFIG_DEBUG=Release so every find_package-provided
# IMPORTED target (abseil 93 targets, protobuf, etc.) remaps its Debug
# consumption to IMPORTED_LOCATION_RELEASE. This single line covers all
# config-aware targets; no per-target MAP_IMPORTED_CONFIG_DEBUG is needed.
# Only set in this specific scenario; otherwise leave unset so CMake uses the
# natural IMPORTED_LOCATION_<CONFIG> matching.
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT USE_DEBUG_3RD)
    set(CMAKE_MAP_IMPORTED_CONFIG_DEBUG Release)
    message(STATUS "GalaxyFramework: remapping Debug IMPORTED configs to Release")
endif()

# -----------------------------------------------------------------------------
# Platform/compiler triplet detection (section 1.2). Shared logic lives in
# cmake/GalaxyPlatform.cmake so the main project and third_party agree on the
# install prefix directory name.
# -----------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(GalaxyPlatform)
galaxy_detect_platform_triple(GALAXY_PLATFORM_TRIPLE)
message(STATUS "GalaxyFramework platform triplet: ${GALAXY_PLATFORM_TRIPLE}")

# -----------------------------------------------------------------------------
# galaxy_common: an INTERFACE library carrying the global compile options,
# definitions and position-independent-code flag. Every target in the project
# links this so options are applied per-target (section 9.2 forbids global
# add_compile_options / include_directories / link_libraries).
# -----------------------------------------------------------------------------
add_library(galaxy_common INTERFACE)

# MinGW: Boost.Asio (TCP/WebSocket) needs the Winsock libraries, and OpenSSL's
# static libcrypto additionally needs the Windows certificate/crypto APIs
# (crypt32) and registry APIs (advapi32). MSVC gets ws2_32 via the
# `#pragma comment(lib, "ws2_32.lib")` in utils/platform/platform.cpp, but GCC
# ignores `#pragma comment`, so they must be linked explicitly on MinGW.
#
# They are attached to galaxy_common — NOT to the galaxy_server executable —
# because of GNU ld's single-pass resolution: an archive is only searched
# against objects that appear BEFORE it on the link line, so a system library
# must come after every framework archive that references it.
#
# This was verified empirically with a minimal reproduction of this project's
# dependency shape (exe -> bootstrap -> service -> net -> core -> common):
#
#   attached to the executable  ->  bootstrap.a  -lws2_32  service.a  net.a  core.a
#                                   ^ emitted too early: every Winsock
#                                     reference from net/core stays unresolved
#                                     ("undefined reference to __imp_WSASend")
#   attached to galaxy_common   ->  bootstrap.a service.a net.a core.a -lcrypto
#                                   -lws2_32 -lmswsock -lcrypt32 -ladvapi32
#                                   ^ correct: after all framework archives and
#                                     after the third-party archives that need
#                                     crypt32/advapi32
#
# galaxy_common is an INTERFACE library that every module depends on, so CMake
# sorts it after all of its dependents, which is exactly what is needed here.
if(MINGW)
    target_link_libraries(galaxy_common INTERFACE
        ws2_32
        mswsock
        crypt32
        advapi32)
endif()

# Compile options split by compiler family (section 9.2).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    target_compile_options(galaxy_common INTERFACE
        -Wall -Wextra -Wpedantic -Werror
        -fstack-protector-strong)
    # _FORTIFY_SOURCE=2 requires optimisation; skip in Debug (uses -O0 + ASAN).
    # Generator expression $<NOT:$<CONFIG:Debug>> evaluates correctly under
    # single-config generators (CMAKE_BUILD_TYPE=Debug -> $<CONFIG:Debug> is 1).
    target_compile_options(galaxy_common INTERFACE
        $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>)
    # MinGW-specific extras (section 9.2).
    if(MINGW)
        target_compile_options(galaxy_common INTERFACE -D_FILE_OFFSET_BITS=64)
        # Dynamic runtime linkage to avoid cross-boundary free/malloc mismatches
        # (section 9.2). Only -shared-libgcc is passed; there is deliberately
        # NO -shared-libstdc++, because GCC has no such option — libstdc++ is
        # already linked shared by default, and the only knob is
        # -static-libstdc++ to force static. Passing -shared-libstdc++ made
        # every MinGW link fail with
        #     error: unrecognized command-line option '-shared-libstdc++'
        # Note -shared-libgcc IS a real option (it selects libgcc_s_seh-1.dll
        # over the static libgcc) and is kept: exceptions thrown inside a
        # plugin DLL and caught in the host must travel through the shared
        # unwinder, which is why dynamic libgcc matters here.
        target_link_options(galaxy_common INTERFACE -shared-libgcc)
    endif()
elseif(MSVC)
    target_compile_options(galaxy_common INTERFACE /W4 /WX /GS /DYNAMICBASE /NXCOMPAT)
else()
    message(FATAL_ERROR "Unsupported compiler: ${CMAKE_CXX_COMPILER_ID}")
endif()

# MinGW: append the Windows system libraries to CMAKE_CXX_STANDARD_LIBRARIES.
#
# This is the only mechanism CMake guarantees places libraries strictly LAST on
# the link line: <LINK_LIBRARIES> is expanded first and CMAKE_CXX_STANDARD_
# LIBRARIES is appended after it, i.e. after every target and imported archive.
#
# It is needed in addition to the galaxy_common INTERFACE entries above, because
# that placement alone proved insufficient on the real dependency graph (~14
# modules, PUBLIC/PRIVATE mixed): linking failed with unresolved Winsock and
# crypt32 symbols coming from OpenSSL's OWN archives (libssl.a / libcrypto.a),
# which means those -l entries were emitted BEFORE the OpenSSL archives and GNU
# ld had already passed them. Framework/Boost.Asio symbols resolved, OpenSSL's
# did not. A minimal reproduction could not reproduce that ordering, so relying
# on topological placement alone is unsafe.
#
# Appended (not assigned) so any value detected by CMake is preserved.
if(MINGW)
    set(CMAKE_CXX_STANDARD_LIBRARIES
        "${CMAKE_CXX_STANDARD_LIBRARIES} -lws2_32 -lmswsock -lcrypt32 -ladvapi32")
endif()

# Position-independent code for all static libraries on Linux/macOS.
if(UNIX)
    target_compile_options(galaxy_common INTERFACE -fPIC)
endif()

# Global framework define: Asio must not throw (section 1.2 Boost entry).
target_compile_definitions(galaxy_common INTERFACE BOOST_ASIO_NO_EXCEPTIONS)

# Propagate C++17 requirement through the interface.
target_compile_features(galaxy_common INTERFACE cxx_std_17)

# Framework-internal public C++ interface directory (section 9.1: include/galaxy/
# holds types.h, IGalaxyService.h, IGameLogicHost.h and is NOT shipped with the
# SDK). Exposed via galaxy_common so every module that links it can write
# #include "galaxy/types.h". This is a target_* command (section 9.2 forbids
# the global include_directories()).
target_include_directories(galaxy_common INTERFACE
    "${CMAKE_SOURCE_DIR}/include")

# -----------------------------------------------------------------------------
# Sanitizer convention (section 9.2).
#
# Debug: ASAN + UBSAN (address + undefined-behavior). Mutually exclusive
#   with TSAN. Configured via $<CONFIG:Debug> generator expression.
# TSAN:  ThreadSanitizer for data-race detection (E-09/E-22). Enabled by the
#   GALAXY_ENABLE_TSAN option, which is only valid with Release (TSAN under
#   -O0 produces excessive false positives). Both compile AND link flags must
#   carry the sanitizer flag: the runtime is needed on both sides.
# -----------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    if(GALAXY_ENABLE_TSAN)
        if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
            message(FATAL_ERROR
                "GALAXY_ENABLE_TSAN requires CMAKE_BUILD_TYPE=Release "
                "(TSAN under -O0 produces excessive false positives and is "
                "mutually exclusive with the Debug ASAN convention).")
        endif()
        # GCC 13's libstdc++ uses atomic_thread_fence in <atomic>, which TSAN
        # does not model. Downgrade the resulting -Wtsan diagnostic from error
        # to warning so the Release+TSAN build compiles. Actual data races are
        # still reported at runtime by the TSAN runtime.
        target_compile_options(galaxy_common INTERFACE
            -fsanitize=thread -Wno-error=tsan)
        target_link_options(galaxy_common INTERFACE -fsanitize=thread)
    else()
        target_compile_options(galaxy_common INTERFACE
            $<$<CONFIG:Debug>:-fsanitize=address,undefined>)
        target_link_options(galaxy_common INTERFACE
            $<$<CONFIG:Debug>:-fsanitize=address,undefined>)
    endif()
endif()

# -----------------------------------------------------------------------------
# Third-party install validation (section 1.2 two-phase build). The main
# project MUST NOT build third_party; it only consumes install/.
#
# Section 9 linking config strategy: the main project consumes the install
# tree selected by GALAXY_3RDPARTY_CONFIG (release/ or debug/). Validate that
# the corresponding tree exists; header-only libs (boost, nlohmann_json) always
# live under release/ regardless of the switch.
# -----------------------------------------------------------------------------
set(GALAXY_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

# Install root: a CACHE variable, command-line configurable (section 9.1
# principle 2 / section 1.2). It must match the root the third_party project
# installed into — third_party/CMakeLists.txt defines the identical variable
# (GALAXY_THIRD_PARTY_INSTALL_ROOT), so a developer who relocates the third-
# party install tree passes the same -D value to both phases:
#   cmake -B third_party/build-release -S third_party \
#         -DGALAXY_THIRD_PARTY_INSTALL_ROOT=/path/to/tp-install ...
#   cmake -B build-release -S . \
#         -DGALAXY_THIRD_PARTY_INSTALL_ROOT=/path/to/tp-install ...
set(GALAXY_THIRD_PARTY_INSTALL_ROOT "${GALAXY_THIRD_PARTY_DIR}/install"
    CACHE PATH "Root directory holding the pre-built third-party install trees")
set(GALAXY_THIRD_PARTY_INSTALL_DIR "${GALAXY_THIRD_PARTY_INSTALL_ROOT}")
message(STATUS "GalaxyFramework third-party install root: ${GALAXY_THIRD_PARTY_INSTALL_DIR}")

if(NOT IS_DIRECTORY "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}")
    message(FATAL_ERROR
        "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/ not found.\n"
        "The main project consumes pre-built third-party artifacts from the\n"
        "  ${GALAXY_3RDPARTY_CONFIG} install tree (selected by CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}\n"
        "  and USE_DEBUG_3RD=${USE_DEBUG_3RD}).\n"
        "If you installed third-party libraries to a non-default location, pass\n"
        "  -DGALAXY_THIRD_PARTY_INSTALL_ROOT=<dir> to BOTH cmake phases.\n"
        "Please build third_party first:\n"
        "  cmake -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "Then re-run cmake for the main project.")
endif()

# Build the per-library CMAKE_PREFIX_PATH entries (section 1.2 + section 9).
# Install path format (section 1.2):
#   compiled libs: install/${GALAXY_3RDPARTY_CONFIG}/{lib}/{platform-triplet}/
#   header-only  : install/release/{lib}/  (no build-type segment, no triplet)
# GALAXY_3RDPARTY_CONFIG is decoupled from CMAKE_BUILD_TYPE (section 9): a Debug
# main build with USE_DEBUG_3RD=OFF consumes the release/ tree.
set(_GALAXY_TRIPLED_LIBS
    zlib sqlite3 openssl abseil-cpp protobuf luajit quickjs libbcrypt)
set(_GALAXY_TRIPLET "${GALAXY_PLATFORM_TRIPLE}")

set(GALAXY_PREFIX_PATH "")
# Header-only libraries: always release/, platform-agnostic (no triplet).
list(APPEND GALAXY_PREFIX_PATH "${GALAXY_THIRD_PARTY_INSTALL_DIR}/release/boost")
list(APPEND GALAXY_PREFIX_PATH "${GALAXY_THIRD_PARTY_INSTALL_DIR}/release/nlohmann_json")
# Compiled libraries: selected install tree + triplet.
foreach(_lib IN LISTS _GALAXY_TRIPLED_LIBS)
    list(APPEND GALAXY_PREFIX_PATH
        "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/${_lib}/${_GALAXY_TRIPLET}")
endforeach()

# Make our custom FindXXX.cmake modules discoverable and prepend the install
# prefixes so find_package / find_path / find_library search them first.
list(PREPEND CMAKE_PREFIX_PATH ${GALAXY_PREFIX_PATH})

# Static libraries only (section 1.2: all third-party libraries are compiled
# as static libraries). Restrict find_library to static suffixes so shared
# libraries (.so / .dll.a) installed alongside are never picked up.
if(WIN32 AND MSVC)
    set(CMAKE_FIND_LIBRARY_SUFFIXES ".lib")
elseif(MINGW)
    set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
elseif(UNIX)
    set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
endif()

# nlohmann/json is header-only and located by direct include path, not
# find_package (section 1.2). Header-only libs always install under release/.
set(GALAXY_NLOHMANN_JSON_INCLUDE_DIR
    "${GALAXY_THIRD_PARTY_INSTALL_DIR}/release/nlohmann_json/include")

# -----------------------------------------------------------------------------
# Locate all third-party dependencies.
#
# Section 1.2 fallback error mechanism: every find_package failure must produce
# a TARGETED error naming the missing library and its FORCE_REBUILD_{LIB}
# rebuild command, never CMake's cryptic default. The check below runs BEFORE
# find_package and validates each library's key product set (the same product
# paths third_party/CMakeLists.txt uses), so an incomplete install fails here
# with an actionable message.
# -----------------------------------------------------------------------------

# galaxy_check_thirdparty_products(<lib> <relative product path>...)
#
# <lib> is the third_party/src/ directory name (e.g. abseil-cpp, nlohmann_json).
# Header-only libraries (boost, nlohmann_json) always install under release/
# with no triplet segment; compiled libraries install under
# ${GALAXY_3RDPARTY_CONFIG}/{lib}/{triplet}/.
function(galaxy_check_thirdparty_products LIB_NAME)
    # Option names use underscores: abseil-cpp -> FORCE_REBUILD_ABSEIL_CPP.
    string(TOUPPER "${LIB_NAME}" _upper)
    string(REPLACE "-" "_" _upper "${_upper}")

    if(LIB_NAME STREQUAL "boost" OR LIB_NAME STREQUAL "nlohmann_json")
        set(_prefix "${GALAXY_THIRD_PARTY_INSTALL_DIR}/release/${LIB_NAME}")
    else()
        set(_prefix
            "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/${LIB_NAME}/${_GALAXY_TRIPLET}")
    endif()

    set(_missing "")
    foreach(_rel IN LISTS ARGN)
        if(NOT EXISTS "${_prefix}/${_rel}")
            string(APPEND _missing "\n  missing: ${_prefix}/${_rel}")
        endif()
    endforeach()

    if(_missing)
        message(FATAL_ERROR
            "${LIB_NAME} install artifacts incomplete or missing.${_missing}\n"
            "Rebuild ${LIB_NAME} from the third_party project:\n"
            "  cmake -DFORCE_REBUILD_${_upper}=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
            "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
            "  cmake -DFORCE_REBUILD_${_upper}=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
            "Then re-run cmake for the main project.")
    endif()
endfunction()

# Static library suffix (mirrors third_party/CMakeLists.txt). MSVC produces
# .lib; MinGW-w64 and Unix both produce .a — testing WIN32 alone would look
# for .lib under MinGW and fail product-set detection.
if(WIN32 AND MSVC)
    set(_GALAXY_STATIC_LIB_SUFFIX ".lib")
else()
    set(_GALAXY_STATIC_LIB_SUFFIX ".a")
endif()

# Executable suffix (mirrors third_party/CMakeLists.txt). Unix executables have
# no extension; Windows ones carry .exe (protoc -> protoc.exe).
if(WIN32)
    set(_GALAXY_EXE_SUFFIX ".exe")
else()
    set(_GALAXY_EXE_SUFFIX "")
endif()

galaxy_check_thirdparty_products(boost
    "include/boost/asio.hpp"
    "include/boost/beast.hpp"
    "include/boost/system/error_code.hpp")
galaxy_check_thirdparty_products(nlohmann_json
    "include/nlohmann/json.hpp")
# zlib's installed archive name is platform-dependent (mirrors
# third_party/CMakeLists.txt): Windows adds an "s" suffix to the static
# archive, so MSVC installs libzs.lib and MinGW installs libzs.a; Unix
# installs libz.a.
if(WIN32)
    set(_GALAXY_ZLIB_LIB "lib/libzs${_GALAXY_STATIC_LIB_SUFFIX}")
else()
    set(_GALAXY_ZLIB_LIB "lib/libz${_GALAXY_STATIC_LIB_SUFFIX}")
endif()

galaxy_check_thirdparty_products(zlib
    "include/zlib.h"
    "include/zconf.h"
    "${_GALAXY_ZLIB_LIB}")
galaxy_check_thirdparty_products(sqlite3
    "include/sqlite3.h"
    "include/sqlite3ext.h"
    "lib/libsqlite3${_GALAXY_STATIC_LIB_SUFFIX}")
galaxy_check_thirdparty_products(openssl
    "include/openssl/ssl.h"
    "include/openssl/crypto.h"
    "include/openssl/evp.h"
    "lib/libssl${_GALAXY_STATIC_LIB_SUFFIX}"
    "lib/libcrypto${_GALAXY_STATIC_LIB_SUFFIX}")
galaxy_check_thirdparty_products(libbcrypt
    "include/bcrypt.h"
    "lib/libbcrypt${_GALAXY_STATIC_LIB_SUFFIX}")
galaxy_check_thirdparty_products(protobuf
    "include/google/protobuf/message_lite.h"
    "lib/libprotobuf-lite${_GALAXY_STATIC_LIB_SUFFIX}"
    "bin/protoc${_GALAXY_EXE_SUFFIX}")
# abseil-cpp is located via its own CMake config (abslConfig.cmake), per
# section 1.2. Validate the representative product libabsl_base before
# delegating to the config so a missing install fails with the targeted hint.
galaxy_check_thirdparty_products(abseil-cpp
    "lib/libabsl_base${_GALAXY_STATIC_LIB_SUFFIX}"
    "lib/cmake/absl/abslConfig.cmake")

find_package(Boost       REQUIRED)
find_package(ZLIB        REQUIRED)
find_package(SQLite3     REQUIRED)
find_package(OpenSSL     REQUIRED)
find_package(libbcrypt   REQUIRED)
find_package(Protobuf    REQUIRED)

# LuaJIT / QuickJS back the Lua and TypeScript script hosts (section 6.4).
# Those hosts are deferred (explicitly out of scope in the acceptance test
# plan): src/host/ currently
# builds only cpp_host. The dependencies are therefore located only when the
# corresponding host switch is ON, so a developer who turns a host off is not
# forced to build that scripting runtime just to configure the main project.
# The switches default to ON, so the default build still requires both — this
# keeps the deferred hosts' dependencies declared and version-pinned while
# making the switches actually meaningful.
if(GALAXY_ENABLE_LUA)
    galaxy_check_thirdparty_products(luajit
        "include/luajit-2.1/luajit.h"
        "include/luajit-2.1/lua.h"
        "lib/libluajit-5.1${_GALAXY_STATIC_LIB_SUFFIX}")
    find_package(LuaJIT REQUIRED)
else()
    message(STATUS "GalaxyFramework: GALAXY_ENABLE_LUA=OFF, skipping LuaJIT.")
endif()

if(GALAXY_ENABLE_TS)
    galaxy_check_thirdparty_products(quickjs
        "include/quickjs/quickjs.h"
        "include/quickjs/quickjs-libc.h"
        "lib/quickjs/libquickjs${_GALAXY_STATIC_LIB_SUFFIX}")
    find_package(QuickJS REQUIRED)
else()
    message(STATUS "GalaxyFramework: GALAXY_ENABLE_TS=OFF, skipping QuickJS.")
endif()

find_package(absl CONFIG REQUIRED)

# Protobuf ships its own CMake config (protobuf-config.cmake) alongside the
# custom FindProtobuf.cmake module above. The module validates the install and
# exposes Protobuf_PROTOC_EXECUTABLE / Protobuf_LITE_LIBRARY variables; the
# config additionally defines the protobuf::libprotobuf-lite IMPORTED target
# with its full abseil-cpp + utf8_range dependency chain (protobuf >= 4.22
# requires abseil at link time). Loading the config here makes the target
# available to every module by name, consistent with the other imported
# targets below. abseil must be located first (protobuf-config depends on it).
find_package(protobuf CONFIG REQUIRED)

message(STATUS "GalaxyFramework: all third-party dependencies located.")

# -----------------------------------------------------------------------------
# Imported targets for the located dependencies (section 1.2 + section 9: main
# project links third-party static libraries via target_link_libraries). The
# custom FindXXX modules expose result variables; wrap them into INTERFACE/
# IMPORTED targets here once so every module consumes them by target name.
# absl and protobuf's lite runtime already ship CMake config targets.
#
# Section 9 linking config strategy: custom IMPORTED targets use
# configuration-specific location properties (IMPORTED_LOCATION_RELEASE or
# IMPORTED_LOCATION_DEBUG) matching GALAXY_3RDPARTY_CONFIG, NOT the suffixless
# IMPORTED_LOCATION. This is essential for CMAKE_MAP_IMPORTED_CONFIG_DEBUG to
# work: when Debug main + Release third-party (USE_DEBUG_3RD=OFF), the map
# redirects Debug consumption to IMPORTED_LOCATION_RELEASE; a suffixless
# IMPORTED_LOCATION would NOT be found under the remapped config and CMake
# would error out. Config-aware targets (absl, protobuf) already set both
# IMPORTED_LOCATION_DEBUG and IMPORTED_LOCATION_RELEASE from their config files.
# -----------------------------------------------------------------------------
# The IMPORTED location property suffix matching the selected third-party
# config tree.
if(GALAXY_3RDPARTY_CONFIG STREQUAL "release")
    set(_GALAXY_IMPORTED_CONFIG "RELEASE")
else()
    set(_GALAXY_IMPORTED_CONFIG "DEBUG")
endif()

if(NOT TARGET Boost::headers)
    add_library(Boost_headers_iface INTERFACE)
    target_include_directories(Boost_headers_iface INTERFACE ${Boost_INCLUDE_DIR})
    add_library(Boost::headers ALIAS Boost_headers_iface)
endif()

if(NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB UNKNOWN IMPORTED)
    set_target_properties(ZLIB::ZLIB PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${ZLIB_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${ZLIB_INCLUDE_DIR}")
endif()

if(NOT TARGET SQLite::SQLite3)
    add_library(SQLite::SQLite3 UNKNOWN IMPORTED)
    set_target_properties(SQLite::SQLite3 PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${SQLite3_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${SQLite3_INCLUDE_DIR}")
endif()

if(NOT TARGET OpenSSL::SSL)
    add_library(OpenSSL::SSL UNKNOWN IMPORTED)
    set_target_properties(OpenSSL::SSL PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${OPENSSL_SSL_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${OPENSSL_INCLUDE_DIR}")
endif()
if(NOT TARGET OpenSSL::Crypto)
    add_library(OpenSSL::Crypto UNKNOWN IMPORTED)
    set_target_properties(OpenSSL::Crypto PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${OPENSSL_CRYPTO_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${OPENSSL_INCLUDE_DIR}")
endif()

# LuaJIT / QuickJS imported targets mirror their find_package calls above:
# they exist only when the corresponding script host is enabled (section 6.4
# hosts are deferred, so nothing links them today). When a host comes online
# its module links LuaJIT::LuaJIT / QuickJS::QuickJS and must be added to the
# build only under the same switch.
if(GALAXY_ENABLE_LUA AND NOT TARGET LuaJIT::LuaJIT)
    add_library(LuaJIT::LuaJIT UNKNOWN IMPORTED)
    set_target_properties(LuaJIT::LuaJIT PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${LUAJIT_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${LUAJIT_INCLUDE_DIR}")
endif()

if(GALAXY_ENABLE_TS AND NOT TARGET QuickJS::QuickJS)
    add_library(QuickJS::QuickJS UNKNOWN IMPORTED)
    set_target_properties(QuickJS::QuickJS PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${QUICKJS_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${QUICKJS_INCLUDE_DIR}")
endif()

if(NOT TARGET libbcrypt::libbcrypt)
    add_library(libbcrypt::libbcrypt UNKNOWN IMPORTED)
    set_target_properties(libbcrypt::libbcrypt PROPERTIES
        IMPORTED_LOCATION_${_GALAXY_IMPORTED_CONFIG} "${libbcrypt_LIBRARY}"
        IMPORTED_CONFIGURATIONS "${_GALAXY_IMPORTED_CONFIG}"
        INTERFACE_INCLUDE_DIRECTORIES "${libbcrypt_INCLUDE_DIR}")
endif()

# nlohmann/json is header-only and located by direct include path, not
# find_package (section 1.2). Expose it as an INTERFACE target.
if(NOT TARGET nlohmann_json::nlohmann_json)
    add_library(nlohmann_json_iface INTERFACE)
    target_include_directories(nlohmann_json_iface INTERFACE
        ${GALAXY_NLOHMANN_JSON_INCLUDE_DIR})
    add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json_iface)
endif()

# -----------------------------------------------------------------------------
# Version numbering (section 9.4). Semantic version major.minor.patch; the
# major version gates plugin ABI compatibility. Generated header forbids
# hardcoding versions in source.
# -----------------------------------------------------------------------------
set(GALAXY_VERSION_MAJOR 0)
set(GALAXY_VERSION_MINOR 1)
set(GALAXY_VERSION_PATCH 0)
set(GALAXY_VERSION_STRING
    "${GALAXY_VERSION_MAJOR}.${GALAXY_VERSION_MINOR}.${GALAXY_VERSION_PATCH}")

set(GALAXY_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GALAXY_GENERATED_INCLUDE_DIR}")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/galaxy_version.h.in"
    "${GALAXY_GENERATED_INCLUDE_DIR}/galaxy_version.h" @ONLY)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/galaxy_export.h.in"
    "${GALAXY_GENERATED_INCLUDE_DIR}/galaxy_export.h" @ONLY)

# Feature-switch generated header (section 9.2: functionality switches must be
# driven by CMake-generated macros, not hand-defined in code). The feature
# switches (GALAXY_ENABLE_WS / LUA / TS) are configure-time options and are
# written into galaxy_config.h via configure_file.
#
# GALAXY_DEBUG_BUILD is NOT in galaxy_config.h: it depends on the build type,
# which for single-config generators is a configure-time value but is expressed
# via a generator expression ($<CONFIG:Debug>) on galaxy_common so it stays
# consistent with the sanitizer flags above and remains compatible with future
# multi-config generator support.
# Platform module suffix for dynamically loaded plugins. CMAKE_SHARED_MODULE_
# SUFFIX is set by CMake for every platform (".so" on Linux/macOS, ".dll" on
# Windows); the fallback only guards against an exotic toolchain leaving it
# empty, which would silently produce a path with no extension.
if(CMAKE_SHARED_MODULE_SUFFIX)
    set(_GALAXY_PLUGIN_SUFFIX "${CMAKE_SHARED_MODULE_SUFFIX}")
else()
    set(_GALAXY_PLUGIN_SUFFIX ".so")
endif()
message(STATUS "GalaxyFramework plugin module suffix: ${_GALAXY_PLUGIN_SUFFIX}")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/galaxy_config.h.in"
    "${GALAXY_GENERATED_INCLUDE_DIR}/galaxy_config.h" @ONLY)

# Expose the generated headers (galaxy_version.h / galaxy_export.h /
# galaxy_config.h) to every module through galaxy_common, the same interface
# library that already carries the global compile options and include paths.
# Any module may then #include "galaxy_config.h" to consume the feature
# switches, which is what makes the generated macros real rather than dead.
target_include_directories(galaxy_common INTERFACE
    "${GALAXY_GENERATED_INCLUDE_DIR}")

target_compile_definitions(galaxy_common INTERFACE
    $<$<CONFIG:Debug>:GALAXY_DEBUG_BUILD>)

# -----------------------------------------------------------------------------
# PCH configuration (section 9.2). The galaxy_core module owns the single PCH
# header; only stable third-party headers and common base headers may go in.
# The header path is exposed via a variable so galaxy_core can target_precomp
# ile_headers it. Left empty in step 1; galaxy_core populates it in step 2.
# -----------------------------------------------------------------------------
set(GALAXY_PCH_HEADER "" CACHE STRING "PCH header for galaxy_core (set by galaxy_core)")

# -----------------------------------------------------------------------------
# Output rules (section 9.1 directory tree + section 9.2).
#
# CMake-standard layout: ALL build artifacts (executables + static libs) live
# INSIDE the build tree (the directory chosen by the user via `cmake -B`).
# The project never redirects build output into the source tree (e.g. never
# ${CMAKE_SOURCE_DIR}/bin) — that would conflate "build output" with "runtime
# deployment" and violate the §9.1 principle "build directory is the command
# line's call". Deploying artifacts to a runtime location is the job of
# `install()` + the user-supplied --prefix, NOT of build-output redirection.
#
# Layout inside the build tree (single-config generator, section 9.2):
#   build/bin/galaxy_server       (executable)
#   build/lib/libgalaxy_*.a       (static libs, link-time only)
# Each build type has its own build directory (build-debug/ or build-release/),
# so no per-config subdirectory is needed inside the build tree.
# -----------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# -----------------------------------------------------------------------------
# RPATH for Linux/macOS install (section 9.2).
# -----------------------------------------------------------------------------
if(UNIX)
    set(CMAKE_SKIP_BUILD_RPATH FALSE)
    set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

# -----------------------------------------------------------------------------
# Proto integration (section 1.2 Protobuf entry). protoc from the install
# prefix is mandatory; system PATH protoc is forbidden. Generated sources go
# to build/generated/. A helper function wraps protobuf_generate_cpp with the
# lite flag so every module calls it uniformly.
# -----------------------------------------------------------------------------
set(GALAXY_PROTOC_EXECUTABLE "${Protobuf_PROTOC_EXECUTABLE}")
set(GALAXY_GENERATED_SOURCE_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GALAXY_GENERATED_SOURCE_DIR}")

# galaxy_proto_generate: generate lite C++ from .proto files.
# Usage: galaxy_proto_generate(<target> <output var> <proto files...>)
function(galaxy_proto_generate TARGET OUT_VAR)
    set(_gen_srcs "")
    set(_gen_hdrs "")
    # Section 9.1: framework protos live in <project>/proto/. The proto import
    # root is fixed to the top-level proto/ directory regardless of which module
    # calls this function (CMAKE_CURRENT_SOURCE_DIR would resolve to the calling
    # module's dir, which is wrong). Proto files may be passed either as absolute
    # paths or as paths relative to <project>/proto/.
    set(_GALAXY_PROTO_ROOT "${CMAKE_SOURCE_DIR}/proto")
    foreach(_proto IN LISTS ARGN)
        if(IS_ABSOLUTE "${_proto}")
            set(_abs_proto "${_proto}")
        else()
            set(_abs_proto "${_GALAXY_PROTO_ROOT}/${_proto}")
        endif()
        # protoc preserves the proto's relative directory structure under the
        # output root (e.g. framework/framework.proto -> framework/framework.pb.h).
        # The declared OUTPUT paths MUST mirror this or Ninja will try to compile
        # a non-existent flat file. Compute the relative path from the proto root
        # and strip the .proto extension to form the output stem.
        file(RELATIVE_PATH _proto_rel "${_GALAXY_PROTO_ROOT}" "${_abs_proto}")
        get_filename_component(_proto_dir "${_proto_rel}" DIRECTORY)
        get_filename_component(_proto_name "${_proto_rel}" NAME_WLE)
        if(_proto_dir)
            set(_out_stem "${_proto_dir}/${_proto_name}")
        else()
            set(_out_stem "${_proto_name}")
        endif()
        set(_src "${GALAXY_GENERATED_SOURCE_DIR}/${_out_stem}.pb.cc")
        set(_hdr "${GALAXY_GENERATED_SOURCE_DIR}/${_out_stem}.pb.h")
        # Ensure the output subdirectory exists so protoc can write into it.
        get_filename_component(_out_dir "${_src}" DIRECTORY)
        list(APPEND _gen_srcs "${_src}")
        list(APPEND _gen_hdrs "${_hdr}")
        add_custom_command(
            OUTPUT "${_src}" "${_hdr}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_out_dir}"
            COMMAND "${GALAXY_PROTOC_EXECUTABLE}"
                    "--cpp_out=lite:${GALAXY_GENERATED_SOURCE_DIR}"
                    "--proto_path=${_GALAXY_PROTO_ROOT}"
                    "${_abs_proto}"
            DEPENDS "${_abs_proto}"
            COMMENT "protoc (lite) ${_proto_rel}"
            VERBATIM)
    endforeach()
    set(${OUT_VAR} ${_gen_srcs} PARENT_SCOPE)
    target_sources(${TARGET} PRIVATE ${_gen_srcs} ${_gen_hdrs})
endfunction()

# -----------------------------------------------------------------------------
# Subdirectories. src/ modules add themselves as they come online. MUST be
# added before add_executable so that galaxy_bootstrap (defined in
# src/service/) exists when galaxy_server links it. tests/ is never added
# (black-box scripts only, see the note at the end of this file).
#
# examples/ is NOT added here. Per section 9.2 it is a peer of third_party/:
# each example is an independent CMake project (decoupled from the main
# build, exempt from the framework-core -Werror rule), configured and built
# with its own `cmake -B <dir> -S examples/<name>` and installed with its own
# `cmake --install --prefix <dir>`. The main framework never calls
# add_subdirectory(examples) — this keeps the main build tree free of sample
# artifacts and matches how an SDK consumer builds the plugin standalone.
#
# SDK layout (section 9.1): sdk/ holds only the language-specific contract
# artifacts (sdk/sdk-cpp/galaxy_plugin.h, and later sdk/sdk-lua/types/,
# sdk/sdk-ts/types/). Example projects live solely under the top-level
# examples/ directory; they are NOT mirrored into sdk/ (the previous
# auto-sync into sdk/*/examples/ was removed to keep the tree simple and
# avoid duplicate maintenance). SDK consumers receive the contract files
# plus separate usage documentation.
# -----------------------------------------------------------------------------
add_subdirectory(src)

# -----------------------------------------------------------------------------
# galaxy_server executable (section 9.2: carries NO business source files;
# src/server_main.cpp is only the main() trampoline that delegates to
# galaxy::run_server() in galaxy_bootstrap). Links galaxy_bootstrap which
# transitively pulls in galaxy_service, galaxy_cpp_host, and all engine/core
# modules.
# -----------------------------------------------------------------------------
add_executable(galaxy_server src/server_main.cpp)
target_link_libraries(galaxy_server PRIVATE galaxy_bootstrap)
target_include_directories(galaxy_server PRIVATE "${GALAXY_GENERATED_INCLUDE_DIR}")
if(MINGW)
    # MinGW ld auto-exports every global symbol of a PE executable unless told
    # otherwise, which would put all statically linked framework/third-party
    # symbols into the PE export table. galaxy_server is a standalone host
    # (plugins never resolve host symbols; they only receive the API function
    # table through galaxy_plugin_init), so keep the export table empty.
    # Note: explicit __declspec(dllexport) would override this; framework
    # modules are static archives whose GALAXY_API is empty on Windows
    # (cmake/galaxy_export.h.in), so nothing overrides it.
    target_link_options(galaxy_server PRIVATE -Wl,--exclude-all-symbols)
endif()

# (MinGW system libraries are attached to galaxy_common — see the comment there
#  for why they must not be attached to this executable.)

# Install rule (section 9.1). Build output stays inside the build tree
# (build/bin/); `cmake --install` deploys the executable to the runtime
# location chosen by the user via --prefix. DESTINATION is a path RELATIVE
# to the install prefix (never an absolute path hard-coded here).
#
# Section 9.1: galaxy_server installs to <prefix>/{platform-triplet}/ so the
# executable lands at <prefix>/{platform-triplet}/galaxy_server. The "main
# program + sibling plugin resources" runtime layout puts plugins/ as a
# sibling of galaxy_server under {platform-triplet}/ (plugins are NOT
# installed by the main project — they come from examples/ demos). The
# default logic.path = "plugins/sample_cpp_plugin<suffix>" (suffix ".so"/".dll",
# from CMAKE_SHARED_MODULE_SUFFIX) resolves relative to
# the executable directory, locating the plugin with zero extra configuration.
#
# The framework is closed-source, so only the runtime executable is installed
# — no headers, no static libs, no export set. The C++ plugin under examples/
# defines its own install() in its own CMakeLists.txt (it is a separate CMake
# project, fully decoupled per §9.1 principle 3).
install(TARGETS galaxy_server RUNTIME DESTINATION ${GALAXY_PLATFORM_TRIPLE})

# tests/ is intentionally NOT added: per the acceptance test plan the framework is
# validated by black-box Python scripts (tests/blackbox/) that connect to a
# running galaxy_server over TCP/TLS/WebSocket, plus code review. Those scripts
# are standalone executables with no CMake project, so there is nothing for the
# main build to compile or register with CTest.
