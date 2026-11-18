# FindProtobuf.cmake
# Locate the Protocol Buffers lite runtime + protoc installation (section 1.2
# + section 9 of server_design.md).
# Install prefix: third_party/install/${GALAXY_3RDPARTY_CONFIG}/protobuf/{platform-triplet}/
# Layout: include/google/protobuf/message_lite.h,
#         lib/libprotobuf-lite.a,
#         bin/protoc
#
# The framework uses libprotobuf-lite only (no reflection). protoc must come
# from the install prefix, never from system PATH, to guarantee version
# parity with the runtime library. When protobuf >= 4.22.0 the consumer must
# also link abseil-cpp (handled by the main CMakeLists.txt via absl targets).
#
# This module intentionally does NOT define protobuf_generate_cpp; the main
# CMakeLists.txt provides galaxy_proto_generate() which hard-codes the lite
# flag (--cpp_out=lite:).
#
# Output variables:
#   Protobuf_INCLUDE_DIR       - the include root containing google/
#   Protobuf_LITE_LIBRARY      - libprotobuf-lite.a
#   Protobuf_PROTOC_EXECUTABLE - path to protoc
#   Protobuf_FOUND             - TRUE if all three artifacts exist

find_path(Protobuf_INCLUDE_DIR
    NAMES google/protobuf/message_lite.h
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/protobuf/${GALAXY_PLATFORM_TRIPLE}/include"
    NO_DEFAULT_PATH)

find_library(Protobuf_LITE_LIBRARY
    NAMES protobuf-lite
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/protobuf/${GALAXY_PLATFORM_TRIPLE}/lib"
    NO_DEFAULT_PATH)

find_program(Protobuf_PROTOC_EXECUTABLE
    NAMES protoc
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/${GALAXY_3RDPARTY_CONFIG}/protobuf/${GALAXY_PLATFORM_TRIPLE}/bin"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Protobuf
    DEFAULT_MSG Protobuf_LITE_LIBRARY Protobuf_INCLUDE_DIR Protobuf_PROTOC_EXECUTABLE)

if(Protobuf_FOUND)
    message(STATUS "Protobuf lite: ${Protobuf_LITE_LIBRARY}")
    message(STATUS "Protobuf protoc: ${Protobuf_PROTOC_EXECUTABLE}")
else()
    message(FATAL_ERROR
        "Protobuf install artifacts incomplete or missing.\n"
        "Expected: third_party/install/${GALAXY_3RDPARTY_CONFIG}/protobuf/${GALAXY_PLATFORM_TRIPLE}/\n"
        "  include/google/protobuf/message_lite.h, lib/libprotobuf-lite.a, bin/protoc\n"
        "Rebuild Protobuf from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_PROTOBUF=ON -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party -DCMAKE_BUILD_TYPE=${GALAXY_3RDPARTY_BUILD_TYPE}\n"
        "  cmake --build third_party/build-${GALAXY_3RDPARTY_CONFIG} -j\n"
        "  cmake -DFORCE_REBUILD_PROTOBUF=OFF -B third_party/build-${GALAXY_3RDPARTY_CONFIG} -S third_party")
endif()
