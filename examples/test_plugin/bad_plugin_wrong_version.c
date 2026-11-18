/* examples/test_plugin/bad_plugin_wrong_version.c
 *
 * Sdk-13 blackbox test: a plugin that rejects the framework's ABI version
 * and returns NULL from galaxy_plugin_init.
 *
 * Section 6.7 contract 4: "the plugin is responsible for checking
 * compatibility against [GALAXY_ABI_VERSION_MAJOR/MINOR] in
 * galaxy_plugin_init." The framework does NOT enforce ABI itself; it passes
 * abiVersionMajor/Minor to the plugin and expects the plugin to refuse
 * load on mismatch by returning NULL.
 *
 * This plugin was (hypothetically) compiled against ABI major 99 — a
 * future, incompatible version. When the framework passes its actual ABI
 * major (GALAXY_ABI_VERSION_MAJOR == 0), the check fails and init returns
 * NULL.
 *
 * Plugin load flow (cpp_host.cpp CppHost constructor, step 4):
 *   - init_fn(&api, 0, 1) returns NULL.
 *   - The host checks `if (!hooks)` and throws
 *     std::runtime_error("galaxy_plugin_init returned NULL hooks").
 *   - server_bootstrap catches std::exception and logs
 *     LOG_FATAL "failed to load C++ plugin host: galaxy_plugin_init
 *     returned NULL hooks".
 *
 * The test harness loads this via config/server.json ->
 * logic.path = "plugins/bad_plugin_wrong_version.so" and verifies the
 * server fails to start with the FATAL log.
 *
 * Built as an independent translation unit (not linked with test_plugin.cpp)
 * so the version-rejection behavior is isolated to this .so.
 */
#include "galaxy_plugin.h"

/* The ABI major version this plugin expects. Deliberately set to 99 so it
 * never matches the framework's current ABI major (0), guaranteeing the
 * version check always fails and init returns NULL. */
#define PLUGIN_EXPECTED_ABI_MAJOR 99

GALAXY_PLUGIN_EXPORT GALAXY_CDECL const GalaxyHooks* galaxy_plugin_init(
    const GalaxyAPI* api, int32_t abiVersionMajor, int32_t abiVersionMinor) {
    (void)abiVersionMinor;
    /* Section 6.7 contract 4: a major-version mismatch means struct layouts
     * may have changed incompatibly, so the plugin MUST refuse to load by
     * returning NULL. The api table is already populated (including api->log)
     * so we can log the rejection reason for diagnostics before bailing. */
    if (abiVersionMajor != PLUGIN_EXPECTED_ABI_MAJOR) {
        if (api) {
            api->log(GALAXY_LOG_ERROR,
                     "bad_plugin_wrong_version: ABI major version mismatch "
                     "(plugin expects 99) - refusing to load");
        }
        return NULL;
    }
    /* Unreachable in practice: the framework never passes major=99. Returning
     * a zeroed hooks table satisfies the signature; validate_mandatory_hooks
     * would reject it anyway (all mandatory hooks NULL). */
    static GalaxyHooks hooks;
    return &hooks;
}

GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void) {
    /* no-op */
}
