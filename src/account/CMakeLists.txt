# src/account/CMakeLists.txt
#
# galaxy_account: the account system engine static library (development plan
# step 6, server_design.md section 2.1). Provides registration (email +
# password), three authentication methods (email / device id / custom id),
# connection-bound session management with single-end-login replacement, token
# issuance & rotation (OpenSSL RAND_bytes, SHA-256, CRYPTO_memcmp), bcrypt
# password hashing via libbcrypt, brute-force protection (email + IP sliding
# windows), the in-memory wallet with optimistic-concurrency purchaseItem,
# player profile, and GDPR export / delete.
#
# Dependencies (section 9.2 layered build):
#   * galaxy_common (PUBLIC) - global compile options (-Wall -Wextra -Wpedantic
#                              -Werror, -fPIC, C++17, BOOST_ASIO_NO_EXCEPTIONS,
#                              ASAN/UBSAN in Debug) and the include/galaxy/
#                              interface directory.
#   * galaxy_core   (PUBLIC) - logging (log/logger.hpp), the generated
#                              galaxy_export.h / galaxy_version.h headers,
#                              concurrency (ComputePool), config (SecurityConfig)
#                              and the platform adaptation layer (system_now_ms).
#   * galaxy_net    (PUBLIC) - the Session / SessionManager / GlobalStrand types
#                              exposed in account_engine.hpp (single-end-login
#                              replacement binds connections and reads disconnect
#                              reasons from the Session phase machine).
#   * Boost::headers (PUBLIC) - boost::asio strand / io_context types appear in
#                               the public header; transitively available via
#                               galaxy_core, kept explicit for clarity.
#   * galaxy_db     (PRIVATE) - DbIoThread, Database, Statement, Transaction used
#                               only by account_engine.cpp (forward-declared in
#                               the header).
#   * libbcrypt::libbcrypt (PRIVATE) - bcrypt password hashing (bcrypt_wrapper.cpp).
#   * OpenSSL::Crypto      (PRIVATE) - RAND_bytes for token generation and
#                                      CRYPTO_memcmp for constant-time token
#                                      comparison (token_manager.cpp).
#   * nlohmann_json::nlohmann_json (PRIVATE) - wallet JSON manipulation and GDPR
#                                              export assembly (account_engine.cpp).
#
# PCH (section 9.2): galaxy_core owns the single project-wide PCH header; this
# module reuses it.

# ---- Sources ---------------------------------------------------------------
set(_GALAXY_ACCOUNT_SOURCES
    account_engine.cpp
    bcrypt_wrapper.cpp
    token_manager.cpp
)

add_library(galaxy_account STATIC ${_GALAXY_ACCOUNT_SOURCES})
add_library(GalaxyFramework::galaxy_account ALIAS galaxy_account)

# ---- Dependencies ----------------------------------------------------------
# galaxy_common carries the global compile options and the include/galaxy/
# interface directory. galaxy_core is PUBLIC because the account headers expose
# core headers (galaxy_export.h) and use logging / concurrency / config in the
# .cpp files. galaxy_net is PUBLIC because account_engine.hpp includes
# session.hpp (GlobalStrand, Session). The third-party crypto/json libraries
# are PRIVATE: only the .cpp files in this module include their headers
# directly.
target_link_libraries(galaxy_account
    PUBLIC
        galaxy_common
        galaxy_core
        galaxy_net
        Boost::headers
    PRIVATE
        galaxy_db
        libbcrypt::libbcrypt
        OpenSSL::Crypto
        nlohmann_json::nlohmann_json
)

# ---- Include directories ---------------------------------------------------
# PUBLIC: the account module's own directory (so consumers write
# #include "account_engine.hpp" / "token_manager.hpp" etc.). The generated
# include directory (galaxy_export.h / galaxy_version.h) is already PUBLIC on
# galaxy_core and propagates transitively.
target_include_directories(galaxy_account
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---- Export macros ---------------------------------------------------------
# galaxy_account produces GALAXY_API symbols; GALAXY_EXPORTS marks the
# producing side on Windows. Required for PCH reuse compatibility: galaxy_core
# compiles its PCH with GALAXY_EXPORTS defined, so the consumer must match.
target_compile_definitions(galaxy_account PRIVATE GALAXY_EXPORTS)

# ---- PCH reuse (section 9.2) -----------------------------------------------
# Reuse galaxy_core's precompiled header (single project-wide PCH).
if(TARGET galaxy_core)
    target_precompile_headers(galaxy_account REUSE_FROM galaxy_core)
endif()

# ---- Symbol visibility (section 9.2) ---------------------------------------
# Hide all symbols by default; only GALAXY_API-annotated symbols are exported.
set_target_properties(galaxy_account PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
