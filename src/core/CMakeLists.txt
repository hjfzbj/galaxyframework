# src/core/CMakeLists.txt
#
# galaxy_core: the framework's foundational static library (development plan
# step 2). Provides the platform adaptation layer, logging, configuration
# parsing, concurrency primitives and core utilities. See server_design.md
# sections 3.1/3.2 (concurrency), 7 (logging), 8 (config), 9.1 (platform
# adaptation layer).

# Gather sources from every core submodule. Sources are listed per-submodule
# only to keep the mapping readable; they all compile into one library.
set(_GALAXY_CORE_SOURCES
    utils/platform/platform.cpp
    log/logger.cpp
    log/log_sink_console.cpp
    log/log_sink_file.cpp
    config/config_loader.cpp
    concurrency/io_context_pool.cpp
    concurrency/timer_scheduler.cpp
    concurrency/compute_pool.cpp
    concurrency/global_strand_monitor.cpp
    utils/crypto_utils.cpp
    utils/cron_parser.cpp
)

add_library(galaxy_core STATIC ${_GALAXY_CORE_SOURCES})
add_library(GalaxyFramework::galaxy_core ALIAS galaxy_core)

# All targets link galaxy_common for the global compile options, -fPIC,
# C++17, BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug, etc.
target_link_libraries(galaxy_core
    PUBLIC
        galaxy_common
        Boost::headers
    PRIVATE
        OpenSSL::SSL
        OpenSSL::Crypto
        nlohmann_json::nlohmann_json
        ${CMAKE_DL_LIBS}
)

# Public include: src/core/ itself (so consumers write #include "log/logger.hpp"
# etc.). The generated include dir (galaxy_export.h, galaxy_version.h,
# galaxy_config.h) is also PUBLIC: these headers are framework-wide and every
# module that links galaxy_core needs GALAXY_API for symbol visibility.
target_include_directories(galaxy_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${GALAXY_GENERATED_INCLUDE_DIR}
)

# Use the generated export header (section 9.2 unified export macros). The
# GALAXY_EXPORTS define marks galaxy_core as the producing side on Windows.
target_compile_definitions(galaxy_core PRIVATE GALAXY_EXPORTS)

# PCH (section 9.2): galaxy_core owns the single project-wide PCH header.
# Only stable third-party headers and common base headers go in.
set(GALAXY_PCH_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/galaxy_core_pch.hpp" CACHE STRING "" FORCE)
if(EXISTS "${GALAXY_PCH_HEADER}")
    target_precompile_headers(galaxy_core PRIVATE "${GALAXY_PCH_HEADER}")
endif()

# Hide all symbols by default; only GALAXY_API-annotated symbols are exported
# (section 1.2 symbol visibility, section 9.2 export macros). This is a static
# library so it mainly matters once it is linked into a shared object / the
# plugin ABI surface, but the visibility is set here for consistency.
set_target_properties(galaxy_core PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
