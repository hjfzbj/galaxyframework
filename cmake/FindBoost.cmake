# FindBoost.cmake
# Locate the Boost header-only installation (section 1.2 + section 9 of
# server_design.md).
# Boost is header-only (Asio, Beast, System); no libraries are linked. The
# install prefix is platform-agnostic and always under release/ (header-only
# libs have no build-type dimension, section 1.2):
#   third_party/install/release/boost/include/boost/
#
# Output variables:
#   Boost_INCLUDE_DIR  - the include root containing boost/
#   Boost_FOUND        - TRUE if the sentinel headers exist

find_path(Boost_INCLUDE_DIR
    NAMES boost/asio.hpp boost/beast.hpp boost/system/error_code.hpp
    PATHS "${GALAXY_THIRD_PARTY_INSTALL_DIR}/release/boost/include"
    NO_DEFAULT_PATH)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Boost
    DEFAULT_MSG Boost_INCLUDE_DIR)

if(Boost_FOUND)
    message(STATUS "Boost headers: ${Boost_INCLUDE_DIR}")
else()
    message(FATAL_ERROR
        "Boost install artifacts incomplete or missing.\n"
        "Expected sentinel headers under third_party/install/release/boost/include/boost/:\n"
        "  asio.hpp, beast.hpp, system/error_code.hpp\n"
        "Rebuild Boost from the third_party project:\n"
        "  cmake -DFORCE_REBUILD_BOOST=ON -B third_party/build-release -S third_party -DCMAKE_BUILD_TYPE=Release\n"
        "  cmake --build third_party/build-release -j\n"
        "  cmake -DFORCE_REBUILD_BOOST=OFF -B third_party/build-release -S third_party")
endif()
