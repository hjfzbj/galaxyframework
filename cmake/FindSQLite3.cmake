# FindSQLite3.cmake
# Locate the SQLite3 static library installation (section 1.2 + section 9 of
# server_design.md).
# Install prefix: third_party/install/${GALAXY_3RDPARTY_CONFIG}/sqlite3/{platform-triplet}/
# Layout: include/sqlite3.h, lib/libsqlite3.a
# Built with SQLITE_THREADSAFE=0 (single-thread, db_io design).
#
# Output variables:
#   SQLite3_INCLUDE_DIR  - the include directory
#   SQLite3_LIBRARY      - the static library
#   SQLite3_FOUND        - TRUE if both header and library exist

find_path(SQLite3_INCLUDE_DIR
    NAMES sqlite3.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/sqlite3/${GALAXY_PLATFORM_TRIPLE}/include"
    NO_DEFAULT_PATH)

find_library(SQLite3_LIBRARY
    NAMES sqlite3
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/sqlite3/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(SQLite3
    DEFAULT_MSG SQLite3_LIBRARY SQLite3_INCLUDE_DIR)

if(SQLite3_FOUND)
    message(STATUS "SQLite3: ${SQLite3_LIBRARY}")
else()
    message(FATAL_ERROR
        "SQLite3 install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/sqlite3/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/sqlite3.h, lib/libsqlite3.a\n"
        "Rebuild SQLite3 from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_SQLITE3=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_SQLITE3=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
