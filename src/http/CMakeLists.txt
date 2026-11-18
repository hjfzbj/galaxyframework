# src/http/CMakeLists.txt
#
# galaxy_http: the asynchronous HTTP client static library (development plan
# step 5, server_design.md section 3.1). Provides HttpClient, a dedicated
# thread pool with its own io_context completely decoupled from the main IO
# threads. Each request runs a connect/write/read cycle with dual timeouts
# (connect + total) and a concurrency cap; the completion callback is posted
# back to the caller's executor (global strand or room strand) so business
# logic never runs on the HTTP thread.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_core  (PUBLIC)  - logging (log/logger.hpp) and the generated
#                              galaxy_export.h header
#   * Boost::headers (PUBLIC) - Asio / Beast are header-only and used in the
#                              public header (http_client.hpp includes boost/asio.hpp)
#   * OpenSSL::SSL / OpenSSL::Crypto (PRIVATE) - TLS for HTTPS client requests
#                              (deferred item 35). The public header only
#                              forward-uses boost::asio::ssl::context via a
#                              shared_ptr member, so OpenSSL is a PRIVATE link
#                              for the http static library itself; consumers do
#                              not need to link it through galaxy_http.
#   * include/galaxy/ (via galaxy_common) - galaxy/types.h used in the public
#                              header for HttpRequest / HttpResponse
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it. Boost.Beast is intentionally absent from the core PCH (it
# is network/HTTP-layer only) and is compiled normally by the http sources.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_HTTP_SOURCES
    http_client.cpp
)

add_library(galaxy_http STATIC ${_GALAXY_HTTP_SOURCES})
add_library(GalaxyFramework::galaxy_http ALIAS galaxy_http)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options (-Wall -Wextra -Wpedantic
# -Werror, -fPIC, C++17, BOOST_ASIO_NO_EXCEPTIONS, ASAN/UBSAN in Debug) and the
# include/galaxy/ interface directory (galaxy/types.h). galaxy_core is PUBLIC
# because the .cpp files use log/logger.hpp. Boost::headers is PUBLIC because
# the public header http_client.hpp includes <boost/asio.hpp> and
# <boost/asio/ssl.hpp>. OpenSSL is PRIVATE: the header only references
# boost::asio::ssl::context through a shared_ptr member, and all OpenSSL calls
# are confined to http_client.cpp; consumers (the server executable already
# links OpenSSL via galaxy_net) do not need it transitively here.
target_link_libraries(galaxy_http
    PUBLIC
        galaxy_common
        galaxy_core
        Boost::headers
    PRIVATE
        OpenSSL::SSL
        OpenSSL::Crypto
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the http module's own directory (so consumers write
# #include "http_client.hpp").
target_include_directories(galaxy_http
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# GALAXY_EXPORTS marks the producing side on Windows. Required for PCH reuse
# compatibility: galaxy_core compiles its PCH with GALAXY_EXPORTS defined, so
# the consumer must match.
target_compile_definitions(galaxy_http PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_http REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
set_target_properties(galaxy_http PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
