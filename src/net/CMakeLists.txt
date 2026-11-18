# src/net/CMakeLists.txt
#
# galaxy_net: the network layer static library (development plan step 4,
# server_design.md section 4). Provides the connection abstraction, binary
# frame parser, transparent gzip compression, protobuf message factory,
# TCP/WebSocket transports with optional TLS, listeners, the per-connection
# session state machine (two-phase handshake, heartbeat tracking, version
# check) and the global session table with heartbeat scan timer.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_core  (PUBLIC)  - logging, config, concurrency primitives
#                              (IoContextPool, TimerScheduler, GlobalStrandMonitor)
#   * Boost::headers (PUBLIC) - Asio / Beast / SSL are header-only
#   * ZLIB::ZLIB   (PRIVATE) - gzip compression (compression.cpp)
#   * OpenSSL::SSL / OpenSSL::Crypto (PRIVATE) - TLS connections and listeners
#   * protobuf::libprotobuf-lite (PRIVATE) - framework message (de)serialization
#
# Protobuf generation (section 9.1): framework.proto is compiled to lite C++
# via galaxy_proto_generate(); the generated sources are PRIVATE to galaxy_net
# and emitted under build/generated/.
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; every
# module reuses it. Boost.Beast is intentionally absent from the core PCH (it is
# network-layer only) and is compiled normally by the net sources that need it.

# ---- Sources ---------------------------------------------------------------
# Core sources always compiled.
set(_GALAXY_NET_SOURCES
    frame.cpp
    compression.cpp
    message_factory.cpp
    tcp_connection.cpp
    tcp_listener.cpp
    tls_context_manager.cpp
    session.cpp
    session_manager.cpp
)

# WebSocket sources are compiled only when GALAXY_ENABLE_WS is ON (section 9.2
# build option). When disabled the ws_*.cpp/.hpp files are simply omitted from
# the library; no other net source includes them.
if(GALAXY_ENABLE_WS)
    list(APPEND _GALAXY_NET_SOURCES
        ws_connection.cpp
        ws_listener.cpp)
endif()

add_library(galaxy_net STATIC ${_GALAXY_NET_SOURCES})
add_library(GalaxyFramework::galaxy_net ALIAS galaxy_net)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options (-Wall -Wextra -Wpedantic
# -Werror, -fPIC, C++17, BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug).
# galaxy_core is PUBLIC because the net headers expose core types (e.g.
# IoContextPool in the listener headers) and include core headers
# ("log/logger.hpp", "concurrency/io_context_pool.hpp").
target_link_libraries(galaxy_net
    PUBLIC
        galaxy_common
        galaxy_core
        Boost::headers
    PRIVATE
        ZLIB::ZLIB
        OpenSSL::SSL
        OpenSSL::Crypto
        protobuf::libprotobuf-lite
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the net module's own directory (so consumers write
# #include "session.hpp" etc.) and the generated header directory
# (galaxy_export.h / galaxy_version.h used by net headers;
# framework/framework.pb.h used by the .cpp files).
target_include_directories(galaxy_net
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${GALAXY_GENERATED_INCLUDE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_net produces GALAXY_API symbols; GALAXY_EXPORTS marks the producing
# side on Windows. It is also required for PCH reuse compatibility: galaxy_core
# compiles its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_net PRIVATE GALAXY_EXPORTS)

# ---- Protobuf generation (section 9.1 / section 4.6) -----------------------
# Generate lite C++ from all framework proto files. The generated .pb.cc are
# compiled as part of galaxy_net; the .pb.h are consumed by message_factory.cpp,
# session.cpp, and are available to engine modules that link galaxy_net
# (PUBLIC include of GALAXY_GENERATED_INCLUDE_DIR exposes the headers).
#
# framework.proto    - Heartbeat / VersionCheck / Logout (0x0001-0x0004)
# account.proto      - Login / Register / Reconnect / RefreshToken / DeviceAuth
#                      / CustomAuth / ChangePassword (0x0010-0x0016)
# room.proto         - CreateRoom / JoinRoom / QuickJoin / LeaveRoom / SetReady
#                      / RoomList (0x0020-0x002B)
# chat.proto         - JoinChannel / LeaveChannel / SendChannelMessage /
#                      GetChannelHistory / ChatMessagePush (0x0040-0x0048)
# match.proto        - MatchEnqueue / MatchCancel (0x0060-0x0063)
# notification.proto - GetNotifications / MarkNotificationsRead /
#                      DeleteNotifications / NotificationPush (0x0080-0x0086)
# tournament.proto   - CreateTournament / CancelTournament / JoinTournament /
#                      SubmitTournamentScore / GetTournamentInfo /
#                      GetTournamentList (0x00A0-0x00AB)
galaxy_proto_generate(galaxy_net _GALAXY_NET_PROTO_SRCS
    framework/framework.proto
    framework/account.proto
    framework/room.proto
    framework/chat.proto
    framework/match.proto
    framework/notification.proto
    framework/tournament.proto)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header. The spec mandates a single project-
# wide PCH owned by galaxy_core; modules reuse it rather than defining their
# own. Beast/OpenSSL/zlib are deliberately not in the core PCH and are compiled
# normally by the net sources that use them.
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_net REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
# Hide all symbols by default; only GALAXY_API-annotated symbols are exported.
set_target_properties(galaxy_net PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
