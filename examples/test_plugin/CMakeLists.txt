# examples/test_plugin/CMakeLists.txt
#
# Dedicated C++ test plugin for the GalaxyFramework acceptance test suite
# (appendix C of the test plan). Built as an independent CMake project that
# only consumes sdk/sdk-cpp/galaxy_plugin.h (section 6.7 contract 5).
#
# The test plugin implements all 37 hooks (each logs + returns defaults) plus
# test-only RPCs that expose internal behaviours black-box tests cannot
# otherwise observe: galaxy_malloc round-trip (Sdk-04), strand identity
# (Sdk-07/Sdk-16), configurable hook sleep for timing verification
# (Sdk-08a~Sdk-08ak / E-05/E-06/E-13/E-25), and a tool-API smoke test
# (Api-01~Api-17). It does NOT link against the framework.
#
# Per section 9.2, this is an INDEPENDENT CMake project: the main framework
# never calls add_subdirectory(examples). Configure and build it with its own
# `cmake -B <dir> -S examples/test_plugin`, then deploy with
# `cmake --install <dir> --prefix examples/install-debug`. It is exempt from
# the framework-core -Werror rule (only -Wall -Wextra -Wpedantic apply, to
# demonstrate good practice).
#
# Install layout (section 9.1): the command-line prefix only goes as deep as
# examples/install-{type}/ — the demo name and platform triplet are spliced
# internally by this script so multiple demos share one prefix without
# collision. Layout: <prefix>/test_plugin/{platform-arch-compiler}/plugins/

cmake_minimum_required(VERSION 3.20)
project(galaxy_test_plugin C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The SDK header lives at <project>/sdk/sdk-cpp/.
get_filename_component(_GALAXY_SDK_CPP_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../sdk/sdk-cpp" ABSOLUTE)

# Platform/compiler triplet detection (shared with the main project and
# third_party per section 9.1).
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/GalaxyPlatform.cmake")
galaxy_detect_platform_triple(_GALAXY_TRIPLET)

add_library(test_plugin MODULE test_plugin.cpp)

target_include_directories(test_plugin PRIVATE "${_GALAXY_SDK_CPP_DIR}")

# Threads needed for std::this_thread::sleep_for in slow-hook simulation.
find_package(Threads REQUIRED)
target_link_libraries(test_plugin PRIVATE Threads::Threads)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    target_compile_options(test_plugin PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(test_plugin PRIVATE /W4)
endif()

# Position-independent code for MODULE libraries on UNIX.
if(UNIX)
    target_compile_options(test_plugin PRIVATE -fPIC)
endif()

# Produce test_plugin.so (not libtest_plugin.so) so the default logic.path =
# "plugins/test_plugin.so" matches the file name. Hidden visibility keeps the
# plugin's symbols off the global table; only the two entry points annotated
# GALAXY_PLUGIN_EXPORT are visible to dlsym.
set_target_properties(test_plugin PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# --- bad_plugin: independent module for B-06 (framework-range handler) ----
# Registers a handler for 0x0050 (framework business range) to verify the
# framework rejects it with FATAL + std::terminate() at startup. Built as a
# separate MODULE so the test harness can load it via config/server.json ->
# logic.path = "plugins/bad_plugin.so". Independent translation unit (not
# linked with test_plugin.cpp).
add_library(bad_plugin MODULE bad_plugin.c)

target_include_directories(bad_plugin PRIVATE "${_GALAXY_SDK_CPP_DIR}")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    target_compile_options(bad_plugin PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(bad_plugin PRIVATE /W4)
endif()

if(UNIX)
    target_compile_options(bad_plugin PRIVATE -fPIC)
endif()

set_target_properties(bad_plugin PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# --- bad_plugin_no_init: Sdk-06 (missing galaxy_plugin_init symbol) -------
# Only exports galaxy_plugin_shutdown; galaxy_plugin_init is absent so dlsym
# returns NULL and CppHost throws "missing galaxy_plugin_init/galaxy_plugin_shutdown
# exports". Built as a separate MODULE so the test harness can load it via
# config/server.json -> logic.path = "plugins/bad_plugin_no_init.so".
add_library(bad_plugin_no_init MODULE bad_plugin_no_init.c)

target_include_directories(bad_plugin_no_init PRIVATE "${_GALAXY_SDK_CPP_DIR}")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    target_compile_options(bad_plugin_no_init PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(bad_plugin_no_init PRIVATE /W4)
endif()

if(UNIX)
    target_compile_options(bad_plugin_no_init PRIVATE -fPIC)
endif()

set_target_properties(bad_plugin_no_init PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# --- bad_plugin_wrong_version: Sdk-13 (wrong ABI version, returns NULL) ---
# galaxy_plugin_init checks abiVersionMajor against 99 (a hypothetical
# incompatible version) and returns NULL on mismatch. CppHost throws
# "galaxy_plugin_init returned NULL hooks". Built as a separate MODULE so the
# test harness can load it via config/server.json ->
# logic.path = "plugins/bad_plugin_wrong_version.so".
add_library(bad_plugin_wrong_version MODULE bad_plugin_wrong_version.c)

target_include_directories(bad_plugin_wrong_version PRIVATE "${_GALAXY_SDK_CPP_DIR}")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    target_compile_options(bad_plugin_wrong_version PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(bad_plugin_wrong_version PRIVATE /W4)
endif()

if(UNIX)
    target_compile_options(bad_plugin_wrong_version PRIVATE -fPIC)
endif()

set_target_properties(bad_plugin_wrong_version PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# Install rule. Per section 9.1, the command-line install prefix only goes as
# deep as examples/install-{type}/ — the demo name and platform triplet are
# spliced internally by this script.
get_filename_component(_GALAXY_DEMO_NAME "${CMAKE_CURRENT_SOURCE_DIR}" NAME)

install(TARGETS test_plugin bad_plugin bad_plugin_no_init bad_plugin_wrong_version
        LIBRARY DESTINATION ${_GALAXY_DEMO_NAME}/${_GALAXY_TRIPLET}/plugins
        RUNTIME DESTINATION ${_GALAXY_DEMO_NAME}/${_GALAXY_TRIPLET}/plugins)
