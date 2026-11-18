# src/service/CMakeLists.txt
#
# galaxy_service: the framework service aggregation layer (development plan
# step 6 batch 2, server_design.md section 6.1). Implements IGalaxyService by
# delegating to the business engines and core utilities. This is the adapter
# layer that bridges IGalaxyService's camelCase API to the engines' mixed
# snake_case/camelCase signatures, extracts the caller playerId from the
# RuntimeContext bridge for the implicit-playerId APIs (section 6.5 / deferred
# item 25), and aggregates cross-engine data for GDPR export/delete (deferred
# item 37).
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common   (PUBLIC) - global compile options (-Wall -Wextra
#                                -Wpedantic -Werror, -fPIC, C++17,
#                                BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug)
#                                and the include/galaxy/ interface directory.
#   * galaxy_core     (PUBLIC) - logging (log/logger.hpp), crypto_utils,
#                                cron_parser, timer_scheduler, message_factory,
#                                session/session_manager, galaxy_export.h /
#                                galaxy_version.h headers.
#   * galaxy_account  (PUBLIC) - AccountEngine (wallet, profile, sessions,
#                                GDPR export/delete, mark_dirty/save_player_data)
#   * galaxy_room     (PUBLIC) - RoomEngine (room control + queries, kick,
#                                send_room_signal)
#   * galaxy_match    (PUBLIC) - MatchEngine (cancel, queue size)
#   * galaxy_leaderboard (PUBLIC) - LeaderboardEngine (full API + GDPR iteration)
#   * galaxy_tournament  (PUBLIC) - TournamentEngine
#   * galaxy_chat      (PUBLIC) - ChatEngine (channel join/leave/send/history)
#   * galaxy_notification (PUBLIC) - NotificationEngine
#   * galaxy_storage   (PUBLIC) - StorageEngine (caller_player_id extraction)
#   * galaxy_http      (PUBLIC) - HttpClient
#   * galaxy_db        (PRIVATE) - Database/Statement/DbIoThread (transitively
#                                  via account/storage for direct SQL access)
#   * nlohmann_json::nlohmann_json (PRIVATE) - GDPR JSON merge in exportAccount
#   * Protobuf::libprotobuf-lite (PRIVATE) - MessageLite (decodeMessage/encodeMessage)
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_SERVICE_SOURCES
    galaxy_service.cpp
)

add_library(galaxy_service STATIC ${_GALAXY_SERVICE_SOURCES})
add_library(GalaxyFramework::galaxy_service ALIAS galaxy_service)

# ---- Dependencies ----------------------------------------------------------
# All engine dependencies are PUBLIC because galaxy_service exposes their types
# in its public header (galaxy_service.hpp forward-declares every engine class;
# consumers that construct GalaxyServiceImpl need the full definitions, which
# come transitively from the engine PUBLIC links).
target_link_libraries(galaxy_service
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_account
        galaxy_room
        galaxy_match
        galaxy_leaderboard
        galaxy_tournament
        galaxy_chat
        galaxy_notification
        galaxy_storage
        galaxy_http
    PRIVATE
        galaxy_db
        nlohmann_json::nlohmann_json
        protobuf::libprotobuf-lite
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: this module's own directory (so consumers write
# #include "galaxy_service.hpp"). The include/galaxy/ directory (for
# IGalaxyService.h / types.h) is already PUBLIC on galaxy_common.
target_include_directories(galaxy_service
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_service produces GALAXY_API symbols (via IGalaxyService.h); GALAXY_EXPORTS
# marks the producing side on Windows. Required for PCH reuse compatibility.
target_compile_definitions(galaxy_service PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_service REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_service PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# =============================================================================
# galaxy_bootstrap: server lifecycle assembly (section 9.2 / step 7).
# =============================================================================
# Owns main() / run_server() (section 9.2: the galaxy_server executable carries
# NO business source files; main() lives in a module library). Kept as a
# separate library from galaxy_service to avoid a circular dependency:
# galaxy_cpp_host already PUBLIC-links galaxy_service (CppHost's public header
# references GalaxyServiceImpl), so galaxy_service cannot link galaxy_cpp_host
# back. galaxy_bootstrap sits above both and links them without forming a cycle:
#   galaxy_bootstrap -> galaxy_cpp_host -> galaxy_service -> (engines, core, ...)
#
# Sources:
#   * server_bootstrap.cpp - startup sequence (section 3.1), shutdown sequence
#                            (section 2.6), signal handling, host loading
#                            (section 6.4), GlobalStrandMonitor timer
#                            (deferred item 31), fatal callback wiring
#                            (deferred items 29/30), touch_session activity hook
#                            (deferred item 38), console command dispatch
#                            (section 2.6).
#   * console_thread.cpp   - console thread (section 2.6 / section 3.1): bare
#                            thread reading stdin, enforcing 1KB input limit,
#                            posting commands to the global strand.
add_library(galaxy_bootstrap STATIC
    server_bootstrap.cpp
    console_thread.cpp
)
add_library(GalaxyFramework::galaxy_bootstrap ALIAS galaxy_bootstrap)

target_link_libraries(galaxy_bootstrap
    PUBLIC
        galaxy_service
        galaxy_cpp_host
    PRIVATE
        nlohmann_json::nlohmann_json
        protobuf::libprotobuf-lite
)

# GALAXY_EXPORTS: required for PCH reuse compatibility with galaxy_core
# (the PCH was compiled with this define; consumers must match or the PCH
# is rejected under -Werror=invalid-pch).
target_compile_definitions(galaxy_bootstrap PRIVATE GALAXY_EXPORTS)

# Include directories: this module's own directory (for server_bootstrap.hpp)
# plus the galaxy_cpp_host include for CppHost (transitively PUBLIC on
# galaxy_cpp_host, but repeated here for clarity).
target_include_directories(galaxy_bootstrap
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# PCH reuse (section 9.2): reuse galaxy_core's precompiled header.
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_bootstrap REUSE_FROM galaxy_core)
endif()

set_target_properties(galaxy_bootstrap PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
