# src/storage/CMakeLists.txt
#
# galaxy_storage: the structured key-value storage engine (development plan
# step 3). Provides collection/key/owner-organised blob storage with
# permission control and optimistic concurrency. See server_design.md
# section 5.3.

set(_GALAXY_STORAGE_SOURCES
    storage_engine.cpp
)

add_library(galaxy_storage STATIC ${_GALAXY_STORAGE_SOURCES})
add_library(GalaxyFramework::galaxy_storage ALIAS galaxy_storage)

# galaxy_storage depends on galaxy_db (for DbIoThread, Database, Statement)
# and galaxy_core (for logging, platform). Both are PUBLIC so consumers
# inherit the transitive headers.
target_link_libraries(galaxy_storage
    PUBLIC
        galaxy_common
        GalaxyFramework::galaxy_db
)

# Public include: src/storage/ itself.
target_include_directories(galaxy_storage
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Mark galaxy_storage as the producing side for its own exported symbols.
target_compile_definitions(galaxy_storage PRIVATE GALAXY_EXPORTS)

# Hide all symbols by default; only GALAXY_API-annotated symbols are
# exported (section 9.2, consistent with galaxy_core).
set_target_properties(galaxy_storage PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
