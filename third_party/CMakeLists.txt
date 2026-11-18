# GalaxyFramework third-party dependencies build orchestrator.
#
# Implements the "product-set detection first + manual rebuild trigger" pattern
# and the "build-type conversion layer" mandated by section 1.2 of
# server_design.md. Every third-party library is brought in through
# ExternalProject_Add via a single wrapper function (galaxy_add_thirdparty_library);
# no library is an exception.
#
# Usage (single-config generator, e.g. Ninja):
#   cmake -B third_party/build-debug   -S third_party -DCMAKE_BUILD_TYPE=Debug
#   cmake --build third_party/build-debug -j
#   cmake -B third_party/build-release -S third_party -DCMAKE_BUILD_TYPE=Release
#   cmake --build third_party/build-release -j
#
# Build type is selected by -DCMAKE_BUILD_TYPE (Debug|Release); it defaults to
# Release when unset. Each build type maps to an independent build directory
# (build-debug / build-release) and an independent install subtree
# (install/{build-type}/{lib}/{platform-arch-compiler}/).
#
# Force rebuild a single library:
#   cmake -DFORCE_REBUILD_ABSEIL_CPP=ON -B third_party/build-release -S third_party
#   cmake --build third_party/build-release -j
#   cmake -DFORCE_REBUILD_ABSEIL_CPP=OFF -B third_party/build-release -S third_party
#
# Force rebuild every library:
#   cmake -DFORCE_REBUILD_ALL=ON -B third_party/build-release -S third_party
#   cmake --build third_party/build-release -j
#   cmake -DFORCE_REBUILD_ALL=OFF -B third_party/build-release -S third_party

cmake_minimum_required(VERSION 3.20)
# Enable C and CXX so CMAKE_C_COMPILER_ID / CMAKE_CXX_COMPILER_ID are populated
# for platform triplet detection. The third_party project itself does not
# compile any code here; the compiler id is only used to pick the install
# prefix directory name (e.g. linux-x64-gcc vs linux-x64-clang).
project(galaxy_third_party C CXX)

# -----------------------------------------------------------------------------
# Build type validation (section 1.2 / 9.2). Only Debug and Release are
# currently implemented; RelWithDebInfo / MinSizeRel are future work. Defaults
# to Release when unset. Build type is a command-line decision, never hard-coded
# by project scripts.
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

# Lowercase build type for install path segment (section 1.2: install paths use
# lowercase release/debug uniformly, including header-only libs' release/). This
# avoids mixed-case install trees (Release/ vs release/) that would violate the
# unified build-directory naming convention.
string(TOLOWER "${CMAKE_BUILD_TYPE}" GALAXY_BUILD_TYPE_LOWER)

# -----------------------------------------------------------------------------
# Platform/compiler triplet detection. Matches the six directories defined in
# section 1.2 "Compiler directory dimension" of server_design.md:
#   linux-x64-gcc, linux-x64-clang,
#   windows-x64-msvc, windows-x64-mingw,
#   macos-x64-clang, macos-arm64-clang
# -----------------------------------------------------------------------------
function(galaxy_detect_platform_triple OUT_VAR)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        set(_plat "linux")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        set(_plat "windows")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        set(_plat "macos")
    else()
        message(FATAL_ERROR "Unsupported host platform: ${CMAKE_HOST_SYSTEM_NAME}")
    endif()

    if(CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "x86_64" OR
       CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "AMD64")
        set(_arch "x64")
    elseif(CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "aarch64" OR
           CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "arm64")
        set(_arch "arm64")
    else()
        message(FATAL_ERROR "Unsupported host architecture: ${CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()

    # MinGW must be tested FIRST: MinGW-w64 GCC reports CMAKE_CXX_COMPILER_ID
    # == "GNU", so it would otherwise match the gcc branch and yield the illegal
    # "windows-x64-gcc" triplet instead of "windows-x64-mingw".
    if(MINGW)
        set(_comp "mingw")
    elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_comp "gcc")
    elseif(CMAKE_C_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
           OR CMAKE_C_COMPILER_ID STREQUAL "AppleClang" OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        set(_comp "clang")
    elseif(CMAKE_C_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        set(_comp "msvc")
    else()
        message(FATAL_ERROR "Cannot infer compiler flavour from CMAKE_C_COMPILER_ID='${CMAKE_C_COMPILER_ID}'")
    endif()

    set(${OUT_VAR} "${_plat}-${_arch}-${_comp}" PARENT_SCOPE)
endfunction()

galaxy_detect_platform_triple(GALAXY_PLATFORM_TRIPLE)
message(STATUS "GalaxyFramework third-party platform triplet: ${GALAXY_PLATFORM_TRIPLE}")
message(STATUS "GalaxyFramework third-party build type: ${CMAKE_BUILD_TYPE}")

# -----------------------------------------------------------------------------
# Install root directory (section 1.2). The `third_party/install/` root is a
# command-line decision (cache variable); it defaults to
# ${CMAKE_CURRENT_SOURCE_DIR}/install. The full per-library install prefix is
# spliced internally as ${ROOT}/${GALAXY_BUILD_TYPE_LOWER}/{lib}/${GALAXY_PLATFORM_TRIPLE}/.
# Header-only libraries (Boost, nlohmann/json) install to ${ROOT}/release/{lib}/
# with no build-type or triplet segment.
# -----------------------------------------------------------------------------
set(GALAXY_THIRD_PARTY_INSTALL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/install"
    CACHE PATH "Root directory for third-party install prefixes")

# -----------------------------------------------------------------------------
# Global force-rebuild switch and per-library options (section 1.2).
# -----------------------------------------------------------------------------
option(FORCE_REBUILD_ALL "Force rebuild every third-party library" OFF)

option(FORCE_REBUILD_ABSEIL_CPP   "Force rebuild abseil-cpp"    OFF)
option(FORCE_REBUILD_OPENSSL      "Force rebuild OpenSSL"       OFF)
option(FORCE_REBUILD_NLOHMANN_JSON "Force rebuild nlohmann/json" OFF)
option(FORCE_REBUILD_SQLITE3      "Force rebuild SQLite3"       OFF)
option(FORCE_REBUILD_QUICKJS      "Force rebuild QuickJS"       OFF)
option(FORCE_REBUILD_LUAJIT       "Force rebuild LuaJIT"        OFF)
option(FORCE_REBUILD_LIBBCRYPT    "Force rebuild libbcrypt"     OFF)
option(FORCE_REBUILD_ZLIB         "Force rebuild zlib"          OFF)
option(FORCE_REBUILD_PROTOBUF     "Force rebuild Protobuf"      OFF)
option(FORCE_REBUILD_BOOST        "Force rebuild Boost"         OFF)

# -----------------------------------------------------------------------------
# Helper: evaluate whether a library should be (re)built.
#
# Inputs:
#   LIB_NAME       - library logical name (e.g. openssl)
#   INSTALL_PREFIX - absolute path to the install prefix to validate
#   BUILD_DIR      - absolute path to the out-of-source build tree, or empty
#                    for in-source builds (nothing to wipe in that case)
#   ARGN           - remaining arguments: relative paths (under
#                    INSTALL_PREFIX) that must ALL exist for the product set
#                    to be considered complete
#
# Sets NEEDS_BUILD in the caller's scope:
#   - TRUE  if FORCE_REBUILD_ALL or FORCE_REBUILD_<LIB_NAME> is ON (also wipes
#           the stamp/prefix dirs, the install prefix AND the out-of-source
#           build tree), or if any product file is missing (also wipes
#           stamp/prefix dirs to force a clean ExternalProject rebuild).
#   - FALSE if every product file exists.
#
# IMPORTANT: the product file list is collected from ARGN (all arguments after
# BUILD_DIR), NOT from a single named parameter. CMake function parameters
# bind one-to-one with positional arguments, so a named parameter would only
# capture the FIRST file and silently ignore the rest.
# -----------------------------------------------------------------------------
function(galaxy_check_library LIB_NAME INSTALL_PREFIX BUILD_DIR)
    set(_PRODUCT_FILES ${ARGN})

    # Map lib name to its option variable. Library names may contain hyphens
    # (e.g. "abseil-cpp"), but CMake option names use underscores
    # (FORCE_REBUILD_ABSEIL_CPP). Convert hyphens to underscores.
    string(TOUPPER ${LIB_NAME} _UPPER)
    string(REPLACE "-" "_" _UPPER "${_UPPER}")
    set(_FORCE_OPT FORCE_REBUILD_${_UPPER})

    set(_FORCE OFF)
    if(FORCE_REBUILD_ALL OR ${_FORCE_OPT})
        set(_FORCE ON)
    endif()
    # Expose to the caller: the wrapper needs it to clean in-source libraries
    # (whose build tree cannot simply be deleted).
    set(GAL_FORCE_ACTIVE ${_FORCE} PARENT_SCOPE)

    if(_FORCE)
        message(STATUS "${LIB_NAME}: force rebuild requested, wiping stamp + prefix + install + build tree")
        file(REMOVE_RECURSE
            "${CMAKE_BINARY_DIR}/${LIB_NAME}-stamp"
            "${CMAKE_BINARY_DIR}/${LIB_NAME}-prefix"
            "${INSTALL_PREFIX}")
        # Also wipe the out-of-source build tree.
        #
        # Without this, a forced rebuild of a CMake-based out-of-source library
        # (abseil-cpp, protobuf, zlib, libbcrypt) silently reuses the stale
        # object files: ExternalProject re-runs configure, CMake finds the
        # existing build tree complete, and `ninja` reports "no work to do",
        # so the install step simply re-installs the OLD archives. Build-option
        # changes (e.g. -DCMAKE_CXX_STANDARD) then appear to have no effect.
        #
        # Only done for out-of-source builds: in-source libraries (LuaJIT,
        # QuickJS) compile inside SOURCE_DIR, which must never be deleted
        # (it holds git-tracked submodule sources). For those, BUILD_DIR is
        # empty; their stale objects are removed by extension instead — see
        # step 1b in galaxy_add_thirdparty_library().
        if(BUILD_DIR)
            message(STATUS "${LIB_NAME}: wiping build tree ${BUILD_DIR}")
            file(REMOVE_RECURSE "${BUILD_DIR}")
        endif()
        set(NEEDS_BUILD TRUE PARENT_SCOPE)
        return()
    endif()

    # Product-set detection: every listed file must exist.
    set(_MISSING "")
    foreach(_f ${_PRODUCT_FILES})
        if(NOT EXISTS "${INSTALL_PREFIX}/${_f}")
            set(_MISSING "${_MISSING}\n  missing: ${_f}")
        endif()
    endforeach()

    if(_MISSING)
        message(STATUS "${LIB_NAME}: product set incomplete, will build${_MISSING}")
        # Wipe stamp/prefix dirs so ExternalProject_Add does a full clean
        # rebuild; otherwise stale done-stamps would make `cmake --build` skip
        # the target even though the install products are missing.
        file(REMOVE_RECURSE
            "${CMAKE_BINARY_DIR}/${LIB_NAME}-stamp"
            "${CMAKE_BINARY_DIR}/${LIB_NAME}-prefix")
        set(NEEDS_BUILD TRUE PARENT_SCOPE)
    else()
        message(STATUS "${LIB_NAME}: product set complete, skipping")
        set(NEEDS_BUILD FALSE PARENT_SCOPE)
    endif()
endfunction()

include(ExternalProject)

# Where sources live (read-only, populated by git submodule).
set(GALAXY_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
# Static library suffix per platform for product-set detection.
# MSVC produces .lib; MinGW-w64 and Unix both produce .a. Testing WIN32 alone
# would wrongly expect .lib under MinGW, whose linker (GNU ld) emits .a.
# Keep this in sync with the equivalent block in the top-level CMakeLists.txt.
if(WIN32 AND MSVC)
    set(GALAXY_STATIC_LIB_SUFFIX ".lib")
else()
    set(GALAXY_STATIC_LIB_SUFFIX ".a")
endif()

# Executable suffix per platform for product-set detection. Unix executables
# have no extension; Windows ones carry .exe (protoc -> protoc.exe). Product
# lists must use ${GALAXY_EXE_SUFFIX} or detection checks a path that never
# exists on Windows, and the library is rebuilt on every configure.
if(WIN32)
    set(GALAXY_EXE_SUFFIX ".exe")
else()
    set(GALAXY_EXE_SUFFIX "")
endif()

# -----------------------------------------------------------------------------
# Native "make" program per platform.
#
# Unix ships GNU make as "make". The MinGW-w64 toolchain on Windows does not —
# it ships "mingw32-make" (this is also what LuaJIT's official install
# instructions prescribe for MinGW builds). MSYS2 environments do provide a
# plain "make", but mingw32-make exists in both and behaves identically for the
# Makefiles used here, so preferring it keeps the build deterministic.
#
# MSVC uses nmake, which is a different dialect entirely; the MSVC path of this
# project is not exercised yet, but naming it here keeps the dispatch explicit.
# -----------------------------------------------------------------------------
function(galaxy_platform_make OUT_VAR)
    if(WIN32 AND MINGW)
        set(${OUT_VAR} "mingw32-make" PARENT_SCOPE)
    elseif(WIN32)
        set(${OUT_VAR} "nmake" PARENT_SCOPE)
    else()
        set(${OUT_VAR} "make" PARENT_SCOPE)
    endif()
endfunction()

# -----------------------------------------------------------------------------
# Parallelism for native-make builds (applied to libraries whose BUILD_CMD is a
# raw make invocation).
#
# WHY THIS EXISTS
#   A bare `make -j` (no number) means NO LIMIT on job slots (GNU make manual:
#   "If there is nothing looking like an integer after the -j option, there is
#   no limit on the number of job slots"). OpenSSL has several thousand compile
#   units, so an unbounded -j starts thousands of cc1/perl/as processes at once
#   and the machine dies with:
#       cc1.exe: out of memory allocating 65536 bytes
#       gcc.exe: fatal error: cannot execute '.../as.exe':
#                CreateProcess: No such file or directory
#       Win32 error 1455 (ERROR_COMMITMENT_LIMIT)
#   ("as.exe exists" — CreateProcess itself fails once the system is out of
#   resources, so that message is a symptom of overload, not a missing tool.)
#
# WHY THE TOP-LEVEL -j IS NOT ENOUGH
#   `cmake --build <dir> -j4` limits the generator (Ninja), not the internals of
#   an ExternalProject. Each third-party library is a single build edge to
#   Ninja, so Ninja runs its BUILD_COMMAND once and that command's own
#   parallelism is whatever the command string says. The two levels are
#   independent, which is why -j4 at the top still produced an unbounded build.
#
# WHY -jN IS SAFE ON WINDOWS TOO
#   GNU make 4.4 NEWS: "Windows continues to use a mutex as before" — the
#   Windows jobserver is a kernel mutex, not inherited file descriptors, so
#   recursive sub-makes share the token pool correctly. There is no fd-inheritance
#   fan-out problem here, so a bounded -jN is genuinely bounded. (If the
#   jobserver were unavailable, make would print "jobserver unavailable: using
#   -j1" and degrade to serial — it never amplifies.)
#
# CONTROL (nothing is hard-coded)
#   Default  = number of logical CPUs, so a big machine builds at full speed.
#   Override at configure time:
#       -DGALAXY_THIRDPARTY_BUILD_JOBS=8     # explicit N
#       -DGALAXY_THIRDPARTY_BUILD_JOBS=0     # serial (safest, slowest)
#   0 is serial because GNU make's default job-slot count is 1.
# -----------------------------------------------------------------------------
include(ProcessorCount)
ProcessorCount(_GALAXY_NCPU)
if(_GALAXY_NCPU EQUAL 0)
    # ProcessorCount returns 0 when it cannot detect the count; fall back to a
    # conservative value rather than silently producing an unbounded build.
    set(_GALAXY_NCPU 2)
endif()

set(GALAXY_THIRDPARTY_BUILD_JOBS "${_GALAXY_NCPU}" CACHE STRING
    "Parallel jobs for native-make third-party builds (0 = serial)")

if(GALAXY_THIRDPARTY_BUILD_JOBS GREATER 0)
    set(GALAXY_NATIVE_MAKE_JOBS "-j${GALAXY_THIRDPARTY_BUILD_JOBS}")
else()
    set(GALAXY_NATIVE_MAKE_JOBS "")
endif()

# -----------------------------------------------------------------------------
# Build-type conversion layer (section 1.2 "build-type unified conversion layer").
#
# CMAKE_BUILD_TYPE is a CMake concept. Autotools and native Makefile builds do
# not understand it, so a translation layer maps Debug/Release to the flags each
# build system recognises. The mapping table (section 1.2):
#
#   | Build system | Debug                       | Release                      |
#   |--------------|-----------------------------|------------------------------|
#   | CMake        | -DCMAKE_BUILD_TYPE=Debug    | -DCMAKE_BUILD_TYPE=Release   |
#   | Autotools    | CFLAGS="-g -O0" CXXFLAGS=.. | CFLAGS="-O2 -DNDEBUG" ..     |
#   | Makefile     | make CFLAGS="-g -O0" ...    | make CFLAGS="-O2 -DNDEBUG" ..|
#
# For Autotools/Makefile libraries, the source build scripts must be analysed
# first to confirm which variable carries the optimisation flags (e.g. CFLAGS,
# XCFLAGS, OPTFLAGS); the wrapper injects the build-type flags accordingly.
# -----------------------------------------------------------------------------
function(galaxy_build_type_flags OUT_VAR)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(${OUT_VAR} "-g -O0" PARENT_SCOPE)
    else()
        set(${OUT_VAR} "-O2 -DNDEBUG" PARENT_SCOPE)
    endif()
endfunction()

# -----------------------------------------------------------------------------
# Unified ExternalProject_Add wrapper (section 1.2). Every third-party library
# goes through this function: it performs product-set detection, then registers
# an ExternalProject_Add target with build-type parameters injected by the
# conversion layer based on the library's build system.
#
# Arguments:
#   NAME <lib>                  logical name (e.g. abseil-cpp)
#   BUILD_SYSTEM <type>         cmake | autotools | makefile | header-only
#   SOURCE_DIR <path>           source directory
#   INSTALL_PREFIX <abs-path>   full install prefix
#                               (${ROOT}/${BUILD_TYPE}/{lib}/${triplet})
#   [BINARY_DIR <path>]         build directory (default: ${CMAKE_BINARY_DIR}/{NAME})
#   [BUILD_IN_SOURCE]           build in source dir (in-source-only libs)
#   [CMAKE_ARGS <arg>...]       extra CMAKE_ARGS (cmake build system)
#   [CONFIGURE_ARGS <arg>...]   extra configure args (autotools)
#   [CONFIGURE_CMD <prog>...]   configure program + fixed args (autotools);
#                               defaults to <SOURCE_DIR>/configure. Use for
#                               non-autotools configure scripts, e.g. OpenSSL's
#                               "perl <SOURCE_DIR>/Configure".
#   [BUILD_CMD <cmd>...]        override build command (autotools/makefile);
#                               defaults to "make". e.g. OpenSSL passes
#                               "${_OPENSSL_MAKE} ${GALAXY_NATIVE_MAKE_JOBS}"
#                               (never a bare "-j": that is unbounded).
#   [INSTALL_CMD <cmd>...]      override install command (autotools/makefile);
#                               defaults to "make install". e.g. "make install_sw"
#                               for OpenSSL (software only, no man pages).
#   [MAKE_VARS <var>...]        extra make variables (makefile)
#   [CFLAGS_VAR <name>]         make variable to receive build-type flags
#                               (makefile); defaults to "CFLAGS". e.g. "CFLAGS_OPT"
#                               for QuickJS whose libquickjs.a is built via
#                               CFLAGS_NOLTO (= CFLAGS_OPT).
#   [PRODUCT_FILES <f>...]      relative paths under INSTALL_PREFIX for both
#                               product-set detection and BUILD_BYPRODUCTS
#   [LOG_BUILD]                 route build command through a .cmake script
#                               (bypasses Ninja $-escaping; needed when the
#                               command contains make/shell var refs like
#                               $(CFLAGS))
#   [LOG_INSTALL]               same as LOG_BUILD for the install command
#   [DEPENDS <lib>...]          ExternalProject dependencies
#   [EXTRA_CFLAGS <flags>...]   extra C flags appended to build-type flags for
#                               autotools builds (e.g. "-DSQLITE_THREADSAFE=0"
#                               for SQLite3). Passed via CFLAGS env var.
#   [EXTRA_CXXFLAGS <flags>...] same as EXTRA_CFLAGS for CXXFLAGS.
# -----------------------------------------------------------------------------
function(galaxy_add_thirdparty_library)
    set(options BUILD_IN_SOURCE LOG_BUILD LOG_INSTALL)
    set(oneValueArgs NAME BUILD_SYSTEM SOURCE_DIR BINARY_DIR INSTALL_PREFIX CFLAGS_VAR)
    set(multiValueArgs CMAKE_ARGS CONFIGURE_ARGS CONFIGURE_CMD BUILD_CMD INSTALL_CMD MAKE_VARS PRODUCT_FILES DEPENDS EXTRA_CFLAGS EXTRA_CXXFLAGS IN_SOURCE_ARTIFACTS)
    cmake_parse_arguments(GAL "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    # 0. Default binary directory for out-of-source builds.
    #    Resolved BEFORE product-set detection so the force-rebuild path can
    #    wipe the build tree too (see galaxy_check_library). In-source builds
    #    leave GAL_BINARY_DIR empty on purpose: they compile inside
    #    SOURCE_DIR, which must never be deleted.
    if(NOT GAL_BUILD_IN_SOURCE AND NOT GAL_BINARY_DIR)
        set(GAL_BINARY_DIR "${CMAKE_BINARY_DIR}/${GAL_NAME}")
    endif()

    # 0b. Safety guard: never let the wipeable build dir point at the source
    #     tree. This can only happen if a caller passes an explicit BINARY_DIR,
    #     but deleting submodule sources would be unrecoverable without a
    #     re-clone, so compare normalized absolute paths and skip the wipe
    #     (with a warning) instead of risking it.
    set(_WIPE_BINARY_DIR "${GAL_BINARY_DIR}")
    if(_WIPE_BINARY_DIR AND GAL_SOURCE_DIR)
        get_filename_component(_wipe_abs "${_WIPE_BINARY_DIR}" ABSOLUTE)
        get_filename_component(_src_abs "${GAL_SOURCE_DIR}" ABSOLUTE)
        if(_wipe_abs STREQUAL _src_abs)
            message(WARNING
                "${GAL_NAME}: BINARY_DIR resolves to SOURCE_DIR "
                "(${_src_abs}); refusing to include it in the wipe list.")
            set(_WIPE_BINARY_DIR "")
        endif()
    endif()

    # 1. Product-set detection.
    galaxy_check_library(${GAL_NAME} "${GAL_INSTALL_PREFIX}" "${_WIPE_BINARY_DIR}" ${GAL_PRODUCT_FILES})
    if(NOT NEEDS_BUILD)
        return()
    endif()

    # 1b. Forced rebuild of an IN-SOURCE library.
    #
    # In-source libraries (LuaJIT, QuickJS) compile inside SOURCE_DIR, which
    # must never be deleted — it holds the git-tracked submodule sources, and
    # removing them is only recoverable by re-cloning. Skipping the wipe
    # entirely would leave the same silent no-op as out-of-source: `make`
    # sees every .o/.a already present, reports nothing to be done, and the
    # install step re-installs the old archives.
    #
    # So instead of deleting the tree, delete only the build artifacts, by
    # extension. These extensions are never tracked in the upstream repos
    # (LuaJIT/QuickJS ship only .c/.h/.js sources), so this is safe.
    if(GAL_FORCE_ACTIVE AND GAL_BUILD_IN_SOURCE AND IS_DIRECTORY "${GAL_SOURCE_DIR}")
        # 1b-1. Prefer the upstream build system's own `clean` target.
        #
        # This is strictly better than any hand-written artifact list: it
        # removes exactly what the upstream Makefile considers a build
        # product, so it stays correct as the upstream evolves. Verified
        # for both in-source libraries:
        #   LuaJIT  top-level Makefile: `clean: $(MAKE) -C src clean`
        #           src/Makefile:       `clean: $(HOST_RM) $(ALL_RM)`
        #                               ALL_RM = $(ALL_T) $(ALL_GEN) *.o
        #                                        host/*.o $(WIN_RM)
        #   QuickJS Makefile:368        `clean:` removes *.a *.o *.d, $(PROGS),
        #                               $(OBJDIR)/, repl.c, out.c, unicode_gen,
        #                               fuzz_*, examples/*.so, tests/*.so ...
        #
        # Best-effort only: a failure here must never abort configure. The
        # most likely failure is on Windows, where LuaJIT's src/Makefile
        # sets `HOST_RM = del` (line 596) but MSYS2 provides no `del` in sh;
        # the extension-based fallback below then takes over. It can also
        # fail simply because the submodule sources were never checked out.
        galaxy_platform_make(_GAL_CLEAN_MAKE)
        execute_process(
            COMMAND ${_GAL_CLEAN_MAKE} clean
            WORKING_DIRECTORY "${GAL_SOURCE_DIR}"
            RESULT_VARIABLE _clean_result
            ERROR_VARIABLE _clean_stderr
            OUTPUT_QUIET
        )
        if(_clean_result EQUAL 0)
            message(STATUS "${GAL_NAME}: ran '${_GAL_CLEAN_MAKE} clean' in in-source tree")
        else()
            string(STRIP "${_clean_stderr}" _clean_stderr)
            message(STATUS "${GAL_NAME}: '${_GAL_CLEAN_MAKE} clean' unavailable (${_clean_result}); "
                           "falling back to extension-based wipe")
        endif()

        # 1b-2. Extension-based fallback / safety net.
        #
        # Always runs, whether or not `clean` succeeded: it is harmless on an
        # already-clean tree, and it guarantees the wipe happens when `clean`
        # is unavailable. This is what keeps a forced rebuild from silently
        # re-installing stale archives.
        #
        # *.d is included because both upstream clean targets remove it
        # (compiler-generated dependency files); leaving them behind is the
        # main gap a plain *.o/*.a/*.exe list would have.
        set(_stale_artifacts "")
        foreach(_pattern "*.o" "*.obj" "*.a" "*.lib" "*.exe" "*.d" "*.so")
            file(GLOB_RECURSE _matched "${GAL_SOURCE_DIR}/${_pattern}")
            list(APPEND _stale_artifacts ${_matched})
        endforeach()
        if(_stale_artifacts)
            list(LENGTH _stale_artifacts _stale_count)
            message(STATUS "${GAL_NAME}: wiping ${_stale_count} stale build artifact(s) from in-source tree")
            file(REMOVE_RECURSE ${_stale_artifacts})
        else()
            message(STATUS "${GAL_NAME}: in-source tree clean, no stale artifacts to wipe")
        endif()
    endif()

    # 1c. Forced rebuild: wipe build artifacts that live INSIDE SOURCE_DIR.
    #
    # Some build systems cannot build out-of-source and leave their products
    # in the source tree. Those artifacts are NOT covered by the BINARY_DIR
    # wipe in step 1 (which only removes the external build tree), so a
    # forced rebuild would otherwise re-run the build on top of stale
    # generated files.
    #
    # This is an explicit, per-library allow-list rather than a glob: only the
    # paths a library declares here are removed, so submodule sources can
    # never be caught by accident. Paths may use the <SOURCE_DIR> placeholder,
    # which is expanded here because file(REMOVE_RECURSE) does not understand
    # ExternalProject's placeholders.
    if(GAL_FORCE_ACTIVE AND GAL_IN_SOURCE_ARTIFACTS)
        foreach(_artifact ${GAL_IN_SOURCE_ARTIFACTS})
            string(REPLACE "<SOURCE_DIR>" "${GAL_SOURCE_DIR}" _artifact_path "${_artifact}")
            if(EXISTS "${_artifact_path}")
                message(STATUS "${GAL_NAME}: wiping in-source artifact ${_artifact_path}")
                file(REMOVE_RECURSE "${_artifact_path}")
            endif()
        endforeach()
    endif()

    # 2. Build byproducts from the product file list (Ninja dependency tracking).
    set(_BYPRODUCTS "")
    foreach(_f ${GAL_PRODUCT_FILES})
        list(APPEND _BYPRODUCTS "${GAL_INSTALL_PREFIX}/${_f}")
    endforeach()

    # 3. Optional DEPENDS argument. Maps to ExternalProject_Add's DEPENDS, which
    #    establishes build ordering: the dependency target must complete before
    #    this target configures.
    #
    #    IMPORTANT: when a dependency was skipped by product-set detection
    #    (its products already exist), the wrapper returned early and that
    #    dependency's ExternalProject_Add target was never created. Passing
    #    its name to DEPENDS would then trigger
    #        "get_property could not find TARGET <dep>"
    #    at configure time. We therefore only forward dependency names whose
    #    corresponding target actually exists in the current build. When a
    #    dependency is skipped, its products are already on disk, so no
    #    build-order constraint is needed anyway.
    set(_DEPENDS_ARG "")
    if(GAL_DEPENDS)
        foreach(_dep ${GAL_DEPENDS})
            if(TARGET ${_dep})
                list(APPEND _DEPENDS_LIST ${_dep})
            endif()
        endforeach()
        if(_DEPENDS_LIST)
            set(_DEPENDS_ARG DEPENDS ${_DEPENDS_LIST})
        endif()
    endif()

    # 3b. Optional LOG_BUILD / LOG_INSTALL flags. When ON, ExternalProject_Add
    #     routes the build/install command through a generated .cmake script
    #     (executed via execute_process), bypassing the build system's $-
    #     parsing. This is required for make/shell variable references like
    #     $(CFLAGS) that would otherwise be mangled by Ninja's $-escaping.
    set(_LOG_ARGS "")
    if(GAL_LOG_BUILD)
        list(APPEND _LOG_ARGS LOG_BUILD ON)
    endif()
    if(GAL_LOG_INSTALL)
        list(APPEND _LOG_ARGS LOG_INSTALL ON)
    endif()

    # 4. (The default binary directory is now resolved in step 0, before
    #     product-set detection, so the force-rebuild path can wipe it.)

    # 5. Build-type flags from the conversion layer.
    galaxy_build_type_flags(_BT_FLAGS)

    # 5b. Pin the C++ standard for CMake-based dependencies.
    #
    # The main project enforces C++17 (server_design.md section 9.2,
    # "C++17 standard. Hard boundary: no C++20 features allowed"). A
    # CMake-based dependency that is configured WITHOUT an explicit
    # -DCMAKE_CXX_STANDARD picks its own default, and recent abseil/protobuf
    # releases default to C++20 on new toolchains. They then export
    # INTERFACE_COMPILE_FEATURES "cxx_std_20", which silently raises every
    # consumer target to -std=c++20.
    #
    # That breaks PCH reuse: galaxy_core compiles the single project-wide PCH
    # with C++17, while any module linking protobuf (net, chat, notification,
    # service) is bumped to C++20, and GCC rejects the stale PCH with
    #   error: ... .gch: not used because '__cplusplus' defined as '202002L'
    #         not '201703L' [-Werror=invalid-pch]
    # Pinning the standard here keeps the exported requirement at cxx_std_17
    # and every module at the same standard as the PCH.
    set(_GAL_CXX_STANDARD 17)

    # 6. Dispatch by build system.
    if(GAL_BUILD_SYSTEM STREQUAL "cmake")
        if(GAL_BUILD_IN_SOURCE)
            ExternalProject_Add(${GAL_NAME}
                SOURCE_DIR       "${GAL_SOURCE_DIR}"
                CMAKE_ARGS
                    -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
                    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
                    -DCMAKE_CXX_STANDARD=${_GAL_CXX_STANDARD}
                    ${GAL_CMAKE_ARGS}
                INSTALL_DIR      "${GAL_INSTALL_PREFIX}"
                ${_DEPENDS_ARG}
                ${_LOG_ARGS}
                BUILD_BYPRODUCTS ${_BYPRODUCTS}
                BUILD_IN_SOURCE  TRUE)
        else()
            ExternalProject_Add(${GAL_NAME}
                SOURCE_DIR       "${GAL_SOURCE_DIR}"
                BINARY_DIR       "${GAL_BINARY_DIR}"
                CMAKE_ARGS
                    -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
                    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
                    -DCMAKE_CXX_STANDARD=${_GAL_CXX_STANDARD}
                    ${GAL_CMAKE_ARGS}
                INSTALL_DIR      "${GAL_INSTALL_PREFIX}"
                ${_DEPENDS_ARG}
                ${_LOG_ARGS}
                BUILD_BYPRODUCTS ${_BYPRODUCTS}
            )
        endif()
    elseif(GAL_BUILD_SYSTEM STREQUAL "autotools")
        # Pass build-type flags as environment variables so configure records
        # them into the generated Makefile. cmake -E env sets the vars for the
        # configure process (and its make children inherit them).
        #
        # CONFIGURE_CMD overrides the default configure program. Standard
        # autotools uses <SOURCE_DIR>/configure; OpenSSL uses its own Perl-based
        # "perl <SOURCE_DIR>/Configure" script (same CFLAGS injection pattern,
        # just a different configure entry point).
        if(NOT GAL_CONFIGURE_CMD)
            set(GAL_CONFIGURE_CMD <SOURCE_DIR>/configure)
        endif()
        if(NOT GAL_BUILD_CMD)
            set(GAL_BUILD_CMD make)
        endif()
        if(NOT GAL_INSTALL_CMD)
            set(GAL_INSTALL_CMD make install)
        endif()
        ExternalProject_Add(${GAL_NAME}
            SOURCE_DIR       "${GAL_SOURCE_DIR}"
            BINARY_DIR       "${GAL_BINARY_DIR}"
            CONFIGURE_COMMAND
                "${CMAKE_COMMAND}" -E env
                    "CFLAGS=${_BT_FLAGS} ${GAL_EXTRA_CFLAGS}"
                    "CXXFLAGS=${_BT_FLAGS} ${GAL_EXTRA_CXXFLAGS}"
                    "${CMAKE_COMMAND}" -E chdir <BINARY_DIR>
                    ${GAL_CONFIGURE_CMD}
                        --prefix=<INSTALL_DIR>
                        ${GAL_CONFIGURE_ARGS}
            BUILD_COMMAND    "${CMAKE_COMMAND}" -E chdir <BINARY_DIR> ${GAL_BUILD_CMD}
            INSTALL_COMMAND  "${CMAKE_COMMAND}" -E chdir <BINARY_DIR> ${GAL_INSTALL_CMD}
            INSTALL_DIR      "${GAL_INSTALL_PREFIX}"
            ${_DEPENDS_ARG}
            ${_LOG_ARGS}
            BUILD_BYPRODUCTS ${_BYPRODUCTS})
    elseif(GAL_BUILD_SYSTEM STREQUAL "makefile")
        # In-source Makefile build (LuaJIT, QuickJS). Build-type flags are
        # injected as a make variable; the variable name depends on the
        # library's Makefile structure (analysed per-library per section 1.2):
        #   - QuickJS: CFLAGS_OPT (libquickjs.a is built via CFLAGS_NOLTO which
        #     is := -expanded from CFLAGS_OPT; overriding CFLAGS_OPT preserves
        #     the base CFLAGS including -fwrapv which is critical for QuickJS).
        #   - LuaJIT: analysed separately (see LuaJIT entry below).
        # CFLAGS_VAR selects the injection variable (default CFLAGS). When the
        # library's Makefile derives the target variable from CFLAGS via :=
        # (e.g. QuickJS's CFLAGS_NOLTO := CFLAGS_OPT), a bare command-line
        # override of CFLAGS_OPT would lose the Makefile's base CFLAGS. In that
        # case the caller sets CFLAGS_PREFIX and supplies BUILD_CMD with a
        # custom shell invocation that prepends $(CFLAGS) — the wrapper itself
        # cannot safely emit $(CFLAGS) because of multi-layer $-escaping
        # (CMake string -> Ninja -> shell). The BUILD_CMD override keeps the
        # shell quoting fully under the caller's control.
        if(NOT GAL_CFLAGS_VAR)
            set(GAL_CFLAGS_VAR "CFLAGS")
        endif()
        if(GAL_BUILD_CMD)
            set(_BUILD_COMMAND ${GAL_BUILD_CMD})
        else()
            set(_BUILD_COMMAND
                "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> make
                    "${GAL_CFLAGS_VAR}=${_BT_FLAGS}"
                    ${GAL_MAKE_VARS})
        endif()
        if(GAL_INSTALL_CMD)
            set(_INSTALL_COMMAND ${GAL_INSTALL_CMD})
        else()
            set(_INSTALL_COMMAND
                "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR>
                make install PREFIX=<INSTALL_DIR>)
        endif()
        ExternalProject_Add(${GAL_NAME}
            SOURCE_DIR       "${GAL_SOURCE_DIR}"
            CONFIGURE_COMMAND ""
            BUILD_COMMAND    ${_BUILD_COMMAND}
            INSTALL_COMMAND  ${_INSTALL_COMMAND}
            INSTALL_DIR      "${GAL_INSTALL_PREFIX}"
            ${_DEPENDS_ARG}
            ${_LOG_ARGS}
            BUILD_BYPRODUCTS ${_BYPRODUCTS}
            BUILD_IN_SOURCE  TRUE)
    elseif(GAL_BUILD_SYSTEM STREQUAL "header-only")
        # Header-only library (nlohmann/json, Boost). No compilation, no build
        # type, platform-independent. The install prefix is fixed to
        # ${ROOT}/release/{lib}/ (no BUILD_TYPE segment, no triplet segment —
        # section 1.2). CONFIGURE_COMMAND and BUILD_COMMAND default to a no-op
        # (`cmake -E true`); the caller supplies the INSTALL_COMMAND explicitly
        # (e.g. copy_directory for Boost's virtual headers dir, or a single file
        # copy for json). Boost overrides CONFIGURE_CMD (bootstrap.sh generates
        # the b2 engine) and BUILD_CMD (`b2 headers` populates the top-level
        # boost/ symlink tree that copy_directory then dereferences into real
        # files) — see the Boost entry below.
        if(NOT GAL_BINARY_DIR)
            set(GAL_BINARY_DIR "${CMAKE_BINARY_DIR}/${GAL_NAME}")
        endif()
        if(NOT GAL_CONFIGURE_CMD)
            set(GAL_CONFIGURE_CMD "${CMAKE_COMMAND}" -E true)
        endif()
        if(NOT GAL_BUILD_CMD)
            set(GAL_BUILD_CMD "${CMAKE_COMMAND}" -E true)
        endif()
        ExternalProject_Add(${GAL_NAME}
            SOURCE_DIR       "${GAL_SOURCE_DIR}"
            BINARY_DIR       "${GAL_BINARY_DIR}"
            CONFIGURE_COMMAND ${GAL_CONFIGURE_CMD}
            BUILD_COMMAND     ${GAL_BUILD_CMD}
            INSTALL_COMMAND  ${GAL_INSTALL_CMD}
            INSTALL_DIR      "${GAL_INSTALL_PREFIX}"
            ${_DEPENDS_ARG}
            ${_LOG_ARGS}
            BUILD_BYPRODUCTS ${_BYPRODUCTS})
    else()
        message(FATAL_ERROR
            "galaxy_add_thirdparty_library: unknown BUILD_SYSTEM "
            "'${GAL_BUILD_SYSTEM}' for library '${GAL_NAME}'")
    endif()
endfunction()

# ===========================================================================
# abseil-cpp (CMake, out-of-source build; dependency of Protobuf >= 4.22.0).
#
# Install prefix: ${ROOT}/${BUILD_TYPE}/abseil-cpp/${triplet}/
# Build type is injected by the conversion layer via -DCMAKE_BUILD_TYPE.
# ===========================================================================
set(ABSEIL_CPP_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/abseil-cpp/${GALAXY_PLATFORM_TRIPLE}")

# Product set: abseil-cpp installs ~93 static libraries (libabsl_*.a). libabsl_base.a
# is the representative core artifact; abslConfig.cmake is generated ONLY by the final
# `make install` step and proves the entire install completed successfully.
galaxy_add_thirdparty_library(
    NAME           abseil-cpp
    BUILD_SYSTEM   cmake
    SOURCE_DIR     "${GALAXY_SRC_DIR}/abseil-cpp"
    INSTALL_PREFIX "${ABSEIL_CPP_INSTALL_PREFIX}"
    CMAKE_ARGS
        -DABSL_BUILD_TESTING=OFF
        -DABSL_ENABLE_INSTALL=ON
        -DABSL_PROPAGATE_CXX_STD=ON
    PRODUCT_FILES
        "lib/libabsl_base${GALAXY_STATIC_LIB_SUFFIX}"
        "lib/cmake/absl/abslConfig.cmake"
)

# ===========================================================================
# OpenSSL (Configure + Make, out-of-source build).
#
# OpenSSL uses its own Perl-based Configure script (not autotools), but the
# build-type flag injection is identical to the autotools pattern: CFLAGS /
# CXXFLAGS are passed as environment variables to Configure, which records
# them into the generated Makefile. The wrapper's autotools branch handles
# this via CONFIGURE_CMD (overriding the default <SOURCE_DIR>/configure with
# "perl <SOURCE_DIR>/Configure").
#
# Key configure options (section 1.2 of server_design.md):
#   no-shared    - build static libraries only (no .so / .dll)
#   no-tests     - skip building the test suite
#   --libdir=lib - force library files into <prefix>/lib/ (OpenSSL defaults
#                  to lib64 on some 64-bit platforms)
#
# Build command: make -j (parallel build).
# Install command: make install_sw (software only, skip man pages).
#
# Install prefix: ${ROOT}/${BUILD_TYPE}/openssl/${triplet}/
# ===========================================================================
set(OPENSSL_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/openssl/${GALAXY_PLATFORM_TRIPLE}")

# Platform-specific OpenSSL target + make program.
#
# The first Configure argument is the TARGET (platform triplet in OpenSSL's own
# naming). On Unix the default (config script autodetect) is fine, but Windows
# builds MUST name the target explicitly:
#   MinGW-w64 64-bit -> "mingw64"   (32-bit would be "mingw")
#   MSVC             -> "VC-WIN64A"
# Without it OpenSSL misdetects the platform and the build fails.
#
# MinGW also has no GNU "make" on PATH by default — the MinGW-w64 toolchain
# ships "mingw32-make". MSYS2 users have a real make, but mingw32-make works in
# both, so prefer it for determinism.
#
# The build step uses the bounded job count GALAXY_NATIVE_MAKE_JOBS (see the
# "Parallelism" block above galaxy_platform_make). A bare -j is unbounded and
# OOMs on Windows; the count stays configurable so a large machine can still
# build at full parallelism.
if(WIN32 AND MINGW)
    set(_OPENSSL_TARGET "mingw64")
    set(_OPENSSL_MAKE   "mingw32-make")
elseif(WIN32)
    # MSVC: nmake, driven from the MSVC command prompt.
    set(_OPENSSL_TARGET "VC-WIN64A")
    set(_OPENSSL_MAKE   "nmake")
else()
    set(_OPENSSL_TARGET "")
    set(_OPENSSL_MAKE   "make")
endif()

galaxy_add_thirdparty_library(
    NAME           openssl
    BUILD_SYSTEM   autotools
    SOURCE_DIR     "${GALAXY_SRC_DIR}/openssl"
    INSTALL_PREFIX "${OPENSSL_INSTALL_PREFIX}"
    CONFIGURE_CMD  perl <SOURCE_DIR>/Configure ${_OPENSSL_TARGET}
    CONFIGURE_ARGS
        no-shared
        no-tests
        --libdir=lib
    BUILD_CMD      ${_OPENSSL_MAKE} ${GALAXY_NATIVE_MAKE_JOBS}
    INSTALL_CMD    ${_OPENSSL_MAKE} install_sw
    PRODUCT_FILES
        "include/openssl/ssl.h"
        "include/openssl/crypto.h"
        "include/openssl/evp.h"
        "lib/libssl${GALAXY_STATIC_LIB_SUFFIX}"
        "lib/libcrypto${GALAXY_STATIC_LIB_SUFFIX}"
)

# ===========================================================================
# nlohmann/json (header-only library, single-file copy).
#
# No compilation, no build type, platform-independent. The single amalgamated
# header lives at single_include/nlohmann/json.hpp in the source tree. The
# install command copies it to <prefix>/include/nlohmann/json.hpp, preserving
# the nlohmann/ directory level (section 1.2 of server_design.md requires the
# nlohmann/ level to be kept so the main project can target_include_directories
# the include/ root and #include <nlohmann/json.hpp>).
#
# Install prefix: ${ROOT}/release/nlohmann_json/
#   - lowercase "release" (literal, not CMAKE_BUILD_TYPE)
#   - no {lib} build-type segment, no triplet segment (header-only = platform
#     independent)
# ===========================================================================
set(NLOHMANN_JSON_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/release/nlohmann_json")

galaxy_add_thirdparty_library(
    NAME           nlohmann_json
    BUILD_SYSTEM   header-only
    SOURCE_DIR     "${GALAXY_SRC_DIR}/nlohmann_json"
    INSTALL_PREFIX "${NLOHMANN_JSON_INSTALL_PREFIX}"
    INSTALL_CMD    "${CMAKE_COMMAND}" -E make_directory <INSTALL_DIR>/include/nlohmann &&
                   "${CMAKE_COMMAND}" -E copy <SOURCE_DIR>/single_include/nlohmann/json.hpp <INSTALL_DIR>/include/nlohmann/json.hpp
    PRODUCT_FILES
        "include/nlohmann/json.hpp"
)

# ===========================================================================
# QuickJS (native Makefile, in-source build only).
#
# QuickJS's Makefile does not support out-of-source builds (OBJDIR is under
# the source tree), so BUILD_IN_SOURCE is mandatory. Switching build types
# requires `make clean` first because object files for one type would pollute
# the next build (section 1.2).
#
# Build-type injection analysis (section 1.2 requires confirming which Makefile
# variable carries optimisation flags):
#   - libquickjs.a is built from %.nolto.o objects (Makefile line 313).
#   - %.nolto.o is compiled with $(CFLAGS_NOLTO) (Makefile line 351).
#   - CFLAGS_NOLTO := $(CFLAGS_OPT)  (immediate expansion, line 170).
#   - CFLAGS_OPT   =  $(CFLAGS) -O2  (recursive expansion, line 169).
#   Therefore overriding CFLAGS_OPT propagates to CFLAGS_NOLTO and controls
#   libquickjs.a compilation. The override uses `make -e` with the value set
#   via `cmake -E env` as an environment variable; the value contains the make
#   variable reference $(CFLAGS) so the Makefile's base CFLAGS (including
#   -fwrapv, critical for QuickJS's signed-overflow behaviour) are preserved
#   rather than clobbered by a bare override.
#
# Ninja $-escaping: ExternalProject_Add writes BUILD_COMMAND into the Ninja
# build file, where a literal $ must be written as $$. CMake's ExternalProject
# auto-escapes $ to \$ which produces an illegal Ninja $-escape. The LOG_BUILD
# / LOG_INSTALL options route the command through a generated .cmake script
# file (executed via execute_process), bypassing Ninja's $-parsing entirely so
# $(CFLAGS) reaches make verbatim. This is the CMake-recommended approach for
# build commands containing make/shell variable references.
#
# Install layout (from Makefile install target):
#   <PREFIX>/lib/quickjs/libquickjs.a
#   <PREFIX>/include/quickjs/quickjs.h, quickjs-libc.h
#   <PREFIX>/bin/qjs, qjsc  (runtime tools, not needed by framework)
# Note: actual layout differs from the doc's first-draft product paths
# (include/quickjs.h, lib/libquickjs.a) — the Makefile installs into
# quickjs/ subdirectories. The doc is synced to match the source.
#
# Install prefix: ${ROOT}/${BUILD_TYPE}/quickjs/${triplet}/
# ===========================================================================
set(QUICKJS_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/quickjs/${GALAXY_PLATFORM_TRIPLE}")

galaxy_build_type_flags(_QUICKJS_BT_FLAGS)
# MinGW: prefer mingw32-make for the same reason as LuaJIT.
galaxy_platform_make(_QUICKJS_MAKE)
galaxy_add_thirdparty_library(
    NAME           quickjs
    BUILD_SYSTEM   makefile
    SOURCE_DIR     "${GALAXY_SRC_DIR}/quickjs"
    INSTALL_PREFIX "${QUICKJS_INSTALL_PREFIX}"
    CFLAGS_VAR     CFLAGS_OPT
    BUILD_CMD      "${CMAKE_COMMAND}" -E env "CFLAGS_OPT=\$(CFLAGS) ${_QUICKJS_BT_FLAGS}"
                   "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> ${_QUICKJS_MAKE} -e libquickjs.a
    INSTALL_CMD    "${CMAKE_COMMAND}" -E env "CFLAGS_OPT=\$(CFLAGS) ${_QUICKJS_BT_FLAGS}"
                   "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> ${_QUICKJS_MAKE} -e install PREFIX=<INSTALL_DIR>
    LOG_BUILD      ON
    LOG_INSTALL    ON
    BUILD_IN_SOURCE
    PRODUCT_FILES
        "include/quickjs/quickjs.h"
        "include/quickjs/quickjs-libc.h"
        "lib/quickjs/libquickjs${GALAXY_STATIC_LIB_SUFFIX}"
)

# ===========================================================================
# LuaJIT (native Makefile, in-source build only).
#
# LuaJIT's top-level Makefile delegates to src/Makefile. The build-type
# injection analysis (section 1.2 requires confirming which Makefile variable
# carries optimisation/debug flags):
#
# Final compile flags chain (src/Makefile):
#   TARGET_ACFLAGS = $(CCOPTIONS) ... $(TARGET_CFLAGS)   (line 230)
#   CCOPTIONS      = $(CCDEBUG) $(ASOPTIONS)             (line 191)
#   ASOPTIONS      = $(CCOPT) $(CCWARN) $(XCFLAGS) $(CFLAGS)  (line 190)
#
# So the effective flags are: $(CCDEBUG) $(CCOPT) $(CCWARN) $(XCFLAGS)
# $(CFLAGS) ... $(TARGET_CFLAGS).
#
# Build-type injection strategy:
#   - CCOPT defaults to "-O2 -fomit-frame-pointer" (src/Makefile line 38). For
#     Release we keep the default; for Debug we override CCOPT to "-O0".
#   - CCDEBUG defaults to empty (line 56). For Release we keep it empty; for
#     Debug we set CCDEBUG="-g".
#   - We do NOT use CFLAGS for injection: CFLAGS is appended AFTER CCOPT in
#     ASOPTIONS, so a bare CFLAGS="-O0 -g" for Debug would leave CCOPT's -O2
#     in the flag list (gcc takes the last -O, so -O0 would win, but the
#     resulting command line is messy and -fomit-frame-pointer would remain).
#     Overriding CCOPT directly is cleaner and matches LuaJIT's own design
#     (CCOPT is the documented optimisation knob, CCDEBUG the debug knob).
#
# No make variable references like $(CFLAGS) are needed in the injected values,
# so LOG_BUILD/LOG_INSTALL are NOT required (unlike QuickJS). The default
# wrapper path (BUILD_CMD via cmake -E chdir) works fine.
#
# BUILDMODE=static: LuaJIT defaults to "mixed" (static + dynamic). Section 1.2
# mandates static libraries only, so we force BUILDMODE=static to skip the
# shared library build entirely (reduces build time, avoids .so install).
#
# Install layout (from top-level Makefile, static mode):
#   <PREFIX>/lib/libluajit-5.1.a          (INSTALL_ANAME, line 56)
#   <PREFIX>/include/luajit-2.1/*.h       (INSTALL_DEFINC, line 42)
#   <PREFIX>/bin/luajit-<version>         (INSTALL_TNAME, line 54)
#   <PREFIX>/lib/pkgconfig/luajit.pc      (INSTALL_PCNAME, line 63)
#   <PREFIX>/share/luajit-2.1/jit/*.lua   (INSTALL_JITLIB, line 46)
# Note: headers install into include/luajit-2.1/ subdirectory (versioned),
# NOT directly into include/. The design doc's product path
# "include/{luajit,lua}.h" is synced below to match the actual layout.
#
# Install prefix: ${ROOT}/${BUILD_TYPE}/luajit/${triplet}/
# ===========================================================================
set(LUAJIT_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/luajit/${GALAXY_PLATFORM_TRIPLE}")

# Build-type flags for LuaJIT: CCOPT and CCDEBUG are set per build type.
# Release: CCOPT keeps Makefile default (-O2 -fomit-frame-pointer), CCDEBUG empty.
# Debug: CCOPT overridden to -O0, CCDEBUG set to -g.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_LUAJIT_CCOPT "-O0")
    set(_LUAJIT_CCDEBUG "-g")
else()
    set(_LUAJIT_CCOPT "-O2 -fomit-frame-pointer")
    set(_LUAJIT_CCDEBUG "")
endif()

# MinGW: LuaJIT's official install instructions require mingw32-make on Windows
# (the MinGW-w64 toolchain ships mingw32-make, not a GNU "make" on PATH).
galaxy_platform_make(_LUAJIT_MAKE)

# Windows install workaround.
#
# LuaJIT's TOP-LEVEL Makefile is POSIX-only — its own header says:
#     "Suitable for POSIX platforms (Linux, *BSD, OSX etc.).
#      ##### This Makefile is NOT useful for Windows! #####
#      For MSVC, please follow the instructions given in src/msvcbuild.bat.
#      For MinGW and Cygwin, cd to src and run make with the Makefile there."
# Concretely, two things break `make install` on Windows (verified against
# LuaJIT v2.1 Makefile):
#   1. The binary is named luajit.exe (src/Makefile: `LUAJIT_T= luajit.exe`
#      under `ifeq (Windows,$(TARGET_SYS))`), but the top-level Makefile
#      hard-codes `FILE_T= luajit` (no extension) in both the install recipe
#      `cd src && $(INSTALL_X) $(FILE_T) $(INSTALL_T)` and the dependency
#      `INSTALL_DEP= src/luajit`. Neither has a `|| :` fallback, so make fails
#      outright.
#   2. The build itself is fine: the top-level `default` rule just forwards to
#      `$(MAKE) -C src`, and BUILDMODE=static is honoured on Windows (src/
#      Makefile only overrides BUILDMODE when it is NOT already "static").
#
# The fix feeds the top-level Makefile the extension-less file name it expects
# by copying luajit.exe -> luajit before invoking install. Nothing in LuaJIT's
# own build system is modified; the remaining install steps (install, mkdir,
# sed, ln) all exist in an MSYS2 environment.
if(WIN32)
    set(_LUAJIT_INSTALL_CMD
        "${CMAKE_COMMAND}" -E copy
            <SOURCE_DIR>/src/luajit${GALAXY_EXE_SUFFIX}
            <SOURCE_DIR>/src/luajit
        && "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR>
            ${_LUAJIT_MAKE} install "PREFIX=<INSTALL_DIR>" "BUILDMODE=static")
else()
    set(_LUAJIT_INSTALL_CMD
        "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR>
            ${_LUAJIT_MAKE} install "PREFIX=<INSTALL_DIR>" "BUILDMODE=static")
endif()

galaxy_add_thirdparty_library(
    NAME           luajit
    BUILD_SYSTEM   makefile
    SOURCE_DIR     "${GALAXY_SRC_DIR}/luajit"
    INSTALL_PREFIX "${LUAJIT_INSTALL_PREFIX}"
    BUILD_CMD      "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> ${_LUAJIT_MAKE}
                   "CCOPT=${_LUAJIT_CCOPT}"
                   "CCDEBUG=${_LUAJIT_CCDEBUG}"
                   "BUILDMODE=static"
    INSTALL_CMD    ${_LUAJIT_INSTALL_CMD}
    BUILD_IN_SOURCE
    PRODUCT_FILES
        "include/luajit-2.1/luajit.h"
        "include/luajit-2.1/lua.h"
        "lib/libluajit-5.1${GALAXY_STATIC_LIB_SUFFIX}"
)

# ===========================================================================
# libbcrypt (CMake build system, project-authored library).
#
# libbcrypt is the OpenBSD bcrypt implementation extracted into the
# GalaxyFramework tree (blowfish.c, bcrypt.c verbatim from OpenBSD libc;
# portable_wrapper.c project-authored shim that backs arc4random_buf with
# OpenSSL RAND_bytes). It is brought in through ExternalProject_Add like every
# other third-party library (section 1.2: "technical specifications fully
# consistent with other third-party libraries"),
# participating in product-set detection and the FORCE_REBUILD_LIBBCRYPT
# manual rebuild trigger.
#
# Inter-library dependency (section 1.2 "inter-library dependency location
# mechanism"):
#   libbcrypt depends on OpenSSL's libcrypto (for RAND_bytes, called from
#   portable_wrapper.c). The dependency is satisfied by passing OpenSSL's
#   install prefix through CMAKE_PREFIX_PATH. Because OPENSSL_INSTALL_PREFIX
#   already contains ${GALAXY_BUILD_TYPE_LOWER}, Debug libbcrypt links Debug
#   libcrypto and Release libbcrypt links Release libcrypto — ABI consistency
#   is guaranteed by the path itself, no extra type-matching logic needed.
#
# Build-type injection: libbcrypt is a CMake project, so the build type is
# passed through -DCMAKE_BUILD_TYPE (the conversion layer's CMake row). The
# parent ExternalProject_Add inherits CMAKE_BUILD_TYPE from this project's
# configuration; no extra CFLAGS/CCOPT override is needed.
#
# Build order: DEPENDS openssl ensures OpenSSL is built and installed before
# libbcrypt configures (find_package(OpenSSL) would fail otherwise).
#
# Install layout (standard CMake install):
#   <PREFIX>/lib/libbcrypt.a
#   <PREFIX>/include/bcrypt.h
# ===========================================================================
set(LIBBCRYPT_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/libbcrypt/${GALAXY_PLATFORM_TRIPLE}")

galaxy_add_thirdparty_library(
    NAME           libbcrypt
    BUILD_SYSTEM   cmake
    SOURCE_DIR     "${GALAXY_SRC_DIR}/libbcrypt"
    INSTALL_PREFIX "${LIBBCRYPT_INSTALL_PREFIX}"
    CMAKE_ARGS
        -DCMAKE_PREFIX_PATH=${OPENSSL_INSTALL_PREFIX}
    DEPENDS openssl
    PRODUCT_FILES
        "include/bcrypt.h"
        "lib/libbcrypt${GALAXY_STATIC_LIB_SUFFIX}"
)

# ===========================================================================
# zlib (CMake build system, out-of-source build).
#
# zlib v1.3.2 ships a standard CMakeLists.txt. Build-type injection analysis
# (section 1.2 requires confirming build type is stably propagated):
#
#   - zlib's CMakeLists.txt (line 32-35) handles CMAKE_BUILD_TYPE itself
#     (defaults to Release when unset), but our wrapper passes
#     -DCMAKE_BUILD_TYPE explicitly, so the build type is always controlled by
#     the parent project — the conversion layer's CMake row applies directly.
#   - No CFLAGS/CCOPT override is needed; CMake's native CMAKE_BUILD_TYPE
#     handling propagates -O2 -DNDEBUG (Release) / -g -O0 (Debug) to the
#     compiler via CMAKE_C_FLAGS_RELEASE / CMAKE_C_FLAGS_DEBUG.
#
# Static-library-only enforcement (section 1.2 mandates static libraries):
#   zlib defaults to ZLIB_BUILD_SHARED=ON and ZLIB_BUILD_STATIC=ON (lines
#   23-24), i.e. it builds both shared and static. We override to
#   ZLIB_BUILD_SHARED=OFF ZLIB_BUILD_STATIC=ON to skip the shared library
#   entirely.
#
# Output name: on Linux the static library is "z" (zlib_static_suffix is
# empty outside WIN32, line 152-155), producing libz.a. CMAKE_DEBUG_POSTFIX
# is also WIN32-only, so Debug and Release both produce libz.a (no "d"
# suffix on Linux). This keeps the product path stable across build types.
#
# Install layout (standard CMake GNUInstallDirs):
#   <PREFIX>/lib/libz.a
#   <PREFIX>/include/zlib.h
#   <PREFIX>/include/zconf.h
# ===========================================================================
set(ZLIB_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/zlib/${GALAXY_PLATFORM_TRIPLE}")

# zlib's installed archive name differs per platform (upstream naming
# inconsistency, madler/zlib#652). Verified against madler/zlib CMakeLists.txt:
#     if(WIN32) set(zlib_static_suffix "s") endif()
#     MSVC  -> ARCHIVE_OUTPUT_NAME "libz${zlib_static_suffix}"  => libzs.lib
#     MinGW -> ARCHIVE_OUTPUT_NAME "z${zlib_static_suffix}"     => libzs.a
#     Unix  -> (no WIN32 suffix)    "z"                         => libz.a
# The "s" suffix exists so the static archive cannot be mistaken for the
# import/shared library. Keep this in sync with cmake/FindZLIB.cmake.
if(WIN32 AND MSVC)
    set(_ZLIB_STATIC_LIB "lib/libzs${GALAXY_STATIC_LIB_SUFFIX}")
elseif(WIN32)
    # MinGW-w64 (including MSYS2 UCRT64) emits libzs.a.
    set(_ZLIB_STATIC_LIB "lib/libzs${GALAXY_STATIC_LIB_SUFFIX}")
else()
    set(_ZLIB_STATIC_LIB "lib/libz${GALAXY_STATIC_LIB_SUFFIX}")
endif()

galaxy_add_thirdparty_library(
    NAME           zlib
    BUILD_SYSTEM   cmake
    SOURCE_DIR     "${GALAXY_SRC_DIR}/zlib"
    INSTALL_PREFIX "${ZLIB_INSTALL_PREFIX}"
    CMAKE_ARGS
        -DZLIB_BUILD_SHARED=OFF
        -DZLIB_BUILD_STATIC=ON
    PRODUCT_FILES
        "include/zlib.h"
        "include/zconf.h"
        "${_ZLIB_STATIC_LIB}"
)

# ===========================================================================
# SQLite3 (autosetup build system, similar to autotools, out-of-source build).
#
# SQLite3's official repository (sqlite/sqlite) uses "autosetup" — a
# configure-script-based build system similar to autotools. There is NO
# CMakeLists.txt; the build flow is:
#   ./configure --prefix=<dir> [--disable-shared] [options]
#   make
#   make install
#
# Build-type injection analysis (section 1.2 requires confirming build type
# is stably propagated):
#   auto.def line 28: `define CFLAGS [get-env CFLAGS {-O0 -g}]`
#   The configure script reads CFLAGS from the environment (defaulting to
#   "-O0 -g" if unset). The wrapper's autotools branch sets CFLAGS via
#   `cmake -E env "CFLAGS=..."`, so the build-type flags (-O2 -DNDEBUG for
#   Release, -g -O0 for Debug) are propagated through the environment into
#   configure, which records them into the generated Makefile. This is the
#   conversion layer's autotools row.
#
# SQLITE_THREADSAFE=0 (section 1.2 mandate):
#   The design doc requires SQLITE_THREADSAFE=0 (single-threaded mode).
#   Attempting to inject -DSQLITE_THREADSAFE=0 via CFLAGS does NOT work:
#   sqlite3's configure script independently adds -DSQLITE_THREADSAFE=1 to
#   OPT_FEATURE_FLAGS (because threading defaults to on), and OPT_FEATURE_FLAGS
#   is appended AFTER CFLAGS in the compile command, so the -DTHREADSAFE=1
#   wins (gcc takes the last -D). The correct way to disable threading is
#   configure's --disable-threadsafe option, which makes configure emit
#   -DSQLITE_THREADSAFE=0 in OPT_FEATURE_FLAGS instead of =1. We use that
#   option here, and do NOT inject -DSQLITE_THREADSAFE=0 via EXTRA_CFLAGS.
#
# Static-library-only enforcement:
#   configure --disable-shared skips the shared library build, leaving only
#   the static libsqlite3.a.
#
# Amalgamation generation:
#   The canonical source tree does NOT contain sqlite3.c/sqlite3.h; they are
#   generated during the build by tclsh (must be pre-installed, Tcl 8.5+).
#   Verified: tclsh 8.6.14 is available on this host.
#
# Install layout:
#   <PREFIX>/lib/libsqlite3.a
#   <PREFIX>/include/sqlite3.h
#   <PREFIX>/include/sqlite3ext.h
# ===========================================================================
set(SQLITE3_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/sqlite3/${GALAXY_PLATFORM_TRIPLE}")

# Platform-specific configure entry point + make program.
#
# Unix: <SOURCE_DIR>/configure is a POSIX shell script with a shebang and is
# directly executable.
#
# Windows: there is no shebang support, so the script must be launched through
# a shell explicitly (`sh`). MSYS2/MinGW provides sh.exe; this is the same
# "sh configure; make" flow SQLite's own docs prescribe for MinGW builds.
# The amalgamation step inside configure also needs tclsh on PATH.
if(WIN32)
    set(_SQLITE3_CONFIGURE_CMD sh <SOURCE_DIR>/configure)
else()
    set(_SQLITE3_CONFIGURE_CMD <SOURCE_DIR>/configure)
endif()
galaxy_platform_make(_SQLITE3_MAKE)

galaxy_add_thirdparty_library(
    NAME           sqlite3
    BUILD_SYSTEM   autotools
    SOURCE_DIR     "${GALAXY_SRC_DIR}/sqlite3"
    INSTALL_PREFIX "${SQLITE3_INSTALL_PREFIX}"
    CONFIGURE_CMD  ${_SQLITE3_CONFIGURE_CMD}
    CONFIGURE_ARGS --disable-shared --disable-threadsafe
    BUILD_CMD      ${_SQLITE3_MAKE}
    INSTALL_CMD    ${_SQLITE3_MAKE} install
    PRODUCT_FILES
        "include/sqlite3.h"
        "include/sqlite3ext.h"
        "lib/libsqlite3${GALAXY_STATIC_LIB_SUFFIX}"
)

# ===========================================================================
# Protobuf (CMake, out-of-source build; depends on abseil-cpp >= 4.22.0).
#
# Install prefix: ${ROOT}/${BUILD_TYPE}/protobuf/${triplet}/
# Build type is injected by the conversion layer via -DCMAKE_BUILD_TYPE.
#
# abseil-cpp dependency (section 1.2 "inter-library dependency location
# mechanism"):
#   protobuf's cmake/abseil-cpp.cmake locates abseil via
#   `find_package(absl CONFIG)`. We point it at the abseil install prefix
#   built above by passing -Dabsl_DIR=<abseil-prefix>/lib/cmake/absl (the
#   most direct method, recommended by abseil). Because the abseil prefix
#   already carries ${GALAXY_BUILD_TYPE_LOWER}, Debug protobuf links Debug
#   abseil and Release protobuf links Release abseil — ABI consistency is
#   guaranteed by the path. DEPENDS abseil-cpp ensures build order.
#
#   protobuf_LOCAL_DEPENDENCIES_ONLY=ON prevents FetchContent from
#   downloading abseil from GitHub (we must use our own built abseil, not a
#   fetched copy, to guarantee build-type matching).
#
# Static-library enforcement:
#   protobuf_BUILD_SHARED_LIBS=OFF builds STATIC libraries (the wrapper's
#   cmake branch does not set BUILD_SHARED_LIBS, so protobuf defaults to
#   static, but we set it explicitly for clarity).
#
# Debug postfix override:
#   protobuf sets protobuf_DEBUG_POSTFIX="d" by default, which would name the
#   Debug library libprotobuf-lited.a. Since build type is already encoded in
#   the install path (install/debug/ vs install/release/), the postfix is
#   redundant and would make product-set detection branch on build type. We
#   override it to empty so the library name is stable across build types
#   (libprotobuf-lite.a in both), consistent with the other libraries.
#
# zlib disabled:
#   libprotobuf-lite (the only runtime we use) does not link zlib; zlib is
#   only needed by the full libprotobuf for GZipInputStream. We disable
#   protobuf_WITH_ZLIB to avoid an unnecessary dependency.
#
# Product set (section 1.2):
#   <PREFIX>/include/google/protobuf/message_lite.h
#   <PREFIX>/lib/libprotobuf-lite.a
#   <PREFIX>/bin/protoc
#
# Note: protobuf also builds/installs libprotobuf, libprotoc, libupb and the
# upb code-generator plugins by default; these are harmless extras (protoc
# remains fully functional) and are not part of the mandatory product set.
# ===========================================================================
set(PROTOBUF_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/${GALAXY_BUILD_TYPE_LOWER}/protobuf/${GALAXY_PLATFORM_TRIPLE}")

galaxy_add_thirdparty_library(
    NAME           protobuf
    BUILD_SYSTEM   cmake
    SOURCE_DIR     "${GALAXY_SRC_DIR}/protobuf"
    INSTALL_PREFIX "${PROTOBUF_INSTALL_PREFIX}"
    CMAKE_ARGS
        -Dprotobuf_BUILD_SHARED_LIBS=OFF
        -Dprotobuf_BUILD_TESTS=OFF
        -Dprotobuf_BUILD_CONFORMANCE=OFF
        -Dprotobuf_BUILD_EXAMPLES=OFF
        -Dprotobuf_LOCAL_DEPENDENCIES_ONLY=ON
        -Dprotobuf_WITH_ZLIB=OFF
        -Dprotobuf_DEBUG_POSTFIX=
        -Dabsl_DIR=${ABSEIL_CPP_INSTALL_PREFIX}/lib/cmake/absl
    DEPENDS abseil-cpp
    PRODUCT_FILES
        "include/google/protobuf/message_lite.h"
        "lib/libprotobuf-lite${GALAXY_STATIC_LIB_SUFFIX}"
        "bin/protoc${GALAXY_EXE_SUFFIX}"
)

# ===========================================================================
# Boost (b2 build system, in-source build; header-only Asio/Beast/System).
#
# Install prefix: ${ROOT}/release/boost/  (header-only: no BUILD_TYPE segment,
# no triplet segment — section 1.2). Platform-independent and build-type-
# independent, so a single release install serves both Debug and Release main
# builds.
#
# src/boost/ MUST be the boostorg/boost superproject with all submodules
# initialised (`git submodule update --init`). The top-level boost/ header
# directory does NOT exist in a fresh checkout; it is populated by b2.
#
# Build flow (per section 1.2):
#   CONFIGURE:  ./bootstrap.sh   — builds the b2 engine + project-config.jam
#                                 (run in SOURCE_DIR; --prefix is irrelevant
#                                 since we never run `b2 install`, which would
#                                 also compile libboost_*.so).
#   BUILD:      ./b2 --build-dir=<BINARY_DIR> headers
#                                 — populates the top-level boost/ directory
#                                 with symlinks into libs/*/include/boost/
#                                 (e.g. boost/asio.hpp ->
#                                  ../libs/asio/include/boost/asio.hpp).
#   INSTALL:    copy_directory <SOURCE_DIR>/boost <INSTALL_DIR>/include/boost
#                                 — cmake -E copy_directory DEREFERENCES the
#                                 symlinks (verified: 16334 real files, 0
#                                 symlinks in the copy), so the installed
#                                 headers are self-contained real files.
#
# Why not `b2 install`: it would compile every libboost_* shared library
# (violates section 1.2's static-only rule and is enormous). We only need
# headers (Asio, Beast and System are header-only since Boost 1.69; System's
# compiled library is a stub), so `b2 headers` + copy_directory suffices.
#
# Note: `b2 headers` generates the full boost/ header tree (~16k files); the
# "only Asio/Beast/System" constraint in section 1.2 is a USAGE constraint on
# the main project (no #include of other components), not an install-tree
# pruning requirement — the prescribed copy_directory mechanism installs all
# headers by design.
#
# Product set (section 1.2):
#   <PREFIX>/include/boost/asio.hpp
#   <PREFIX>/include/boost/beast.hpp
#   <PREFIX>/include/boost/system/error_code.hpp
# ===========================================================================
set(BOOST_INSTALL_PREFIX
    "${GALAXY_THIRD_PARTY_INSTALL_ROOT}/release/boost")

# Platform-specific build engine bootstrap + invocation.
#
# Windows: bootstrap.bat builds b2.exe (there is no bootstrap.sh), and the
# engine must be told which toolchain to use via `toolset=gcc` for MinGW-w64
# (`toolset=msvc` is the default on Windows and would pick the wrong one).
# The .bat must be launched through cmd /c — CMake cannot execute a batch file
# directly as an ExternalProject command.
#
# Unix: unchanged — ./bootstrap.sh then ./b2.
#
# NOTE: the installed headers are platform-independent (the boost/config/*
# headers select the platform at PREPROCESSOR time, not at build time), so the
# release/ install tree produced on Linux can be reused as-is on Windows.
# Re-running b2 on Windows is supported but unnecessary.
if(WIN32)
    if(MINGW)
        set(_BOOST_TOOLSET "gcc")
    else()
        set(_BOOST_TOOLSET "msvc")
    endif()
    set(_BOOST_CONFIGURE_CMD
        "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> cmd /c bootstrap.bat ${_BOOST_TOOLSET})
    set(_BOOST_BUILD_CMD
        "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> ./b2.exe
        toolset=${_BOOST_TOOLSET} --build-dir=<BINARY_DIR> headers)
else()
    set(_BOOST_CONFIGURE_CMD
        "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> ./bootstrap.sh)
    set(_BOOST_BUILD_CMD
        "${CMAKE_COMMAND}" -E chdir <SOURCE_DIR> ./b2
        --build-dir=<BINARY_DIR> headers)
endif()

galaxy_add_thirdparty_library(
    NAME           boost
    BUILD_SYSTEM   header-only
    SOURCE_DIR     "${GALAXY_SRC_DIR}/boost"
    INSTALL_PREFIX "${BOOST_INSTALL_PREFIX}"
    CONFIGURE_CMD  ${_BOOST_CONFIGURE_CMD}
    BUILD_CMD      ${_BOOST_BUILD_CMD}
    # Artifacts that the Boost build system generates INSIDE the source tree
    # and that a forced rebuild must discard. Boost cannot build
    # out-of-source: `bootstrap` writes the b2 engine plus project-config.jam
    # at the root, and `b2 headers` populates the "virtual" top-level boost/
    # tree with links into libs/*/include/boost/.
    #
    # Why <SOURCE_DIR>/boost must be wiped (not merely refreshed):
    #   * The top-level boost/ tree is generated, never tracked in git —
    #     Boost docs call it a "virtual" directory "maintained automatically
    #     by B2"; `b2 headers` "creates or recreates" it.
    #   * After a version change the stale links point at headers that moved
    #     or no longer exist, and b2 then aborts with
    #         error: Link previously defined to another file
    #     (a documented failure mode when switching releases in place).
    #     Removing the tree first is what makes a forced rebuild actually
    #     pick up the new sources.
    #   * Boost maintainers state this is safe: "You can also always safely
    #     delete any of the symlinks and indeed the whole /boost folder of
    #     symlinks. Running b2 headers will always regenerate the symlinks."
    #
    # `b2 --clean` is NOT an option here: it only removes build products from
    # bin.v2/, and the `headers` target does not write there.
    #
    # b2/b2.exe/project-config.jam are listed so bootstrap re-runs from
    # scratch; they are regenerated by CONFIGURE_CMD.
    IN_SOURCE_ARTIFACTS
        <SOURCE_DIR>/boost
        <SOURCE_DIR>/b2
        <SOURCE_DIR>/b2.exe
        <SOURCE_DIR>/project-config.jam
    INSTALL_CMD    "${CMAKE_COMMAND}" -E copy_directory
                   <SOURCE_DIR>/boost <INSTALL_DIR>/include/boost
    PRODUCT_FILES
        "include/boost/asio.hpp"
        "include/boost/beast.hpp"
        "include/boost/system/error_code.hpp"
)

message(STATUS "GalaxyFramework third-party configuration complete.")
message(STATUS "  Platform triplet : ${GALAXY_PLATFORM_TRIPLE}")
message(STATUS "  Build type       : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Source dir       : ${GALAXY_SRC_DIR}")
message(STATUS "  Build dir        : ${CMAKE_BINARY_DIR}")
message(STATUS "  Install root     : ${GALAXY_THIRD_PARTY_INSTALL_ROOT}")
