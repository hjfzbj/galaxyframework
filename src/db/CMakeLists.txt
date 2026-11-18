# src/db/CMakeLists.txt
#
# galaxy_db: the database persistence module (development plan step 3).
# Provides the SQLite RAII wrapper (sqlite_database) and the single db_io
# thread with its FIFO write-task scheduler and 4 queue-full policies
# (db_io_thread). The wallet_ledger audit trail is written/read directly by
# AccountEngine (append_ledger / get_wallet_ledger) using Database/Statement;
# the LedgerEntry row struct lives in the public galaxy/types.h.
# See server_design.md sections 3.1 (thread model), 5.2 (persistence
# scheduling), 5.3 (storage/wallet schema).

set(_GALAXY_DB_SOURCES
    sqlite_database.cpp
    db_io_thread.cpp
)

add_library(galaxy_db STATIC ${_GALAXY_DB_SOURCES})
add_library(GalaxyFramework::galaxy_db ALIAS galaxy_db)

# galaxy_db depends on galaxy_core for logging, configuration and the
# platform adaptation layer (system_now_ms). The dependency is PUBLIC so
# that galaxy_storage (which links galaxy_db) also inherits galaxy_core's
# headers transitively. SQLite is a PRIVATE dependency: only the .cpp
# files in this module include <sqlite3.h> directly.
target_link_libraries(galaxy_db
    PUBLIC
        galaxy_common
        GalaxyFramework::galaxy_core
    PRIVATE
        SQLite::SQLite3
)

# Public include: src/db/ itself (so consumers write
# #include "sqlite_database.hpp" etc.). The generated include dir
# (galaxy_export.h) is inherited PUBLIC-ly from galaxy_core.
target_include_directories(galaxy_db
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Mark galaxy_db as the producing side for its own exported symbols on
# Windows; on Linux the visibility attribute is unconditional.
target_compile_definitions(galaxy_db PRIVATE GALAXY_EXPORTS)

# Hide all symbols by default; only GALAXY_API-annotated symbols are
# exported (section 9.2, consistent with galaxy_core).
set_target_properties(galaxy_db PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
