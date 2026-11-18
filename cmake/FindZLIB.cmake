# FindZLIB.cmake
# Locate the zlib static library installation (section 1.2 + section 9 of
# server_design.md).
# Install prefix: third_party/install/${GALAXY_3RDPARTY_CONFIG}/zlib/{platform-triplet}/
# Layout: include/zlib.h, include/zconf.h, lib/libz.a
#
# Output variables:
#   ZLIB_INCLUDE_DIR  - the include directory
#   ZLIB_LIBRARY      - the static library
#   ZLIB_FOUND        - TRUE if both header and library exist

find_path(ZLIB_INCLUDE_DIR
    NAMES zlib.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/zlib/${GALAXY_PLATFORM_TRIPLE}/include"
    NO_DEFAULT_PATH)

find_library(ZLIB_LIBRARY
    # zlib's installed archive name is platform-dependent (upstream naming
    # inconsistency, madler/zlib#652). Its CMake build appends an "s" suffix to
    # the static archive on WIN32, so MinGW installs libzs.a and MSVC installs
    # libzs.lib; Unix installs libz.a. Accept all of them.
    NAMES z zlib zlibstatic zs
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/zlib/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(ZLIB
    DEFAULT_MSG ZLIB_LIBRARY ZLIB_INCLUDE_DIR)

if(ZLIB_FOUND)
    message(STATUS "ZLIB: ${ZLIB_LIBRARY}")
else()
    message(FATAL_ERROR
        "zlib install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/zlib/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/zlib.h, lib/libz.a\n"
        "Rebuild zlib from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_ZLIB=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_ZLIB=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
