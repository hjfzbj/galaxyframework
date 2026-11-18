# src/host/CMakeLists.txt
#
# Three language host implementations (section 6.4 of server_design.md).
# Each subdirectory builds a STATIC library with the galaxy_ prefix.
# cpp_host is always built (C++ plugin is the baseline runtime);
# lua_host / ts_host are gated by GALAXY_ENABLE_LUA / GALAXY_ENABLE_TS
# and are added when their implementations come online (step 8).

add_subdirectory(cpp_host)
