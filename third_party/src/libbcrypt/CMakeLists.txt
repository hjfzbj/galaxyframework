# libbcrypt - portable OpenBSD bcrypt extracted into the GalaxyFramework tree.
#
# Source files:
#   blowfish.c          - verbatim from OpenBSD lib/libc/crypt/blowfish.c
#   bcrypt.c            - verbatim from OpenBSD lib/libc/crypt/bcrypt.c
#   blf.h               - verbatim from OpenBSD include/blf.h
#   bcrypt.h            - project-authored public header
#   portable_wrapper.c  - project-authored portable shim (arc4random_buf via
#                         OpenSSL RAND_bytes, explicit_bzero via volatile
#                         memset)
#
# This is a standard, standalone CMake project brought in via
# ExternalProject_Add by the parent third_party/CMakeLists.txt, consistent with
# every other third-party library (section 1.2 of server_design.md mandates
# "technical specifications fully consistent with other third-party libraries").
# It participates in the product-set detection + manual rebuild trigger pattern
# (FORCE_REBUILD_LIBBCRYPT) and receives its OpenSSL dependency through
# CMAKE_PREFIX_PATH (the inter-library dependency location mechanism defined
# in section 1.2).
#
# Inputs supplied by the parent ExternalProject_Add invocation:
#   -DCMAKE_INSTALL_PREFIX=<install prefix>   (mandatory)
#   -DCMAKE_BUILD_TYPE=<Debug|Release>        (mandatory, single-config)
#   -DCMAKE_PREFIX_PATH=<openssl install prefix>  (mandatory, carries the
#       same build-type segment so Debug links Debug OpenSSL, Release links
#       Release OpenSSL — ABI consistency guaranteed by path)
#
# Why find_package(OpenSSL) instead of hard-coding the OpenSSL path:
#   The previous implementation re-derived the platform triplet and built the
#   OpenSSL prefix string locally. This duplicated the parent's triplet logic
#   and could not carry the build-type segment (it pointed at a non-existent
#   install/openssl/<triplet> path with no release/debug segment). Using
#   find_package(OpenSSL) with CMAKE_PREFIX_PATH is the CMake-standard,
#   robust mechanism: the parent passes the exact OpenSSL install prefix
#   (already containing the correct build type), and find_package resolves
#   headers and library uniformly.

cmake_minimum_required(VERSION 3.20)
project(libbcrypt C)

# ---------------------------------------------------------------------------
# Build type validation (mirrors the parent third_party/CMakeLists.txt).
# Defaults to Release when unset.
# ---------------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR
        "Unsupported CMAKE_BUILD_TYPE='${CMAKE_BUILD_TYPE}'. "
        "Only Debug and Release are currently implemented.")
endif()

# ---------------------------------------------------------------------------
# Locate OpenSSL via find_package. The parent ExternalProject_Add passes the
# OpenSSL install prefix through CMAKE_PREFIX_PATH (per section 1.2 inter-
# library dependency location mechanism), so find_package resolves to the
# same build type's OpenSSL build (Debug libcrypto for Debug libbcrypt,
# Release libcrypto for Release libbcrypt).
#
# OpenSSL's install tree (produced by make install_sw) does NOT ship a CMake
# config file, so we rely on CMake's builtin FindOpenSSL.cmake module, which
# searches CMAKE_PREFIX_PATH for include/openssl/ headers and lib/libcrypto.a.
# ---------------------------------------------------------------------------
find_package(OpenSSL REQUIRED)

add_library(libbcrypt STATIC
    bcrypt.c
    blowfish.c
    portable_wrapper.c
)

# The target name is `libbcrypt` (matching the directory name and the design
# doc's Findlibbcrypt.cmake reference), but CMake's Unix static library naming
# convention prepends `lib` to the target name, which would produce
# `liblibbcrypt.a`. Set OUTPUT_NAME to `bcrypt` so the actual file is
# `libbcrypt.a`, matching the conventional library name expected by the
# Findlibbcrypt.cmake module and link lines.
set_target_properties(libbcrypt PROPERTIES OUTPUT_NAME bcrypt)

target_include_directories(libbcrypt PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"                # blf.h, bcrypt.h
    "${OPENSSL_INCLUDE_DIR}"                     # openssl/rand.h
)

# Link against the static libcrypto from the same build type's OpenSSL install.
# OpenSSL::Crypto is the modern imported target provided by FindOpenSSL.cmake;
# it carries the exact library path resolved by find_package, so no manual
# libcrypto.a path construction is needed.
target_link_libraries(libbcrypt PUBLIC OpenSSL::Crypto)

# OpenSSL's static libcrypto may depend on system libraries (libdl, libpthread
# on Linux). These are transitively required by anyone linking libbcrypt, so
# they are PUBLIC. OpenSSL::Crypto already carries them via its INTERFACE
# link libraries on modern CMake, but we add them explicitly as a fallback
# for older FindOpenSSL.cmake versions that do not set up imported targets
# fully.
if(UNIX AND NOT APPLE)
    find_library(LIBDL dl)
    if(LIBDL)
        target_link_libraries(libbcrypt PUBLIC ${LIBDL})
    endif()
    find_library(PTHREAD pthread)
    if(PTHREAD)
        target_link_libraries(libbcrypt PUBLIC ${PTHREAD})
    endif()
endif()

# ---------------------------------------------------------------------------
# Install rules. CMAKE_INSTALL_PREFIX is set by the parent ExternalProject_Add
# invocation to third_party/install/{build_type}/libbcrypt/{triplet}/.
# We use relative DESTINATION (standard CMake convention) which resolves
# against CMAKE_INSTALL_PREFIX at install time.
# ---------------------------------------------------------------------------
install(TARGETS libbcrypt
    ARCHIVE DESTINATION lib
)
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/bcrypt.h"
    DESTINATION include
)
