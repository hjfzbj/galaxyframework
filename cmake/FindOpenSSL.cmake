# FindOpenSSL.cmake
# Locate the OpenSSL static library installation (section 1.2 + section 9 of
# server_design.md).
# Install prefix: third_party/install/${GALAXY_3RDPARTY_CONFIG}/openssl/{platform-triplet}/
# Layout: include/openssl/{ssl,crypto,evp}.h, lib/lib{ssl,crypto}.a
# Built with no-shared (static only), no-tests, --libdir=lib.
#
# Output variables:
#   OPENSSL_INCLUDE_DIR     - the include directory containing openssl/
#   OPENSSL_SSL_LIBRARY     - libssl static library
#   OPENSSL_CRYPTO_LIBRARY  - libcrypto static library
#   OPENSSL_LIBRARIES       - both libraries
#   OPENSSL_FOUND           - TRUE if all artifacts exist

find_path(OPENSSL_INCLUDE_DIR
    NAMES openssl/ssl.h openssl/crypto.h openssl/evp.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/openssl/${GALAXY_PLATFORM_TRIPLE}/include"
    NO_DEFAULT_PATH)

find_library(OPENSSL_SSL_LIBRARY
    NAMES ssl
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/openssl/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

find_library(OPENSSL_CRYPTO_LIBRARY
    NAMES crypto
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/openssl/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

set(OPENSSL_LIBRARIES ${OPENSSL_SSL_LIBRARY} ${OPENSSL_CRYPTO_LIBRARY})

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(OpenSSL
    DEFAULT_MSG OPENSSL_SSL_LIBRARY OPENSSL_CRYPTO_LIBRARY OPENSSL_INCLUDE_DIR)

if(OPENSSL_FOUND)
    message(STATUS "OpenSSL: ${OPENSSL_SSL_LIBRARY}, ${OPENSSL_CRYPTO_LIBRARY}")
else()
    message(FATAL_ERROR
        "OpenSSL install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/openssl/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/openssl/{ssl,crypto,evp}.h, lib/lib{ssl,crypto}.a\n"
        "Rebuild OpenSSL from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_OPENSSL=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_OPENSSL=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
