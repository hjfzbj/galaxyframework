# src/host/cpp_host/CMakeLists.txt
#
# galaxy_cpp_host: the C plugin host implementation (development plan step 6
# batch 4, server_design.md sections 6.4 / 6.7). Implements IGameLogicHost by
# loading a C-ABI plugin (.so / .dll) and marshaling between C++ types and
# the C structs defined in sdk/sdk-cpp/galaxy_plugin.h.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common   (PUBLIC) - global compile options and include/galaxy/
#   * galaxy_core     (PUBLIC) - platform adaptation layer (dynamic library
#                                loading), logging, galaxy_export.h
#   * galaxy_service  (PUBLIC) - GalaxyServiceImpl (register_handler/register_rpc
#                                thunks dynamic_cast to the concrete type) and
#                                the IGalaxyService interface
#   * galaxy_net            - Session/Frame types, referenced transitively via
#                             galaxy_service (not linked directly here)
#
# The SDK header galaxy_plugin.h lives under sdk/sdk-cpp/ and is added as a
# PRIVATE include path (it is the C ABI contract, not a framework-internal
# header). Plugins include it directly; the host includes it to build the
# GalaxyAPI table and marshal GalaxyHooks.
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header;
# this module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_CPP_HOST_SOURCES
    cpp_host.cpp
)

add_library(galaxy_cpp_host STATIC ${_GALAXY_CPP_HOST_SOURCES})
add_library(GalaxyFramework::galaxy_cpp_host ALIAS galaxy_cpp_host)

# ---- Dependencies ----------------------------------------------------------
target_link_libraries(galaxy_cpp_host
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_service
    PRIVATE
        protobuf::libprotobuf-lite  # MessageLite (decode_message handle registry, section 4.3)
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: this module's own directory (so consumers write
# #include "cpp_host.hpp"). The sdk/sdk-cpp/ directory is PRIVATE: only
# cpp_host.cpp needs galaxy_plugin.h; consumers of CppHost do not.
target_include_directories(galaxy_cpp_host
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE
        ${CMAKE_SOURCE_DIR}/sdk/sdk-cpp
)

# ---- Export macros ---------------------------------------------------------
# galaxy_cpp_host produces GALAXY_API symbols (via IGameLogicHost.h);
# GALAXY_EXPORTS marks the producing side on Windows.
target_compile_definitions(galaxy_cpp_host PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_cpp_host REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_cpp_host PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
