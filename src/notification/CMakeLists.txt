# src/notification/CMakeLists.txt
#
# galaxy_notification: the notification system engine static library
# (development plan step 5 batch 3, server_design.md section 2.7). Provides the
# notification store dispatch (async persistent writes with drop-on-full
# degradation), online-player realtime push, cursor-paginated pull queries,
# mark-read / delete mutations and retention cleanup. The notification engine
# has no host pointer (no hooks).
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common (PUBLIC) - global compile options (-Wall -Wextra
#                              -Wpedantic -Werror, -fPIC, C++17,
#                              BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug)
#                              and the include/galaxy/ interface directory
#                              (galaxy/types.h for Notification)
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp), config
#                              (config/config_loader.hpp for NotificationConfig)
#                              and the generated galaxy_export.h /
#                              galaxy_version.h
#   * galaxy_net   (PUBLIC)  - notification_engine.hpp includes session.hpp
#                              (GlobalStrand, Session) in its public interface
#   * Boost::headers (PUBLIC) - notification_engine.hpp includes boost/asio.hpp
#                               (strand reference type)
#   * galaxy_db    (PRIVATE) - notification_engine.cpp includes db_io_thread.hpp
#                              and sqlite_database.hpp for persistence, pull
#                              queries (post_read), mark-read / delete
#                              (ImmediateSave) and cleanup (NotificationWrite)
#   * protobuf::libprotobuf-lite (PRIVATE) - notification_engine.cpp includes
#                              framework/notification.pb.h (NotificationPush)
#                              and serializes it via MessageFactory for the
#                              realtime online push (section 2.7). The proto
#                              sources are compiled into galaxy_net; this link
#                              only provides the runtime headers + symbols.
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_NOTIFICATION_SOURCES
    notification_engine.cpp
)

add_library(galaxy_notification STATIC ${_GALAXY_NOTIFICATION_SOURCES})
add_library(GalaxyFramework::galaxy_notification ALIAS galaxy_notification)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options and the include/galaxy/
# interface directory. galaxy_core is PUBLIC because the notification header
# exposes core headers (galaxy_export.h) and the .cpp uses log/logger.hpp +
# config_loader.hpp. galaxy_net is PUBLIC because notification_engine.hpp
# includes session.hpp (GlobalStrand, Session) in its public interface.
# Boost::headers is PUBLIC because notification_engine.hpp includes
# boost/asio.hpp. galaxy_db is PRIVATE: only the .cpp touches db_io_thread /
# sqlite_database directly.
target_link_libraries(galaxy_notification
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
    PRIVATE
        galaxy_db
        protobuf::libprotobuf-lite
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the notification module's own directory (so consumers write
# #include "notification_engine.hpp"). The generated include directory
# (galaxy_export.h / galaxy_version.h) is already PUBLIC on galaxy_core and
# propagates transitively.
target_include_directories(galaxy_notification
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_notification produces GALAXY_API symbols; GALAXY_EXPORTS marks the
# producing side on Windows. Required for PCH reuse compatibility: galaxy_core
# compiles its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_notification PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_notification REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_notification PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
