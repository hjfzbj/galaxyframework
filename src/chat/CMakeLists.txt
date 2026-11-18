# src/chat/CMakeLists.txt
#
# galaxy_chat: the chat system engine static library (development plan step 5
# batch 3, server_design.md section 2.4). Provides the channel table (world /
# room / DM), message persistence dispatch (async, drop-on-full), per-player
# DM-channel caps, the world-channel per-player cooldown, the onChatMessage
# hook dispatch and cursor-paginated history queries.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common (PUBLIC) - global compile options (-Wall -Wextra
#                              -Wpedantic -Werror, -fPIC, C++17,
#                              BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug)
#                              and the include/galaxy/ interface directory
#                              (galaxy/types.h for ChatMessage)
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp), config
#                              (config/config_loader.hpp for ChatConfig),
#                              utils/platform/platform.hpp (system_now_ms) and
#                              the generated galaxy_export.h / galaxy_version.h
#   * galaxy_net   (PUBLIC)  - chat_engine.hpp includes session.hpp
#                              (GlobalStrand, Session) in its public interface
#   * Boost::headers (PUBLIC) - chat_engine.hpp exposes boost::asio types
#                               (steady_timer is not used here, but the strand
#                               reference type is asio-derived)
#   * galaxy_db    (PRIVATE) - chat_engine.cpp includes db_io_thread.hpp and
#                              sqlite_database.hpp for message persistence and
#                              history reads (DbTaskType::NotificationWrite,
#                              post_read)
#   * galaxy_room  (PRIVATE) - chat_engine.cpp includes room_engine.hpp for
#                              world/room channel member resolution
#                              (RoomEngine::get_room_players); the header only
#                              forward-declares RoomEngine
#   * protobuf::libprotobuf-lite (PRIVATE) - chat_engine.cpp includes
#                              framework/chat.pb.h (ChatMessagePush) and
#                              serializes it via MessageFactory for the realtime
#                              online broadcast (section 2.4). The proto sources
#                              are compiled into galaxy_net; this link only
#                              provides the runtime headers + symbols.
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_CHAT_SOURCES
    chat_engine.cpp
)

add_library(galaxy_chat STATIC ${_GALAXY_CHAT_SOURCES})
add_library(GalaxyFramework::galaxy_chat ALIAS galaxy_chat)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options and the include/galaxy/
# interface directory. galaxy_core is PUBLIC because the chat header exposes
# core headers (galaxy_export.h) and the .cpp uses log/logger.hpp +
# config_loader.hpp. galaxy_net is PUBLIC because chat_engine.hpp includes
# session.hpp (GlobalStrand) in its public interface. Boost::headers is PUBLIC
# because chat_engine.hpp exposes boost::asio types.
# galaxy_db and galaxy_room are PRIVATE: only the .cpp touches db_io_thread /
# sqlite_database and room_engine directly. protobuf::libprotobuf-lite is
# PRIVATE: only the .cpp includes framework/chat.pb.h for the realtime
# broadcast frame build.
target_link_libraries(galaxy_chat
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
    PRIVATE
        galaxy_db
        galaxy_room
        protobuf::libprotobuf-lite
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the chat module's own directory (so consumers write
# #include "chat_engine.hpp"). The generated include directory
# (galaxy_export.h / galaxy_version.h) is already PUBLIC on galaxy_core and
# propagates transitively.
target_include_directories(galaxy_chat
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_chat produces GALAXY_API symbols; GALAXY_EXPORTS marks the producing
# side on Windows. Required for PCH reuse compatibility: galaxy_core compiles
# its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_chat PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_chat REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_chat PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
