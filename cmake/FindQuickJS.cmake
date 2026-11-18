# FindQuickJS.cmake
# Locate the QuickJS static library installation (section 1.2 + section 9 of
# server_design.md).
# Install prefix: third_party/install/${GALAXY_3RDPARTY_CONFIG}/quickjs/{platform-triplet}/
# Layout: include/quickjs/quickjs.h, lib/quickjs/libquickjs.a
# Note: both headers and library are nested under a quickjs/ subdirectory.
#
# Output variables:
#   QUICKJS_INCLUDE_DIR  - the include directory containing quickjs/
#   QUICKJS_LIBRARY      - libquickjs.a static library
#   QUICKJS_FOUND        - TRUE if both header and library exist

find_path(QUICKJS_INCLUDE_DIR
    NAMES quickjs/quickjs.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/quickjs/${GALAXY_PLATFORM_TRIPLE}/include"
    NO_DEFAULT_PATH)

find_library(QUICKJS_LIBRARY
    NAMES quickjs
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/quickjs/${GALAXY_PLATFORM_TRIPLE}/lib/quickjs"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(QuickJS
    DEFAULT_MSG QUICKJS_LIBRARY QUICKJS_INCLUDE_DIR)

if(QUICKJS_FOUND)
    message(STATUS "QuickJS: ${QUICKJS_LIBRARY}")
else()
    message(FATAL_ERROR
        "QuickJS install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/quickjs/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/quickjs/quickjs.h, lib/quickjs/libquickjs.a\n"
        "Rebuild QuickJS from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_QUICKJS=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_QUICKJS=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
