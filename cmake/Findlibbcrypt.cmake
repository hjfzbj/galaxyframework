# Findlibbcrypt.cmake
# Locate the libbcrypt static library installation (section 1.2 + section 9 of
# server_design.md).
# libbcrypt is extracted from OpenBSD (not a git submodule) and managed by the
# third_party project via ExternalProject. Install prefix:
#   third_party/install/${GALAXY_3RDPARTY_CONFIG}/libbcrypt/{platform-triplet}/
# Layout: include/bcrypt.h, lib/libbcrypt.a
#
# Output variables:
#   libbcrypt_INCLUDE_DIR  - the include directory
#   libbcrypt_LIBRARY      - the static library
#   libbcrypt_FOUND        - TRUE if both header and library exist

find_path(libbcrypt_INCLUDE_DIR
    NAMES bcrypt.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/libbcrypt/${GALAXY_PLATFORM_TRIPLE}/include"
    NO_DEFAULT_PATH)

find_library(libbcrypt_LIBRARY
    NAMES bcrypt
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/libbcrypt/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(libbcrypt
    DEFAULT_MSG libbcrypt_LIBRARY libbcrypt_INCLUDE_DIR)

if(libbcrypt_FOUND)
    message(STATUS "libbcrypt: ${libbcrypt_LIBRARY}")
else()
    message(FATAL_ERROR
        "libbcrypt install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/libbcrypt/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/bcrypt.h, lib/libbcrypt.a\n"
        "Rebuild libbcrypt from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_LIBBCRYPT=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_LIBBCRYPT=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
