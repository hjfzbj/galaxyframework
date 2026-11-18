/* examples/test_plugin/bad_plugin_no_init.c
 *
 * Sdk-06 blackbox test: a plugin shared library that is MISSING the
 * galaxy_plugin_init entry symbol. Only galaxy_plugin_shutdown is exported.
 *
 * Plugin load flow (cpp_host.cpp CppHost constructor, step 2):
 *   - resolve_dynamic_symbol(handle, "galaxy_plugin_init") returns NULL.
 *   - The host checks `if (!init_fn || !shutdown_fn)` and throws
 *     std::runtime_error("plugin '<path>' missing
 *     galaxy_plugin_init/galaxy_plugin_shutdown exports").
 *   - server_bootstrap catches std::exception and logs
 *     LOG_FATAL "failed to load C++ plugin host: ...".
 *
 * The test harness loads this via config/server.json ->
 * logic.path = "plugins/bad_plugin_no_init.so" and verifies the server
 * fails to start with the FATAL log.
 *
 * Built as an independent translation unit (not linked with test_plugin.cpp)
 * so the missing-symbol condition is isolated to this .so.
 */
#include "galaxy_plugin.h"

/* Only the shutdown entry point is exported. galaxy_plugin_init is
 * intentionally ABSENT so dlsym cannot resolve it. */
GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void) {
    /* no-op */
}
