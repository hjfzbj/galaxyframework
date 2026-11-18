# src/match/CMakeLists.txt
#
# galaxy_match: the matchmaking scheduler engine static library (development
# plan step 5 batch 3, server_design.md section 2.5). Provides the match pool,
# per-player match entry, criteria-expansion state, the periodic match-request
# timer, the criteria-expansion timer, host hook dispatch (onMatchEnqueued /
# onMatchRequest / onMatchCriteriaExpand / onMatchCanceled / onMatchSuccess)
# and auto-start room creation via the room engine.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common (PUBLIC) - global compile options (-Wall -Wextra
#                              -Wpedantic -Werror, -fPIC, C++17,
#                              BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug)
#                              and the include/galaxy/ interface directory
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp), config
#                              (config/config_loader.hpp for MatchmakerConfig /
#                              RoomConfig), utils/platform/platform.hpp
#                              (steady_now_ms) and the generated
#                              galaxy_export.h / galaxy_version.h
#   * galaxy_net   (PUBLIC)  - match_engine.hpp includes session.hpp
#                              (GlobalStrand) in its public interface
#   * Boost::headers (PUBLIC) - match_engine.hpp exposes boost::asio types
#                               (steady_timer, io_context)
#   * galaxy_room  (PRIVATE) - match_engine.cpp includes room_engine.hpp for
#                              auto-start room creation
#                              (RoomEngine::create_room); the header only
#                              forward-declares RoomEngine
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_MATCH_SOURCES
    match_engine.cpp
)

add_library(galaxy_match STATIC ${_GALAXY_MATCH_SOURCES})
add_library(GalaxyFramework::galaxy_match ALIAS galaxy_match)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options and the include/galaxy/
# interface directory. galaxy_core is PUBLIC because the match header exposes
# core headers (galaxy_export.h) and the .cpp uses log/logger.hpp +
# config_loader.hpp + platform.hpp. galaxy_net is PUBLIC because
# match_engine.hpp includes session.hpp (GlobalStrand) in its public
# interface. Boost::headers is PUBLIC because match_engine.hpp exposes
# boost::asio types (steady_timer, io_context). galaxy_room is PRIVATE: only
# the .cpp touches room_engine directly.
target_link_libraries(galaxy_match
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
    PRIVATE
        galaxy_room
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the match module's own directory (so consumers write
# #include "match_engine.hpp"). The generated include directory
# (galaxy_export.h / galaxy_version.h) is already PUBLIC on galaxy_core and
# propagates transitively.
target_include_directories(galaxy_match
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_match produces GALAXY_API symbols; GALAXY_EXPORTS marks the producing
# side on Windows. Required for PCH reuse compatibility: galaxy_core compiles
# its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_match PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_match REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_match PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
