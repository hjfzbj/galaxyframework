# FindLuaJIT.cmake
# Locate the LuaJIT static library installation (section 1.2 + section 9 of
# server_design.md).
# Install prefix: third_party/install/${GALAXY_3RDPARTY_CONFIG}/luajit/{platform-triplet}/
# Layout: include/luajit-2.1/{luajit,lua}.h, lib/libluajit-5.1.a
# Note: headers are nested under a versioned subdirectory (luajit-2.1/).
#
# Output variables:
#   LUAJIT_INCLUDE_DIR  - the include directory containing luajit-2.1/
#   LUAJIT_LIBRARY      - libluajit-5.1.a static library
#   LUAJIT_FOUND        - TRUE if both header and library exist

find_path(LUAJIT_INCLUDE_DIR
    NAMES luajit.h lua.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/luajit/${GALAXY_PLATFORM_TRIPLE}/include/luajit-2.1"
    NO_DEFAULT_PATH)

find_library(LUAJIT_LIBRARY
    NAMES luajit-5.1
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/luajit/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LuaJIT
    DEFAULT_MSG LUAJIT_LIBRARY LUAJIT_INCLUDE_DIR)

if(LUAJIT_FOUND)
    message(STATUS "LuaJIT: ${LUAJIT_LIBRARY}")
else()
    message(FATAL_ERROR
        "LuaJIT install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/luajit/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/luajit-2.1/{luajit,lua}.h, lib/libluajit-5.1.a\n"
        "Rebuild LuaJIT from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_LUAJIT=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_LUAJIT=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
