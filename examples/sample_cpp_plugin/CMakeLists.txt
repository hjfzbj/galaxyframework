# examples/sample_cpp_plugin/CMakeLists.txt
#
# Minimal C++ plugin example (section 6.6 of server_design.md).
#
# Builds a dynamically-loadable plugin (MODULE library) that the C++ host
# (src/host/cpp_host/) loads at startup via the `logic.path` config key. The
# plugin only consumes sdk/sdk-cpp/galaxy_plugin.h; it does NOT link against
# the framework (section 6.7 contract 5: plugins reference only galaxy_plugin.h).
#
# Per section 9.2, this is an INDEPENDENT CMake project: the main framework
# never calls add_subdirectory(examples). Configure and build it with its own
# `cmake -B <dir> -S examples/sample_cpp_plugin`, then deploy the plugin with
# `cmake --install <dir> --prefix <runtime-dir>`. It is exempt from the
# framework-core -Werror rule (only -Wall -Wextra -Wpedantic apply, to
# demonstrate good practice).
#
# Build-output and install paths honour the two principles in section 9.1:
# (1) the build directory is the command line's call (this script never sets
#     CMAKE_BINARY_DIR / output-directory redirection into the source tree);
# (2) the install prefix is the command line's call (this script only defines
#     the RELATIVE layout under that prefix: the plugin goes to `plugins/`).
# A developer runs the server from a runtime directory that contains the
# server executable and a sibling `plugins/` folder; `logic.path` resolves
# relative to the executable directory (section 6.4), so installing the
# plugin to `<runtime-dir>/plugins/` makes it load with zero extra config.

cmake_minimum_required(VERSION 3.20)
project(galaxy_sample_cpp_plugin CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The SDK header lives at <project>/sdk/sdk-cpp/. Resolve it relative to this
# file (CMAKE_CURRENT_LIST_DIR, NOT CMAKE_SOURCE_DIR) so the include path is
# correct whether this project is the top-level project or — in future —
# pulled into another tree.
get_filename_component(_GALAXY_SDK_CPP_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../sdk/sdk-cpp" ABSOLUTE)

# Platform/compiler triplet detection (shared with the main project and
# third_party per section 9.1). The install layout isolates each demo under
# {platform-arch-compiler}/ — matching the main project's install layout — so
# that a single install prefix can hold multiple platform builds side by side
# without collision (section 9.1 "示例工程的维护与 SDK 交付").
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/GalaxyPlatform.cmake")
galaxy_detect_platform_triple(_GALAXY_TRIPLET)

add_library(sample_cpp_plugin MODULE sample_plugin.cpp)

target_include_directories(sample_cpp_plugin PRIVATE "${_GALAXY_SDK_CPP_DIR}")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
   CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR MINGW)
    target_compile_options(sample_cpp_plugin PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(sample_cpp_plugin PRIVATE /W4)
endif()

# Position-independent code for MODULE libraries on UNIX (Linux/macOS). MinGW
# DLLs are position-independent by the platform's own mechanism and MSVC does
# not use -fPIC, so only the UNIX branch sets it.
if(UNIX)
    target_compile_options(sample_cpp_plugin PRIVATE -fPIC)
endif()

# Produce sample_cpp_plugin.so (not libsample_cpp_plugin.so) so the default
# logic.path = "plugins/sample_cpp_plugin.so" matches the file name. Hidden
# visibility keeps the plugin's symbols off the global table; only the two
# entry points annotated GALAXY_PLUGIN_EXPORT are visible to dlsym.
set_target_properties(sample_cpp_plugin PROPERTIES
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# Install rule. The plugin is a MODULE library: on Linux/macOS it is a .so
# (LIBRARY), on Windows a .dll (RUNTIME). Per section 9.1, the command-line
# install prefix only goes as deep as examples/install-{type}/ — the demo name
# and platform triplet are spliced internally by this script so that multiple
# demos can share a single install-{type}/ prefix without collision.
#
# Layout: <prefix>/{demo-name}/{platform-arch-compiler}/plugins/
# The demo name is extracted from the source directory name (not hard-coded)
# so this convention generalizes to future demos without per-demo edits.
#
# To deploy the plugin next to galaxy_server, copy the .so/.dll from
# <prefix>/{demo-name}/{triplet}/plugins/ into the main project's
# install-{type}/{triplet}/plugins/ folder.
get_filename_component(_GALAXY_DEMO_NAME "${CMAKE_CURRENT_SOURCE_DIR}" NAME)

install(TARGETS sample_cpp_plugin
        LIBRARY DESTINATION ${_GALAXY_DEMO_NAME}/${_GALAXY_TRIPLET}/plugins
        RUNTIME DESTINATION ${_GALAXY_DEMO_NAME}/${_GALAXY_TRIPLET}/plugins)
