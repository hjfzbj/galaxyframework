# src/tournament/CMakeLists.txt
#
# galaxy_tournament: the tournament system engine static library (development
# plan step 5 batch 3, server_design.md section 2.8). Provides the tournament
# table, per-tournament leaderboard association ("tournament:<id>",
# resetSchedule=""), state-transition timers (SCHEDULED->ACTIVE->ENDED), the
# join / submit-score lifecycle, onTournamentEnded hook dispatch and UUID v4
# generation via OpenSSL RAND_bytes.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common (PUBLIC) - global compile options (-Wall -Wextra
#                              -Wpedantic -Werror, -fPIC, C++17,
#                              BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug)
#                              and the include/galaxy/ interface directory
#                              (galaxy/types.h for TournamentConfig /
#                              TournamentInfo)
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp) and the generated
#                              galaxy_export.h / galaxy_version.h
#   * galaxy_net   (PUBLIC)  - tournament_engine.hpp includes session.hpp
#                              (GlobalStrand) in its public interface
#   * Boost::headers (PUBLIC) - tournament_engine.hpp exposes boost::asio types
#                               (steady_timer, io_context)
#   * galaxy_leaderboard (PRIVATE) - tournament_engine.cpp includes
#                              leaderboard_engine.hpp for associated leaderboard
#                              lifecycle (createLeaderboard / updateScore); the
#                              header only forward-declares LeaderboardEngine
#                              UUID v4 generation uses galaxy::core::utils::
#                              generate_uuid (section 6.1), which lives in
#                              galaxy_core and links OpenSSL::Crypto there; no
#                              direct OpenSSL dependency is needed here.
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_TOURNAMENT_SOURCES
    tournament_engine.cpp
)

add_library(galaxy_tournament STATIC ${_GALAXY_TOURNAMENT_SOURCES})
add_library(GalaxyFramework::galaxy_tournament ALIAS galaxy_tournament)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options and the include/galaxy/
# interface directory. galaxy_core is PUBLIC because the tournament header
# exposes core headers (galaxy_export.h) and the .cpp uses log/logger.hpp.
# galaxy_net is PUBLIC because tournament_engine.hpp includes session.hpp
# (GlobalStrand) in its public interface. Boost::headers is PUBLIC because
# tournament_engine.hpp exposes boost::asio types (steady_timer, io_context).
# galaxy_leaderboard is PRIVATE: only the .cpp touches leaderboard_engine
# directly. UUID generation uses galaxy_core's crypto_utils (transitively
# available via the PUBLIC galaxy_core link), so no direct OpenSSL link.
target_link_libraries(galaxy_tournament
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
    PRIVATE
        galaxy_leaderboard
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the tournament module's own directory (so consumers write
# #include "tournament_engine.hpp"). The generated include directory
# (galaxy_export.h / galaxy_version.h) is already PUBLIC on galaxy_core and
# propagates transitively.
target_include_directories(galaxy_tournament
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_tournament produces GALAXY_API symbols; GALAXY_EXPORTS marks the
# producing side on Windows. Required for PCH reuse compatibility: galaxy_core
# compiles its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_tournament PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_tournament REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_tournament PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
