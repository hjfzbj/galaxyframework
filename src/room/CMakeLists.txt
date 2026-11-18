# src/room/CMakeLists.txt
#
# galaxy_room: the room management engine static library (development plan
# step 5, server_design.md section 2.2). Provides the per-room state machine
# (Room) with seat management, PREPARING/PLAYING phase transitions, prepare
# and all-disconnect timers, encrypted-room password check, label/metadata
# updates, signal delivery and owner transfer; plus the engine manager
# (RoomEngine) that owns the global room table, the player->room mapping, the
# monotonic room-id allocator, the fixed world-chat room (id=0) and the
# strand-isolated hook dispatch (section 3.2 / 6.2).
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common (PUBLIC) - global compile options (-Wall -Wextra
#                              -Wpedantic -Werror, -fPIC, C++17,
#                              BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug)
#                              and the include/galaxy/ interface directory
#                              (galaxy/types.h for RoomSummary)
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp), config
#                              (config/config_loader.hpp for RoomConfig),
#                              utils/platform/platform.hpp (steady_now_ms) and
#                              the generated galaxy_export.h / galaxy_version.h
#   * galaxy_net   (PUBLIC)  - the room_engine.hpp public header includes
#                              session.hpp (GlobalStrand typedef); the net
#                              module owns the Session / SessionManager types
#   * Boost::headers (PUBLIC) - room.hpp / room_engine.hpp expose boost::asio
#                               types (strand, io_context, steady_timer) in
#                               their public interface
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_ROOM_SOURCES
    room.cpp
    room_engine.cpp
)

add_library(galaxy_room STATIC ${_GALAXY_ROOM_SOURCES})
add_library(GalaxyFramework::galaxy_room ALIAS galaxy_room)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options and the include/galaxy/
# interface directory. galaxy_core is PUBLIC because the room headers expose
# core headers (galaxy_export.h, config_loader.hpp, log/logger.hpp). galaxy_net
# is PUBLIC because room_engine.hpp includes session.hpp (GlobalStrand) in its
# public interface. Boost::headers is PUBLIC because room.hpp / room_engine.hpp
# expose boost::asio types (strand, io_context, steady_timer).
target_link_libraries(galaxy_room
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the room module's own directory (so consumers write
# #include "room.hpp" / "room_engine.hpp"). The generated include directory
# (galaxy_export.h / galaxy_version.h) is already PUBLIC on galaxy_core and
# propagates transitively.
target_include_directories(galaxy_room
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_room produces GALAXY_API symbols; GALAXY_EXPORTS marks the producing
# side on Windows. Required for PCH reuse compatibility: galaxy_core compiles
# its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_room PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_room REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_room PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
