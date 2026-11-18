# src/leaderboard/CMakeLists.txt
#
# galaxy_leaderboard: the leaderboard engine static library (development plan
# step 5, server_design.md section 2.3). Provides a single-board sort engine
# (Leaderboard) with dual-index score/player maps, ordinal ranking, "best"
# policy, saturating int64 arithmetic and capacity eviction, plus the engine
# manager (LeaderboardEngine) that owns all boards and performs snapshot
# serialize/restore with a big-endian version header and CRC32 trailer.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp) and the generated
#                              galaxy_export.h / galaxy_version.h headers
#   * galaxy_net   (PUBLIC)  - leaderboard_engine.hpp includes session.hpp
#                              (GlobalStrand) for the cron-driven reset timer
#                              executor (section 2.3 resetSchedule)
#   * Boost::headers (PUBLIC) - leaderboard_engine.hpp includes boost/asio.hpp
#                              and boost/asio/steady_timer.hpp for the per-board
#                              reset timer (section 2.3 resetSchedule)
#   * ZLIB::ZLIB   (PRIVATE) - CRC32 of the snapshot trailer (leaderboard_engine.cpp)
#
# Note: the cron-driven periodic reset (section 2.3 resetSchedule) requires
# boost::asio::steady_timer and the global strand executor, so the module now
# links Boost::headers and galaxy_net publicly (the timer type appears in the
# public header).
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_LEADERBOARD_SOURCES
    leaderboard.cpp
    leaderboard_engine.cpp
)

add_library(galaxy_leaderboard STATIC ${_GALAXY_LEADERBOARD_SOURCES})
add_library(GalaxyFramework::galaxy_leaderboard ALIAS galaxy_leaderboard)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options (-Wall -Wextra -Wpedantic
# -Werror, -fPIC, C++17, BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug) and the
# include/galaxy/ interface directory. galaxy_core is PUBLIC because the
# leaderboard headers expose core headers (galaxy_export.h) and the .cpp files
# use log/logger.hpp.
target_link_libraries(galaxy_leaderboard
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
    PRIVATE
        ZLIB::ZLIB
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the leaderboard module's own directory (so consumers write
# #include "leaderboard.hpp" / "leaderboard_engine.hpp"). The generated include
# directory (galaxy_export.h / galaxy_version.h) is already PUBLIC on
# galaxy_core and propagates transitively.
target_include_directories(galaxy_leaderboard
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_leaderboard produces GALAXY_API symbols; GALAXY_EXPORTS marks the
# producing side on Windows. Required for PCH reuse compatibility: galaxy_core
# compiles its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_leaderboard PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_leaderboard REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_leaderboard PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
