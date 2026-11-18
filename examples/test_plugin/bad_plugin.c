/* examples/test_plugin/bad_plugin.c
 *
 * Minimal "bad" plugin for B-06: registers a handler in the framework-reserved
 * message range (0x0050). The framework MUST reject this with a FATAL log
 * ("business handler registration rejected") and terminate startup.
 *
 * Built as an independent translation unit (not linked with test_plugin.cpp)
 * so the test harness can load it via config/server.json -> logic.path.
 *
 * Plugin load flow (cpp_host.cpp CppHost constructor):
 *   1. Call galaxy_plugin_init (plugin calls api->register_handler(0x0050,...)
 *      which stores the handler in a temporary vector — NO validation yet).
 *   2. validate_mandatory_hooks (checks all mandatory hooks are non-NULL).
 *   3. Register all handlers with GalaxyServiceImpl::register_handler — THIS
 *      is where the range check fires LOG_FATAL + std::terminate().
 *
 * So the bad plugin MUST return a hooks table with all mandatory hooks
 * non-NULL, otherwise step 2 throws before step 3 can fire the FATAL.
 *
 * Each dummy stub below has a signature that EXACTLY matches its hook typedef
 * so no -Wcast-function-type conversion is needed (zero warnings under
 * -Wall -Wextra -Wpedantic). The stubs are never actually called because the
 * FATAL from register_handler(0x0050) fires during step 3, before any hook
 * is invoked.
 */
#include "galaxy_plugin.h"

/* ---- Dummy stubs with exact hook signatures (no casts needed) ---- */

/* onVersionCheck: int32_t (ctx, const char*) */
static int32_t dummy_on_version_check(const GalaxyRuntimeContext* ctx,
                                      const char* clientVersion) {
    (void)ctx; (void)clientVersion; return 1;
}

/* onPlayerRegistered / onRoomDestroyed: void (ctx, int32_t) */
static void dummy_on_pid(const GalaxyRuntimeContext* ctx, int32_t pid) {
    (void)ctx; (void)pid;
}

/* onDeviceAuth / onCustomAuth: void (ctx, const char*, int32_t) */
static void dummy_on_auth(const GalaxyRuntimeContext* ctx, const char* id,
                          int32_t pid) {
    (void)ctx; (void)id; (void)pid;
}

/* onPlayerLoaded: void (ctx, int32_t, const uint8_t*, int32_t) */
static void dummy_on_player_loaded(const GalaxyRuntimeContext* ctx,
                                   int32_t pid,
                                   const uint8_t* data, int32_t len) {
    (void)ctx; (void)pid; (void)data; (void)len;
}

/* onPlayerSave: GalaxyBuffer (ctx, int32_t) */
static GalaxyBuffer dummy_on_player_save(const GalaxyRuntimeContext* ctx,
                                         int32_t pid) {
    (void)ctx; (void)pid;
    GalaxyBuffer b; b.data = NULL; b.length = 0; return b;
}

/* onBeforeRoomCreate: int32_t (ctx, int32_t, const char*, int32_t, int32_t,
 *                              const uint8_t*, int32_t, const char*) */
static int32_t dummy_on_before_room_create(const GalaxyRuntimeContext* ctx,
                                           int32_t creator, const char* cat,
                                           int32_t max, int32_t enc,
                                           const uint8_t* meta, int32_t metaLen,
                                           const char* label) {
    (void)ctx; (void)creator; (void)cat; (void)max; (void)enc;
    (void)meta; (void)metaLen; (void)label;
    return 1;
}

/* onRoomCreated: void (ctx, int32_t, const char*, int32_t,
 *                      const uint8_t*, int32_t, const char*) */
static void dummy_on_room_created(const GalaxyRuntimeContext* ctx,
                                  int32_t rid, const char* cat, int32_t max,
                                  const uint8_t* meta, int32_t metaLen,
                                  const char* label) {
    (void)ctx; (void)rid; (void)cat; (void)max;
    (void)meta; (void)metaLen; (void)label;
}

/* onBeforePlayerEnterRoom: int32_t (ctx, int32_t, int32_t) */
static int32_t dummy_on_before_enter(const GalaxyRuntimeContext* ctx,
                                     int32_t rid, int32_t pid) {
    (void)ctx; (void)rid; (void)pid; return 1;
}

/* onPlayerEnterRoom / onRoomOwnerChanged / onPlayerReconnected:
 * void (ctx, int32_t, int32_t) */
static void dummy_on_rid_pid(const GalaxyRuntimeContext* ctx,
                             int32_t rid, int32_t pid) {
    (void)ctx; (void)rid; (void)pid;
}

/* onBeforePlayerLeaveRoom: int32_t (ctx, int32_t, int32_t, int32_t) */
static int32_t dummy_on_before_leave(const GalaxyRuntimeContext* ctx,
                                     int32_t rid, int32_t pid, int32_t kicked) {
    (void)ctx; (void)rid; (void)pid; (void)kicked; return 1;
}

/* onPlayerLeaveRoom / onPlayerReadyChanged / onPlayerDisconnected /
 * onMatchCanceled: void (ctx, int32_t, int32_t, int32_t) */
static void dummy_on_rid_pid_flag(const GalaxyRuntimeContext* ctx,
                                  int32_t a, int32_t b, int32_t c) {
    (void)ctx; (void)a; (void)b; (void)c;
}

/* onPlayerKicked: void (ctx, int32_t, int32_t, int32_t, int32_t) */
static void dummy_on_player_kicked(const GalaxyRuntimeContext* ctx,
                                   int32_t rid, int32_t pid,
                                   int32_t kicker, int32_t reason) {
    (void)ctx; (void)rid; (void)pid; (void)kicker; (void)reason;
}

/* onBeforeGameStart: int32_t (ctx, int32_t, const int32_t*, int32_t) */
static int32_t dummy_on_before_game_start(const GalaxyRuntimeContext* ctx,
                                          int32_t rid,
                                          const int32_t* pids, int32_t count) {
    (void)ctx; (void)rid; (void)pids; (void)count; return 1;
}

/* onGameStart: void (ctx, int32_t, const int32_t*, int32_t) */
static void dummy_on_game_start(const GalaxyRuntimeContext* ctx,
                                int32_t rid,
                                const int32_t* pids, int32_t count) {
    (void)ctx; (void)rid; (void)pids; (void)count;
}

/* onGameEnd: void (ctx, int32_t, const uint8_t*, int32_t) */
static void dummy_on_game_end(const GalaxyRuntimeContext* ctx, int32_t rid,
                              const uint8_t* data, int32_t len) {
    (void)ctx; (void)rid; (void)data; (void)len;
}

/* onTimer / onCronJob: void (ctx, uint64_t) */
static void dummy_on_timer(const GalaxyRuntimeContext* ctx, uint64_t id) {
    (void)ctx; (void)id;
}

/* onMatchEnqueued: void (ctx, int32_t, int32_t, const uint8_t*, int32_t,
 *                        const char*) */
static void dummy_on_match_enqueued(const GalaxyRuntimeContext* ctx,
                                    int32_t pid, int32_t required,
                                    const uint8_t* data, int32_t len,
                                    const char* criteria) {
    (void)ctx; (void)pid; (void)required; (void)data; (void)len; (void)criteria;
}

/* onMatchRequest: GalaxyBuffer (ctx, const GalaxyMatchEntry*, int32_t, int32_t) */
static GalaxyBuffer dummy_on_match_request(const GalaxyRuntimeContext* ctx,
                                           const GalaxyMatchEntry* entries,
                                           int32_t entryCount,
                                           int32_t required) {
    (void)ctx; (void)entries; (void)entryCount; (void)required;
    GalaxyBuffer b; b.data = NULL; b.length = 0; return b;
}

/* onMatchCriteriaExpand: char* (ctx, const char*, int32_t) */
static char* dummy_on_match_criteria_expand(const GalaxyRuntimeContext* ctx,
                                            const char* criteria, int32_t round) {
    (void)ctx; (void)criteria; (void)round; return NULL;
}

/* onMatchSuccess: void (ctx, const int32_t*, int32_t) */
static void dummy_on_match_success(const GalaxyRuntimeContext* ctx,
                                   const int32_t* pids, int32_t count) {
    (void)ctx; (void)pids; (void)count;
}

/* onServerShutdown: void (ctx) */
static void dummy_on_server_shutdown(const GalaxyRuntimeContext* ctx) {
    (void)ctx;
}

/* onTournamentEnded / onLeaderboardReset: void (ctx, const char*) */
static void dummy_on_name_event(const GalaxyRuntimeContext* ctx,
                                const char* name) {
    (void)ctx; (void)name;
}

/* onPurchaseItem: int32_t (ctx, int32_t, const char*, int64_t, const char*) */
static int32_t dummy_on_purchase(const GalaxyRuntimeContext* ctx,
                                 int32_t pid, const char* itemId,
                                 int64_t price, const char* currency) {
    (void)ctx; (void)pid; (void)itemId; (void)price; (void)currency; return 1;
}

/* onRoomSignal: void (ctx, int32_t, const char*) */
static void dummy_on_room_signal(const GalaxyRuntimeContext* ctx,
                                 int32_t rid, const char* signal) {
    (void)ctx; (void)rid; (void)signal;
}

/* onRpcRequest: GalaxyBuffer (ctx, int32_t, const char*, const uint8_t*, int32_t) */
static GalaxyBuffer dummy_on_rpc(const GalaxyRuntimeContext* ctx,
                                 int32_t pid, const char* rpcId,
                                 const uint8_t* payload, int32_t len) {
    (void)ctx; (void)pid; (void)rpcId; (void)payload; (void)len;
    GalaxyBuffer b; b.data = NULL; b.length = 0; return b;
}

/* GalaxyBusinessHandler (register_handler):
 * GalaxyBuffer (ctx, int32_t, const uint8_t*, int32_t) */
static GalaxyBuffer dummy_handler(const GalaxyRuntimeContext* ctx,
                                  int32_t pid,
                                  const uint8_t* data, int32_t len) {
    (void)ctx; (void)pid; (void)data; (void)len;
    GalaxyBuffer b; b.data = NULL; b.length = 0; return b;
}

static GalaxyHooks g_bad_hooks;

GALAXY_PLUGIN_EXPORT GALAXY_CDECL const GalaxyHooks* galaxy_plugin_init(
    const GalaxyAPI* api, int32_t abiVersionMajor, int32_t abiVersionMinor) {
    (void)abiVersionMajor; (void)abiVersionMinor;

    /* B-06: register a handler for 0x0050 (framework business range).
     * The framework rejects this with FATAL + std::terminate() during
     * the handler-registration loop (step 3 of plugin load). */
    api->register_handler(0x0050, dummy_handler);

    /* Fill ALL mandatory hooks with non-NULL stubs so validate_mandatory_hooks
     * (step 2) passes and we reach the registration loop (step 3). Each
     * function pointer is assigned directly (no cast) since the dummy stub
     * signature exactly matches the hook typedef. */
    g_bad_hooks.onVersionCheck          = dummy_on_version_check;
    g_bad_hooks.onPlayerRegistered      = dummy_on_pid;
    g_bad_hooks.onDeviceAuth            = dummy_on_auth;
    g_bad_hooks.onCustomAuth            = dummy_on_auth;
    g_bad_hooks.onPlayerLoaded          = dummy_on_player_loaded;
    g_bad_hooks.onPlayerSave            = dummy_on_player_save;
    g_bad_hooks.onBeforeRoomCreate      = dummy_on_before_room_create;
    g_bad_hooks.onRoomCreated           = dummy_on_room_created;
    g_bad_hooks.onRoomDestroyed         = dummy_on_pid;
    g_bad_hooks.onBeforePlayerEnterRoom = dummy_on_before_enter;
    g_bad_hooks.onPlayerEnterRoom       = dummy_on_rid_pid;
    g_bad_hooks.onBeforePlayerLeaveRoom = dummy_on_before_leave;
    g_bad_hooks.onPlayerLeaveRoom       = dummy_on_rid_pid_flag;
    g_bad_hooks.onPlayerKicked          = dummy_on_player_kicked;
    g_bad_hooks.onRoomOwnerChanged      = dummy_on_rid_pid;
    g_bad_hooks.onPlayerReadyChanged    = dummy_on_rid_pid_flag;
    g_bad_hooks.onBeforeGameStart       = dummy_on_before_game_start;
    g_bad_hooks.onGameStart             = dummy_on_game_start;
    g_bad_hooks.onGameEnd               = dummy_on_game_end;
    g_bad_hooks.onPlayerDisconnected    = dummy_on_rid_pid_flag;
    g_bad_hooks.onPlayerReconnected     = dummy_on_rid_pid;
    g_bad_hooks.onTimer                 = dummy_on_timer;
    g_bad_hooks.onCronJob               = dummy_on_timer;
    g_bad_hooks.onMatchEnqueued         = dummy_on_match_enqueued;
    g_bad_hooks.onMatchRequest          = dummy_on_match_request;
    g_bad_hooks.onMatchCriteriaExpand   = dummy_on_match_criteria_expand;
    g_bad_hooks.onMatchCanceled         = dummy_on_rid_pid;
    g_bad_hooks.onMatchSuccess          = dummy_on_match_success;
    g_bad_hooks.onServerShutdown        = dummy_on_server_shutdown;
    g_bad_hooks.onTournamentEnded       = dummy_on_name_event;
    g_bad_hooks.onLeaderboardReset      = dummy_on_name_event;
    g_bad_hooks.onPurchaseItem          = dummy_on_purchase;
    g_bad_hooks.onRoomSignal            = dummy_on_room_signal;
    g_bad_hooks.onRpcRequest            = dummy_on_rpc;
    /* Optional hooks can stay NULL (onChatMessage, onBeforeMessage, onAfterMessage). */
    return &g_bad_hooks;
}

GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void) {
}
