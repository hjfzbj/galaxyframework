// examples/test_plugin/test_plugin.cpp
//
// GalaxyFramework dedicated test plugin (appendix C of the test plan).
//
// Implements all 37 hooks (each logs + returns defaults) plus test-only RPCs
// that expose internal behaviours black-box tests cannot otherwise observe:
//   * test/malloc       — galaxy_malloc round-trip (Sdk-04)
//   * test/strand_id    — current strand identity (Sdk-07 / Sdk-16)
//   * test/slow_hook_ms — configurable hook sleep for timing verification
//                         (Sdk-08a~Sdk-08ak / E-05 / E-06 / E-13 / E-25)
//   * test/api_smoke    — invoke all tool functions (Api-01~Api-17)
//
// Section 6.7 contract 5: plugins may only #include "galaxy_plugin.h" from
// the framework; standard library headers are permitted.

#include "galaxy_plugin.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

// The API table pointer, saved at init. Valid for the plugin's entire
// lifetime (section 6.7 contract 3).
const GalaxyAPI* g_api = nullptr;

// The hooks table returned to the framework. Must outlive the plugin.
GalaxyHooks g_hooks{};

// ---------------------------------------------------------------------------
// Test-only configurable state (set via test RPCs).
// ---------------------------------------------------------------------------

// Milliseconds each hook sleeps before returning. Default 0 (no sleep).
// Set via RPC "test/slow_hook_ms" to verify invoke_hook timing thresholds
// (section 3.1: 10ms WARN / 50ms ERROR; onBeforeMessage 5ms/10ms).
std::atomic<int> g_slow_hook_ms{0};

// Separate, stricter sleep for onBeforeMessage (section 6.3: 5ms/10ms).
// Default 0. Set via RPC "test/slow_hook_ms" with the before flag.
std::atomic<int> g_slow_before_ms{0};

// B-01/B-02: before-hook behavior mode. 0=pass-through, 1=modify(to "new"),
// 2=intercept(return empty). Set via RPC "test/before_hook".
std::atomic<int> g_before_hook_mode{0};

// C-10/C-11: onChatMessage behavior mode. 0=pass-through, 1=intercept
// (return empty -> drop message), 2=modify (replace "bad" with "***").
// Set via RPC "test/chat_hook".
std::atomic<int> g_chat_hook_mode{0};

// §2.5 match test control (M-10 / M-11 / M-12). g_match_request_mode:
//   0 = default (take first requiredPlayers entries, the production path)
//   1 = return a list containing an out-of-pool id (M-10: framework must
//       discard the result). The bogus id is g_match_bogus_id (default
//       999999); appended after the real entries so count >= required.
//   2 = return empty list always (M-03 negative control / block matching)
// g_match_queue_size_last: captured by getMatchQueueSize for M-12.
// Set via RPC "test/match" (body: "<mode> [bogus_id]").
std::atomic<int> g_match_request_mode{0};
std::atomic<int> g_match_bogus_id{999999};
std::atomic<int> g_match_queue_size_last{-1};

// Whether onPurchaseItem approves (1) or rejects (0). Default 1.
// Toggled via RPC "test/purchase_approve".
std::atomic<int> g_purchase_approve{1};

// Recorded last galaxy_malloc address for Sdk-04 verification.
std::atomic<void*> g_last_malloc_addr{nullptr};

// Last HTTP response result (for H-01~H-11 async callback capture).
// The httpRequest API is async; the callback fires later on the caller
// strand. We store the result here so a follow-up RPC can retrieve it.
struct HttpResult {
    std::mutex mu;
    int status_code = 0;
    std::string error;
    std::string body;
    bool ready = false;
};
HttpResult g_http_result;

// Problem 18 test support: pending notification to be sent from the onTimer
// hook (a system context, not a player dispatch). Set by test/notify_via_timer
// RPC and consumed by on_timer on the global strand.
struct PendingTimerNotification {
    bool active = false;
    int pid = 0;
    int code = 0;
    std::string content;
};
PendingTimerNotification g_pending_timer_notif;

// Problem 15 test support: call writeStorageObject from the onTimer hook
// (a system context with playerId=0). The framework must reject it with a
// WARN "no caller context" and return 0 (no DB row).
struct PendingTimerStorage {
    bool active = false;
    std::string collection;
    std::string key;
    std::vector<uint8_t> value;
};
PendingTimerStorage g_pending_timer_storage;

// Problem 7 test support: let a match hook mutate the match pool synchronously
// while the framework is dispatching hook results (timeout sweep / expand
// tick). Consumed once (exchange(0)) to avoid recursive hook loops.
std::atomic<int> g_match_cancel_target{0};
std::atomic<int> g_expand_cancel_enabled{0};

// Deadlock-test trigger: when set, onGameStart calls markDirty (a
// "global or room strand" API with auto-post) to verify the framework
// avoids deadlock by posting back to the global strand (E-23).
std::atomic<int> g_deadlock_trigger{0};

// §2.2 room before-hook interception mask (R-31/R-32/R-33/R-36).
// Bit mask: each bit, when set, makes the corresponding before-hook return 0
// (reject) instead of 1 (allow). Reset to 0 (all allow) by default.
//   bit 0 (1)   -> onBeforeRoomCreate
//   bit 1 (2)   -> onBeforePlayerEnterRoom
//   bit 2 (4)   -> onBeforePlayerLeaveRoom
//   bit 3 (8)   -> onBeforeGameStart
// Set via RPC "test/room_before_hook".
std::atomic<int> g_room_before_hook_mask{0};

// ---------------------------------------------------------------------------
// Helpers.
// ---------------------------------------------------------------------------

// Wrap a std::string into a galaxy_malloc'd null-terminated char*.
char* dup_cstr(const std::string& s) {
    char* p = static_cast<char*>(g_api->galaxy_malloc(s.size() + 1));
    std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

// Wrap a byte buffer into a GalaxyBuffer allocated via galaxy_malloc.
GalaxyBuffer dup_buffer(const uint8_t* data, int32_t len) {
    GalaxyBuffer b{nullptr, 0};
    if (len <= 0) return b;
    b.data = static_cast<uint8_t*>(
        g_api->galaxy_malloc(static_cast<size_t>(len)));
    std::memcpy(b.data, data, static_cast<size_t>(len));
    b.length = len;
    return b;
}

GalaxyBuffer dup_string_buffer(const std::string& s) {
    return dup_buffer(reinterpret_cast<const uint8_t*>(s.data()),
                      static_cast<int32_t>(s.size()));
}

// Parse a single hex character (0-9, a-f, A-F) to its 0-15 value, or -1.
int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Binary payload parsing helpers (big-endian, used by §2.1 wallet RPCs).
// Payload formats are documented in each RPC handler below.
int32_t read_be_i32(const uint8_t* data, size_t offset) {
    return static_cast<int32_t>(
        (static_cast<uint32_t>(data[offset]) << 24) |
        (static_cast<uint32_t>(data[offset + 1]) << 16) |
        (static_cast<uint32_t>(data[offset + 2]) << 8) |
        static_cast<uint32_t>(data[offset + 3]));
}

int64_t read_be_i64(const uint8_t* data, size_t offset) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | static_cast<uint64_t>(data[offset + i]);
    }
    return static_cast<int64_t>(v);
}

uint16_t read_be_u16(const uint8_t* data, size_t offset) {
    return static_cast<uint16_t>(
        (static_cast<uint16_t>(data[offset]) << 8) |
        static_cast<uint16_t>(data[offset + 1]));
}

// Escape a string for safe embedding inside a JSON string literal.
// Used when serialising struct fields (e.g. GalaxyLedgerEntry.metadata)
// that may themselves contain JSON with quotes.
std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

// Apply the configurable slow-hook sleep if g_slow_hook_ms > 0.
void apply_slow_hook(const char* hook_name) {
    const int ms = g_slow_hook_ms.load(std::memory_order_relaxed);
    if (ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    (void)hook_name;
}

// Log a hook invocation at INFO level.
void log_hook(const char* hook_name, const std::string& detail = "") {
    const std::string msg = std::string("[test_plugin] ") + hook_name +
                            (detail.empty() ? "" : (" " + detail));
    g_api->log(GALAXY_LOG_INFO, msg.c_str());
}

// ---------------------------------------------------------------------------
// Test RPCs (section 6.3: rpcId is an ASCII string, max 64 bytes).
// ---------------------------------------------------------------------------

constexpr const char* kRpcTestMalloc       = "test/malloc";
constexpr const char* kRpcTestStrandId     = "test/strand_id";
constexpr const char* kRpcTestRuntimeCtx   = "test/runtime_context";
constexpr const char* kRpcTestSlowHookMs   = "test/slow_hook_ms";
// E-13 helper: occupy the GLOBAL STRAND for N ms from inside a single
// hook invocation. Unlike slow_hook_ms (which sleeps once per message and
// therefore throttles the reader that feeds it -- self-limiting), this
// blocks the strand ONCE so connections parked on a *different*
// io_context keep reading and posting: the pending counter then grows
// for real and the 10s monitor sample can observe it.
constexpr const char* kRpcTestBlockStrand  = "test/block_strand";
constexpr const char* kRpcTestApiSmoke     = "test/api_smoke";
constexpr const char* kRpcTestPurchaseApprove = "test/purchase_approve";
constexpr const char* kRpcTestCreateTimers = "test/create_timers";
constexpr const char* kRpcTestHttp         = "test/http";
constexpr const char* kRpcTestHttpResult   = "test/http_result";
constexpr const char* kRpcTestDeadlock     = "test/deadlock_trigger";
constexpr const char* kRpcTestMarkDirtyOff = "test/mark_dirty_offstrand";
constexpr const char* kRpcTestStorage      = "test/storage";
constexpr const char* kRpcTestBeforeHook   = "test/before_hook";
constexpr const char* kRpcTestChatHook     = "test/chat_hook";
constexpr const char* kRpcTestBigResponse  = "test/big_response";
constexpr const char* kRpcTestDupRpc       = "test/dup_rpc";
constexpr const char* kRpcTestKickPlayer   = "test/kick_player";
constexpr const char* kRpcTestDismissRoom  = "test/dismiss_room";
constexpr const char* kRpcTestBcastExclude = "test/broadcast_room_exclude";
constexpr const char* kRpcTestBcastList    = "test/broadcast_room_list";
constexpr const char* kRpcTestIsPlayerInRoom = "test/is_player_in_room";
constexpr const char* kRpcTestSetRoomLabel = "test/set_room_label";
constexpr const char* kRpcTestGetRoomLabel = "test/get_room_label";
constexpr const char* kRpcTestEndGame      = "test/end_game";
constexpr const char* kRpcTestPlayerInfo   = "test/player_info";
constexpr const char* kRpcTestTimerCancel  = "test/timer_cancel";
constexpr const char* kRpcTestLogLevels    = "test/log_levels";
constexpr const char* kRpcTestSendMessage  = "test/send_message";
constexpr const char* kRpcTestBcastGlobal  = "test/broadcast_global";
constexpr const char* kRpcTestEncodeMsg    = "test/encode_message";
constexpr const char* kRpcTestBatchSave    = "test/batch_save";
constexpr const char* kRpcTestWouldLog     = "test/would_log";
constexpr const char* kRpcTestParseLevel   = "test/parse_level";
constexpr const char* kRpcTestPurchase     = "test/purchase";
constexpr const char* kRpcTestRoomSignal   = "test/room_signal";
constexpr const char* kRpcTestStartGame    = "test/start_game";
constexpr const char* kRpcTestLockRoom     = "test/lock_room";
constexpr const char* kRpcTestUnlockRoom   = "test/unlock_room";
constexpr const char* kRpcTestSetRoomMeta  = "test/set_room_metadata";
constexpr const char* kRpcTestGetRoomMeta  = "test/get_room_metadata";
constexpr const char* kRpcTestGetRoomPlayers = "test/get_room_players";
constexpr const char* kRpcTestGetRoomOwner = "test/get_room_owner";
constexpr const char* kRpcTestGetRoomCount = "test/get_room_player_count";
constexpr const char* kRpcTestRoomBeforeHook = "test/room_before_hook";
constexpr const char* kRpcTestChat         = "test/chat";
constexpr const char* kRpcTestMatch        = "test/match";
constexpr const char* kRpcTestTournament   = "test/tournament";
constexpr const char* kRpcTestLbReset      = "test/leaderboard_reset";
// §2.3 leaderboard comprehensive test RPC. Single RPC with text subcommands
// covering all 14+ leaderboard SDK APIs (create/delete/update/incr/getScore/
// getRank/getTop/getSurrounding/getPage/getScoresBatch/getRanksBatch/
// getSize/list/removePlayer/clear/saveSnapshot). See handler for format.
constexpr const char* kRpcTestLbOp         = "test/lb_op";
constexpr const char* kRpcTestChangePassword    = "test/change_password";
constexpr const char* kRpcTestUpdateProfile     = "test/update_profile";
constexpr const char* kRpcTestGetPlayerProfile  = "test/get_player_profile";
constexpr const char* kRpcTestExportAccount     = "test/export_account";
constexpr const char* kRpcTestDeleteAccount     = "test/delete_account";
constexpr const char* kRpcTestGetActiveSessions = "test/get_active_sessions";
constexpr const char* kRpcTestRevokeSession     = "test/revoke_session";
// §2.1 wallet test RPCs (W-01~W-15). These expose the wallet SDK APIs
// (getWallet / updateWallet / batchUpdateWallet / getWalletLedger) that
// have no client-facing message ID, plus a binary-mode extension to
// test/purchase that allows full control over expectedVersion.
constexpr const char* kRpcTestGetWallet         = "test/get_wallet";
constexpr const char* kRpcTestUpdateWallet      = "test/update_wallet";
constexpr const char* kRpcTestBatchUpdateWallet = "test/batch_update_wallet";
constexpr const char* kRpcTestGetWalletLedger   = "test/get_wallet_ledger";
// §2.7 notification test RPCs (N-01~N-10). These expose the notification SDK
// APIs (sendNotification / sendNotificationBatch / getNotifications /
// markNotificationsRead / deleteNotifications) that have no client-facing
// message ID routed by the framework.
constexpr const char* kRpcTestSendNotif         = "test/send_notification";
constexpr const char* kRpcTestSendNotifBatch    = "test/send_notification_batch";
constexpr const char* kRpcTestGetNotifs         = "test/get_notifications";
constexpr const char* kRpcTestMarkRead          = "test/mark_read";
constexpr const char* kRpcTestDeleteNotifs      = "test/delete_notifications";
constexpr const char* kRpcTestNotifOnTimer      = "test/notify_via_timer";
constexpr const char* kRpcTestStartTimerCustom  = "test/start_timer_custom";
constexpr const char* kRpcTestScheduleCronCustom = "test/schedule_cron_custom";
constexpr const char* kRpcTestStorageOnTimer    = "test/storage_on_timer";
constexpr const char* kRpcTestMatchCancelHook   = "test/set_match_cancel_hook";
constexpr const char* kRpcTestExpandCancelHook  = "test/set_expand_cancel_hook";
// §2.8 tournament test RPCs (T-01~T-13). These expose the tournament SDK APIs
// (createTournament / joinTournament / submitTournamentScore / cancelTournament
// / getTournamentInfo / getTournamentList) that have no client-facing message
// ID routed by the framework. joinTournament/submitTournamentScore are void in
// the SDK, so rejection error codes (6101-6105) are logged by GalaxyServiceImpl
// and verified via the server log.
constexpr const char* kRpcTestTourCreate        = "test/tournament_create";
constexpr const char* kRpcTestTourJoin          = "test/tournament_join";
constexpr const char* kRpcTestTourSubmit        = "test/tournament_submit";
constexpr const char* kRpcTestTourCancel        = "test/tournament_cancel";
constexpr const char* kRpcTestTourInfo          = "test/tournament_info";
constexpr const char* kRpcTestTourList          = "test/tournament_list";

// Business message id for echo testing (0x1000-0xFFFF range).
constexpr uint16_t kMsgEcho = 0x1001;

// ---------------------------------------------------------------------------
// Business message handler: echo.
// Returns the payload unchanged — used to exercise onBeforeMessage /
// onAfterMessage and the message-processing pipeline.
// ---------------------------------------------------------------------------
GalaxyBuffer handle_echo(const GalaxyRuntimeContext* ctx, int32_t playerId,
                         const uint8_t* data, int32_t dataLen) {
    (void)ctx;
    log_hook("handle_echo",
             "pid=" + std::to_string(playerId) +
             " len=" + std::to_string(dataLen));
    return dup_buffer(data, dataLen);
}

// ===========================================================================
// 37 hooks (section 6.2). Each logs + returns defaults.
// ===========================================================================

// ---- Lifecycle (6) ----

int32_t on_version_check(const GalaxyRuntimeContext* ctx,
                         const char* clientVersion) {
    (void)ctx;
    apply_slow_hook("onVersionCheck");
    const std::string v = clientVersion ? clientVersion : "";
    log_hook("onVersionCheck", v);
    // P-04 blackbox test: reject versions prefixed with "reject-" so the
    // framework returns error_code=4 (VersionRejected) and disconnects.
    if (v.rfind("reject-", 0) == 0) {
        return 0;
    }
    return 1;  // accept all other versions (test plugin)
}

void on_player_registered(const GalaxyRuntimeContext* ctx, int32_t playerId) {
    (void)ctx;
    apply_slow_hook("onPlayerRegistered");
    log_hook("onPlayerRegistered", "pid=" + std::to_string(playerId));
}

void on_device_auth(const GalaxyRuntimeContext* ctx, const char* deviceId,
                    int32_t playerId) {
    (void)ctx;
    apply_slow_hook("onDeviceAuth");
    log_hook("onDeviceAuth",
             "pid=" + std::to_string(playerId) +
             " dev=" + (deviceId ? deviceId : ""));
}

void on_custom_auth(const GalaxyRuntimeContext* ctx, const char* customId,
                    int32_t playerId) {
    (void)ctx;
    apply_slow_hook("onCustomAuth");
    log_hook("onCustomAuth",
             "pid=" + std::to_string(playerId) +
             " custom=" + (customId ? customId : ""));
}

void on_player_loaded(const GalaxyRuntimeContext* ctx, int32_t playerId,
                      const uint8_t* data, int32_t dataLen) {
    (void)ctx; (void)data;
    apply_slow_hook("onPlayerLoaded");
    log_hook("onPlayerLoaded",
             "pid=" + std::to_string(playerId) +
             " blobLen=" + std::to_string(dataLen));
}

GalaxyBuffer on_player_save(const GalaxyRuntimeContext* ctx,
                            int32_t playerId) {
    (void)ctx;
    apply_slow_hook("onPlayerSave");
    log_hook("onPlayerSave", "pid=" + std::to_string(playerId));
    return GalaxyBuffer{nullptr, 0};  // no legacy blob
}

// ---- Room events (9) ----

int32_t on_before_room_create(const GalaxyRuntimeContext* ctx,
                              int32_t creatorId, const char* category,
                              int32_t maxPlayers, int32_t encrypted,
                              const uint8_t* metadata, int32_t metadataLen,
                              const char* label) {
    (void)ctx; (void)metadata; (void)metadataLen;
    apply_slow_hook("onBeforeRoomCreate");
    log_hook("onBeforeRoomCreate",
             "creator=" + std::to_string(creatorId) +
             " cat=" + (category ? category : "") +
             " max=" + std::to_string(maxPlayers) +
             " enc=" + std::to_string(encrypted) +
             " label=" + (label ? label : ""));
    // R-31: bit 0 of g_room_before_hook_mask -> reject room creation.
    const int mask = g_room_before_hook_mask.load(std::memory_order_relaxed);
    return (mask & 0x1) ? 0 : 1;
}

void on_room_created(const GalaxyRuntimeContext* ctx, int32_t roomId,
                     const char* category, int32_t maxPlayers,
                     const uint8_t* metadata, int32_t metadataLen,
                     const char* label) {
    (void)ctx; (void)metadata; (void)metadataLen;
    // E-05: apply the configurable slow-hook sleep so the framework's
    // invoke_hook timing monitor logs ERROR (>50ms) when g_slow_hook_ms=100.
    apply_slow_hook("onRoomCreated");
    log_hook("onRoomCreated",
             "rid=" + std::to_string(roomId) +
             " cat=" + (category ? category : "") +
             " max=" + std::to_string(maxPlayers) +
             " label=" + (label ? label : ""));
}

void on_room_destroyed(const GalaxyRuntimeContext* ctx, int32_t roomId) {
    (void)ctx;
    apply_slow_hook("onRoomDestroyed");
    log_hook("onRoomDestroyed", "rid=" + std::to_string(roomId));
}

int32_t on_before_player_enter_room(const GalaxyRuntimeContext* ctx,
                                    int32_t roomId, int32_t playerId) {
    (void)ctx;
    apply_slow_hook("onBeforePlayerEnterRoom");
    log_hook("onBeforePlayerEnterRoom",
             "rid=" + std::to_string(roomId) +
             " pid=" + std::to_string(playerId));
    // R-32: bit 1 of g_room_before_hook_mask -> reject player enter.
    const int mask = g_room_before_hook_mask.load(std::memory_order_relaxed);
    return (mask & 0x2) ? 0 : 1;
}

void on_player_enter_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                          int32_t playerId) {
    (void)ctx;
    apply_slow_hook("onPlayerEnterRoom");
    log_hook("onPlayerEnterRoom",
             "rid=" + std::to_string(roomId) +
             " pid=" + std::to_string(playerId));
}

int32_t on_before_player_leave_room(const GalaxyRuntimeContext* ctx,
                                    int32_t roomId, int32_t playerId,
                                    int32_t kickedFlag) {
    (void)ctx;
    apply_slow_hook("onBeforePlayerLeaveRoom");
    log_hook("onBeforePlayerLeaveRoom",
             "rid=" + std::to_string(roomId) +
             " pid=" + std::to_string(playerId) +
             " kicked=" + std::to_string(kickedFlag));
    // R-33: bit 2 of g_room_before_hook_mask -> reject player leave (and thus
    // reject kick, which routes through onBeforePlayerLeaveRoom with kicked=1).
    const int mask = g_room_before_hook_mask.load(std::memory_order_relaxed);
    return (mask & 0x4) ? 0 : 1;
}

void on_player_leave_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                          int32_t playerId, int32_t kickedFlag) {
    (void)ctx;
    apply_slow_hook("onPlayerLeaveRoom");
    log_hook("onPlayerLeaveRoom",
             "rid=" + std::to_string(roomId) +
             " pid=" + std::to_string(playerId) +
             " kicked=" + std::to_string(kickedFlag));
}

void on_player_kicked(const GalaxyRuntimeContext* ctx, int32_t roomId,
                      int32_t playerId, int32_t kickerId, int32_t reason) {
    (void)ctx;
    apply_slow_hook("onPlayerKicked");
    log_hook("onPlayerKicked",
             "rid=" + std::to_string(roomId) +
             " pid=" + std::to_string(playerId) +
             " kicker=" + std::to_string(kickerId) +
             " reason=" + std::to_string(reason));
}

void on_room_owner_changed(const GalaxyRuntimeContext* ctx, int32_t roomId,
                           int32_t newOwnerId) {
    (void)ctx;
    apply_slow_hook("onRoomOwnerChanged");
    log_hook("onRoomOwnerChanged",
             "rid=" + std::to_string(roomId) +
             " newOwner=" + std::to_string(newOwnerId));
}

// ---- Ready state (1) ----

void on_player_ready_changed(const GalaxyRuntimeContext* ctx, int32_t roomId,
                             int32_t playerId, int32_t isReadyFlag) {
    (void)ctx;
    apply_slow_hook("onPlayerReadyChanged");
    log_hook("onPlayerReadyChanged",
             "rid=" + std::to_string(roomId) +
             " pid=" + std::to_string(playerId) +
             " ready=" + std::to_string(isReadyFlag));
}

// ---- Game events (3) ----

int32_t on_before_game_start(const GalaxyRuntimeContext* ctx, int32_t roomId,
                             const int32_t* playerIds, int32_t playerCount) {
    (void)ctx; (void)playerIds;
    apply_slow_hook("onBeforeGameStart");
    log_hook("onBeforeGameStart",
             "rid=" + std::to_string(roomId) +
             " count=" + std::to_string(playerCount));
    // R-36: bit 3 of g_room_before_hook_mask -> reject game start.
    const int mask = g_room_before_hook_mask.load(std::memory_order_relaxed);
    return (mask & 0x8) ? 0 : 1;
}

void on_game_start(const GalaxyRuntimeContext* ctx, int32_t roomId,
                   const int32_t* playerIds, int32_t playerCount) {
    (void)ctx; (void)playerIds;
    apply_slow_hook("onGameStart");
    log_hook("onGameStart",
             "rid=" + std::to_string(roomId) +
             " count=" + std::to_string(playerCount));
    // E-23: when deadlock trigger is set, call markDirty (a "global or
    // room strand" API) from inside this room-strand hook. The framework
    // should detect the cross-strand call and auto-post it back to the
    // global strand, avoiding a deadlock.
    if (g_deadlock_trigger.load(std::memory_order_relaxed) && playerCount > 0) {
        g_api->log(GALAXY_LOG_INFO,
                   ("E-23 deadlock test: calling markDirty from room strand "
                    "(rid=" + std::to_string(roomId) + ")").c_str());
        g_api->markDirty(playerIds[0]);
        g_api->log(GALAXY_LOG_INFO, "E-23 deadlock test: markDirty returned (no deadlock)");
    }
}

void on_game_end(const GalaxyRuntimeContext* ctx, int32_t roomId,
                 const uint8_t* resultData, int32_t resultDataLen) {
    (void)ctx; (void)resultData;
    apply_slow_hook("onGameEnd");
    log_hook("onGameEnd",
             "rid=" + std::to_string(roomId) +
             " resultLen=" + std::to_string(resultDataLen));
}

// ---- Connection events (2) ----

void on_player_disconnected(const GalaxyRuntimeContext* ctx,
                            int32_t playerId, int32_t roomId,
                            int32_t intentionalFlag) {
    (void)ctx;
    apply_slow_hook("onPlayerDisconnected");
    log_hook("onPlayerDisconnected",
             "pid=" + std::to_string(playerId) +
             " rid=" + std::to_string(roomId) +
             " intentional=" + std::to_string(intentionalFlag));
}

void on_player_reconnected(const GalaxyRuntimeContext* ctx,
                           int32_t playerId, int32_t roomId) {
    (void)ctx;
    apply_slow_hook("onPlayerReconnected");
    log_hook("onPlayerReconnected",
             "pid=" + std::to_string(playerId) +
             " rid=" + std::to_string(roomId));
}

// ---- Timer callbacks (2) ----

void on_timer(const GalaxyRuntimeContext* ctx, uint64_t timerId) {
    (void)ctx;
    apply_slow_hook("onTimer");
    log_hook("onTimer", "tid=" + std::to_string(timerId));
    if (g_pending_timer_notif.active) {
        PendingTimerNotification n = g_pending_timer_notif;
        g_pending_timer_notif.active = false;
        if (g_api != nullptr && g_api->sendNotification != nullptr) {
            g_api->sendNotification(n.pid, n.code, n.content.c_str(), 1);
        }
    }
    if (g_pending_timer_storage.active) {
        PendingTimerStorage st = g_pending_timer_storage;
        g_pending_timer_storage.active = false;
        int32_t ok = 0;
        if (g_api != nullptr && g_api->writeStorageObject != nullptr) {
            ok = g_api->writeStorageObject(
                st.collection.c_str(), st.key.c_str(),
                st.value.empty() ? nullptr : st.value.data(),
                static_cast<int32_t>(st.value.size()), 1, -1);
        }
        if (g_api != nullptr && g_api->log != nullptr) {
            g_api->log(GALAXY_LOG_INFO,
                       ok ? "storage_on_timer result=ok"
                          : "storage_on_timer result=fail");
        }
    }
}

void on_cron_job(const GalaxyRuntimeContext* ctx, uint64_t jobId) {
    (void)ctx;
    apply_slow_hook("onCronJob");
    log_hook("onCronJob", "jid=" + std::to_string(jobId));
}

// ---- Match events (5) ----

void on_match_enqueued(const GalaxyRuntimeContext* ctx, int32_t playerId,
                       int32_t requiredPlayers,
                       const uint8_t* userMatchData,
                       int32_t userMatchDataLen,
                       const char* matchCriteria) {
    (void)ctx; (void)userMatchData; (void)userMatchDataLen;
    apply_slow_hook("onMatchEnqueued");
    log_hook("onMatchEnqueued",
             "pid=" + std::to_string(playerId) +
             " need=" + std::to_string(requiredPlayers) +
             " criteria=" + (matchCriteria ? matchCriteria : ""));
}

GalaxyBuffer on_match_request(const GalaxyRuntimeContext* ctx,
                              const GalaxyMatchEntry* entries,
                              int32_t entryCount,
                              int32_t requiredPlayers) {
    (void)ctx;
    apply_slow_hook("onMatchRequest");
    log_hook("onMatchRequest",
             "entries=" + std::to_string(entryCount) +
             " need=" + std::to_string(requiredPlayers));
    const int mode = g_match_request_mode.load(std::memory_order_relaxed);
    if (mode == 2) {
        // M-03 negative control / block matching: always return empty.
        return GalaxyBuffer{nullptr, 0};
    }
    if (entryCount < requiredPlayers) {
        return GalaxyBuffer{nullptr, 0};
    }
    // Take the first requiredPlayers entries.
    std::vector<int32_t> picked;
    picked.reserve(static_cast<size_t>(requiredPlayers));
    for (int32_t i = 0; i < requiredPlayers; ++i) {
        picked.push_back(entries[i].playerId);
    }
    if (mode == 1) {
        // M-10: append an out-of-pool id so validate_match rejects the result.
        picked.push_back(g_match_bogus_id.load(std::memory_order_relaxed));
    }
    return dup_buffer(reinterpret_cast<const uint8_t*>(picked.data()),
                      static_cast<int32_t>(picked.size() * sizeof(int32_t)));
}

char* on_match_criteria_expand(const GalaxyRuntimeContext* ctx,
                               const char* currentCriteria, int32_t round) {
    apply_slow_hook("onMatchCriteriaExpand");
    log_hook("onMatchCriteriaExpand",
             "round=" + std::to_string(round) +
             " criteria=" + (currentCriteria ? currentCriteria : ""));
    if (g_expand_cancel_enabled.exchange(0, std::memory_order_relaxed) != 0) {
        int pid = ctx ? ctx->playerId : 0;
        if (pid != 0 && g_api != nullptr && g_api->cancelMatch != nullptr) {
            g_api->cancelMatch(pid);
        }
    }
    // After round 3, return empty (match all).
    if (round >= 3) return dup_cstr("");
    return dup_cstr(currentCriteria ? currentCriteria : "");
}

void on_match_canceled(const GalaxyRuntimeContext* ctx, int32_t playerId,
                       int32_t reason) {
    (void)ctx;
    apply_slow_hook("onMatchCanceled");
    log_hook("onMatchCanceled",
             "pid=" + std::to_string(playerId) +
             " reason=" + std::to_string(reason));
    const int target =
        g_match_cancel_target.exchange(0, std::memory_order_relaxed);
    if (target != 0 && g_api != nullptr && g_api->cancelMatch != nullptr) {
        g_api->cancelMatch(target);
    }
}

void on_match_success(const GalaxyRuntimeContext* ctx,
                      const int32_t* playerIds, int32_t playerCount) {
    (void)ctx; (void)playerIds;
    apply_slow_hook("onMatchSuccess");
    log_hook("onMatchSuccess", "count=" + std::to_string(playerCount));
}

// ---- Server shutdown (1) ----

void on_server_shutdown(const GalaxyRuntimeContext* ctx) {
    (void)ctx;
    apply_slow_hook("onServerShutdown");
    log_hook("onServerShutdown");
}

// ---- Chat filter (1, optional) ----

char* on_chat_message(const GalaxyRuntimeContext* ctx, int32_t playerId,
                      const char* channelId, const char* message) {
    (void)ctx;
    apply_slow_hook("onChatMessage");
    log_hook("onChatMessage",
             "pid=" + std::to_string(playerId) +
             " ch=" + (channelId ? channelId : ""));
    // C-10/C-11: behavior mode controls the returned string.
    //   0 = pass-through (return copy of original message)
    //   1 = intercept (return empty string -> message dropped)
    //   2 = modify (replace "bad" with "***" in the message)
    const int mode = g_chat_hook_mode.load(std::memory_order_relaxed);
    std::string msg(message ? message : "");
    if (mode == 1) {
        // Intercept: return empty string so the framework drops the message.
        return dup_cstr("");
    }
    if (mode == 2) {
        // Modify: replace all occurrences of "bad" with "***".
        const std::string needle = "bad";
        const std::string repl = "***";
        size_t pos = 0;
        while ((pos = msg.find(needle, pos)) != std::string::npos) {
            msg.replace(pos, needle.size(), repl);
            pos += repl.size();
        }
    }
    return dup_cstr(msg);
}

// ---- Tournament / leaderboard / purchase / signal / rpc (5) ----

void on_tournament_ended(const GalaxyRuntimeContext* ctx,
                         const char* tournamentId) {
    (void)ctx;
    apply_slow_hook("onTournamentEnded");
    log_hook("onTournamentEnded",
             "tid=" + std::string(tournamentId ? tournamentId : ""));
}

void on_leaderboard_reset(const GalaxyRuntimeContext* ctx,
                          const char* name) {
    (void)ctx;
    apply_slow_hook("onLeaderboardReset");
    log_hook("onLeaderboardReset",
             "name=" + std::string(name ? name : ""));
}

int32_t on_purchase_item(const GalaxyRuntimeContext* ctx, int32_t playerId,
                         const char* itemId, int64_t price,
                         const char* currency) {
    (void)ctx; (void)playerId; (void)itemId; (void)price; (void)currency;
    apply_slow_hook("onPurchaseItem");
    log_hook("onPurchaseItem",
             "pid=" + std::to_string(playerId) +
             " item=" + (itemId ? itemId : "") +
             " price=" + std::to_string(price) +
             " cur=" + (currency ? currency : ""));
    return g_purchase_approve.load(std::memory_order_relaxed) ? 1 : 0;
}

void on_room_signal(const GalaxyRuntimeContext* ctx, int32_t roomId,
                    const char* signalData) {
    (void)ctx;
    apply_slow_hook("onRoomSignal");
    log_hook("onRoomSignal",
             "rid=" + std::to_string(roomId) +
             " data=" + (signalData ? signalData : ""));
}

// ---- Message before/after (2, optional) ----

GalaxyBuffer on_before_message(const GalaxyRuntimeContext* ctx,
                               int32_t playerId, int32_t msgId,
                               const uint8_t* data, int32_t dataLen) {
    (void)ctx;
    // Apply the stricter onBeforeMessage sleep (section 6.3: 5ms/10ms).
    const int ms = g_slow_before_ms.load(std::memory_order_relaxed);
    if (ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    log_hook("onBeforeMessage",
             "pid=" + std::to_string(playerId) +
             " msg=0x" + ([msgId]{
                 char buf[16];
                 std::snprintf(buf, sizeof(buf), "%x",
                               static_cast<unsigned>(msgId));
                 return std::string(buf);
             }()) +
             " len=" + std::to_string(dataLen) +
             " mode=" + std::to_string(g_before_hook_mode.load(
                            std::memory_order_relaxed)));
    // B-01/B-02: behavior mode controls the returned buffer.
    //   0 = pass-through (return copy of original data)
    //   1 = modify (return "new")
    //   2 = intercept (return empty -> error code 3)
    const int mode = g_before_hook_mode.load(std::memory_order_relaxed);
    if (mode == 1) {
        static const uint8_t kReplacement[] = {'n', 'e', 'w'};
        return dup_buffer(kReplacement, 3);
    }
    if (mode == 2) {
        return GalaxyBuffer{nullptr, 0};
    }
    return dup_buffer(data, dataLen);
}

void on_after_message(const GalaxyRuntimeContext* ctx, int32_t playerId,
                      int32_t msgId, const uint8_t* requestData,
                      int32_t requestDataLen, const uint8_t* responseData,
                      int32_t responseDataLen) {
    (void)ctx; (void)requestData; (void)responseData;
    apply_slow_hook("onAfterMessage");
    log_hook("onAfterMessage",
             "pid=" + std::to_string(playerId) +
             " msg=0x" + ([msgId]{
                 char buf[16];
                 std::snprintf(buf, sizeof(buf), "%x",
                               static_cast<unsigned>(msgId));
                 return std::string(buf);
             }()) +
             " reqLen=" + std::to_string(requestDataLen) +
             " respLen=" + std::to_string(responseDataLen));
}

// ---- RPC (1) ----

// §5 storage test RPC handler. Pipe-delimited text protocol (see on_rpc_request
// comment for the field layout). Returns a response string.
std::string handle_storage_rpc(const std::string& body) {
    // Split body by '|'.
    std::vector<std::string> parts;
    {
        size_t start = 0;
        while (start <= body.size()) {
            size_t pos = body.find('|', start);
            if (pos == std::string::npos) {
                parts.push_back(body.substr(start));
                break;
            }
            parts.push_back(body.substr(start, pos - start));
            start = pos + 1;
        }
    }
    if (parts.empty()) return "fail|empty";

    const std::string& op = parts[0];

    // hex decode helper.
    auto hex_decode = [](const std::string& hex) -> std::vector<uint8_t> {
        std::vector<uint8_t> out;
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            auto hv = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return 0;
            };
            out.push_back(static_cast<uint8_t>(
                (hv(hex[i]) << 4) | hv(hex[i + 1])));
        }
        return out;
    };
    // hex encode helper.
    auto hex_encode = [](const uint8_t* data, int32_t len) -> std::string {
        static const char* kHex = "0123456789abcdef";
        std::string s;
        s.reserve(static_cast<size_t>(len) * 2);
        for (int32_t i = 0; i < len; ++i) {
            s.push_back(kHex[(data[i] >> 4) & 0x0F]);
            s.push_back(kHex[data[i] & 0x0F]);
        }
        return s;
    };

    if (op == "write") {
        // write|collection|key|perm|ver|hexvalue
        if (parts.size() < 6) return "fail|args";
        const std::string& coll = parts[1];
        const std::string& key = parts[2];
        const int perm = std::atoi(parts[3].c_str());
        const int64_t ver = std::strtoll(parts[4].c_str(), nullptr, 10);
        std::vector<uint8_t> val = hex_decode(parts[5]);
        const int32_t ok = g_api->writeStorageObject(
            coll.c_str(), key.c_str(), val.data(),
            static_cast<int32_t>(val.size()), perm, ver);
        return ok ? "ok" : "fail";
    }

    if (op == "read") {
        // read|collection|owner|key
        if (parts.size() < 4) return "fail|args";
        const std::string& coll = parts[1];
        const int32_t owner = std::atoi(parts[2].c_str());
        const std::string& key = parts[3];
        GalaxyBuffer buf{nullptr, 0};
        const int32_t ok = g_api->readStorageObject(
            coll.c_str(), owner, key.c_str(), &buf);
        if (!ok) return "fail";
        std::string result = "ok|" + hex_encode(buf.data, buf.length);
        if (buf.data) g_api->galaxy_free(buf.data);
        return result;
    }

    if (op == "read_batch") {
        // read_batch|collection|owner|k1,k2,k3
        if (parts.size() < 4) return "fail|args";
        const std::string& coll = parts[1];
        const int32_t owner = std::atoi(parts[2].c_str());
        // split keys by ','
        std::vector<std::string> keys;
        {
            size_t start = 0;
            std::string ks = parts[3];
            while (start <= ks.size()) {
                size_t pos = ks.find(',', start);
                if (pos == std::string::npos) {
                    keys.push_back(ks.substr(start));
                    break;
                }
                keys.push_back(ks.substr(start, pos - start));
                start = pos + 1;
            }
        }
        std::vector<const char*> key_ptrs;
        for (const auto& k : keys) key_ptrs.push_back(k.c_str());
        GalaxyBuffer buf = g_api->readStorageObjects(
            coll.c_str(), owner, key_ptrs.data(),
            static_cast<int32_t>(key_ptrs.size()));
        // Struct-array layout: [int32_t count][count * GalaxyStorageObject]
        int32_t count = 0;
        if (buf.data && buf.length >= 4) {
            std::memcpy(&count, buf.data, 4);
        }
        std::string result = "ok|" + std::to_string(count);
        if (count > 0 && buf.data) {
            const GalaxyStorageObject* objs =
                reinterpret_cast<const GalaxyStorageObject*>(buf.data + 4);
            for (int32_t i = 0; i < count; ++i) {
                result += "|" + std::string(objs[i].key) + "=" +
                          hex_encode(objs[i].value, objs[i].valueLen) +
                          ":" + std::to_string(objs[i].version);
            }
        }
        if (buf.data) g_api->galaxy_free(buf.data);
        return result;
    }

    if (op == "list") {
        // list|collection|owner|limit|cursor
        if (parts.size() < 5) return "fail|args";
        const std::string& coll = parts[1];
        const int32_t owner = std::atoi(parts[2].c_str());
        const int32_t limit = std::atoi(parts[3].c_str());
        const int64_t cursor = std::strtoll(parts[4].c_str(), nullptr, 10);
        GalaxyBuffer buf = g_api->listStorageObjects(
            coll.c_str(), owner, limit, cursor);
        int32_t count = 0;
        if (buf.data && buf.length >= 4) {
            std::memcpy(&count, buf.data, 4);
        }
        std::string result = "ok|" + std::to_string(count);
        if (count > 0 && buf.data) {
            const GalaxyStorageObject* objs =
                reinterpret_cast<const GalaxyStorageObject*>(buf.data + 4);
            for (int32_t i = 0; i < count; ++i) {
                result += "|" + std::string(objs[i].key) + "=" +
                          hex_encode(objs[i].value, objs[i].valueLen) +
                          ":" + std::to_string(objs[i].version) +
                          ":" + std::to_string(objs[i].permission);
            }
        }
        if (buf.data) g_api->galaxy_free(buf.data);
        return result;
    }

    if (op == "delete") {
        // delete|collection|key
        if (parts.size() < 3) return "fail|args";
        g_api->deleteStorageObject(parts[1].c_str(), parts[2].c_str());
        return "ok";
    }

    if (op == "delete_batch") {
        // delete_batch|collection|k1,k2,k3
        if (parts.size() < 3) return "fail|args";
        std::vector<std::string> keys;
        {
            size_t start = 0;
            std::string ks = parts[2];
            while (start <= ks.size()) {
                size_t pos = ks.find(',', start);
                if (pos == std::string::npos) {
                    keys.push_back(ks.substr(start));
                    break;
                }
                keys.push_back(ks.substr(start, pos - start));
                start = pos + 1;
            }
        }
        std::vector<const char*> key_ptrs;
        for (const auto& k : keys) key_ptrs.push_back(k.c_str());
        g_api->deleteStorageObjects(
            parts[1].c_str(), key_ptrs.data(),
            static_cast<int32_t>(key_ptrs.size()));
        return "ok";
    }

    return "fail|unknown_op";
}

GalaxyBuffer on_rpc_request(const GalaxyRuntimeContext* ctx,
                            int32_t playerId, const char* rpcId,
                            const uint8_t* payload, int32_t payloadLen) {
    apply_slow_hook("onRpcRequest");
    (void)payload;
    const std::string id = rpcId ? rpcId : "";
    log_hook("onRpcRequest",
             "pid=" + std::to_string(playerId) +
             " rpc=\"" + id + "\" len=" + std::to_string(payloadLen));

    if (id == kRpcTestMalloc) {
        // Sdk-04: allocate via galaxy_malloc and record the address.
        constexpr int32_t kAllocSize = 64;
        void* p = g_api->galaxy_malloc(kAllocSize);
        g_last_malloc_addr.store(p, std::memory_order_relaxed);
        std::memset(p, 0xAB, kAllocSize);
        // Return the buffer so the framework frees it via galaxy_free.
        return GalaxyBuffer{static_cast<uint8_t*>(p), kAllocSize};
    }

    if (id == kRpcTestStrandId) {
        // Sdk-07 / Sdk-16: return the current thread id as a string.
        // The framework guarantees room-strand hooks run on the bound thread;
        // global-strand hooks run on thread 0. This lets black-box tests
        // verify strand affinity by comparing thread ids across hooks.
        const auto tid = std::this_thread::get_id();
        std::ostringstream oss;
        oss << tid;
        return dup_string_buffer(oss.str());
    }

    if (id == kRpcTestRuntimeCtx) {
        // Sdk-11: return all GalaxyRuntimeContext fields as JSON so black-box
        // tests can verify the framework passes the full context correctly.
        // executionMode must be "rpc" for the RPC path.
        std::ostringstream oss;
        oss << "{\"playerId\":" << ctx->playerId
            << ",\"sessionId\":" << ctx->sessionId
            << ",\"clientIp\":\"" << (ctx->clientIp ? ctx->clientIp : "") << "\""
            << ",\"clientPort\":" << ctx->clientPort
            << ",\"executionMode\":\"" << (ctx->executionMode ? ctx->executionMode : "") << "\""
            << ",\"roomId\":" << ctx->roomId
            << ",\"serverTime\":" << ctx->serverTime
            << ",\"serverVersion\":\"" << (ctx->serverVersion ? ctx->serverVersion : "") << "\""
            << "}";
        return dup_string_buffer(oss.str());
    }

    if (id == kRpcTestSlowHookMs) {
        // Set the slow-hook sleep. Payload format: "<ms>" or "<ms> <before_ms>".
        //   ms        — sleep for all hooks (onTimer/onCronJob/onAfterMessage/etc.)
        //   before_ms — sleep for onBeforeMessage (stricter §6.3 thresholds)
        // Both default to 0 when omitted.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int ms = 0, before_ms = 0;
        const int n = std::sscanf(body.c_str(), "%d %d", &ms, &before_ms);
        if (n >= 1) {
            g_slow_hook_ms.store(ms, std::memory_order_relaxed);
        }
        if (n >= 2) {
            g_slow_before_ms.store(before_ms, std::memory_order_relaxed);
        }
        const std::string resp = "{\"hook_ms\":" +
            std::to_string(g_slow_hook_ms.load(std::memory_order_relaxed)) +
            ",\"before_ms\":" +
            std::to_string(g_slow_before_ms.load(std::memory_order_relaxed)) +
            "}";
        return dup_string_buffer(resp);
    }

    if (id == kRpcTestPurchaseApprove) {
        // Toggle onPurchaseItem approval. Payload: "1" or "0".
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const int val = (body == "1" || body == "true") ? 1 : 0;
        g_purchase_approve.store(val, std::memory_order_relaxed);
        return dup_string_buffer(std::string("{\"approve\":") +
            std::to_string(val) + "}");
    }

    if (id == kRpcTestBlockStrand) {
        // Block the calling strand (onRpcRequest runs on the global strand)
        // for the requested number of milliseconds, then report how long we
        // actually held it. This is the E-13 backlog generator.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int ms = 0;
        if (std::sscanf(body.c_str(), "%d", &ms) >= 1 && ms > 0) {
            const auto t0 = std::chrono::steady_clock::now();
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            const auto held = std::chrono::duration_cast<
                std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0).count();
            const std::string resp = "{\"blocked_ms\":" +
                std::to_string(held) + ",\"requested_ms\":" +
                std::to_string(ms) + "}";
            return dup_string_buffer(resp);
        }
        return dup_string_buffer(std::string("{\"error\":\"usage: <ms>\"}"));
    }

    if (id == kRpcTestApiSmoke) {
        // Api-01~Api-17: invoke all pure-function tool APIs and return a
        // JSON summary of their outputs. This exercises the tool-API surface
        // from inside the plugin (the only place these can be called).
        std::string summary = "{";

        // generateUuid (Api-01)
        char* uuid = g_api->generateUuid();
        summary += "\"uuid\":\"" + std::string(uuid ? uuid : "") + "\"";
        if (uuid) g_api->galaxy_free(uuid);

        // getServerTime (Api-02)
        summary += ",\"serverTime\":" +
            std::to_string(g_api->getServerTime());

        // getNextCronTime (Api-03)
        const int64_t cron = g_api->getNextCronTime("0 * * * *", 0);
        summary += ",\"nextCron\":" + std::to_string(cron);

        // base64Encode + base64Decode round-trip (Api-02)
        const std::string orig = "hello";
        char* b64 = g_api->base64Encode(
            reinterpret_cast<const uint8_t*>(orig.data()),
            static_cast<int32_t>(orig.size()));
        GalaxyBuffer decoded = g_api->base64Decode(b64 ? b64 : "");
        summary += ",\"b64\":\"" + std::string(b64 ? b64 : "") + "\"";
        if (decoded.data && decoded.length > 0) {
            summary += ",\"decoded\":\"" + std::string(
                reinterpret_cast<const char*>(decoded.data),
                static_cast<size_t>(decoded.length)) + "\"";
        } else {
            summary += ",\"decoded\":\"\"";
        }
        if (b64) g_api->galaxy_free(b64);
        if (decoded.data) g_api->galaxy_free(decoded.data);

        // sha256Hash (Api-05)
        char* hash = g_api->sha256Hash("test");
        summary += ",\"sha256\":\"" + std::string(hash ? hash : "") + "\"";
        if (hash) g_api->galaxy_free(hash);

        // would_log (Api-06)
        const int wl = g_api->would_log(GALAXY_LOG_DEBUG);
        summary += ",\"wouldLogDebug\":" + std::to_string(wl);

        summary += "}";
        return dup_string_buffer(summary);
    }

    if (id == kRpcTestCreateTimers) {
        // E-06: create N global timers to verify the max_timers limit.
        // Payload: ASCII decimal count (e.g. "10001"). Uses long one-shot
        // global timers (roomId=-1, 300000ms, non-repeating) so they stay
        // alive without firing during the test window. When startTimer
        // returns 0 (limit exceeded) a WARN is logged. Returns a JSON
        // summary: {"requested":N,"created":C,"failed":F,"first_fail_at":X}
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int count = 0;
        std::sscanf(body.c_str(), "%d", &count);
        if (count <= 0) count = 0;
        int created = 0, failed = 0, first_fail_at = -1;
        for (int i = 0; i < count; ++i) {
            const uint64_t tid = g_api->startTimer(-1, 300000, 0);
            if (tid == 0) {
                if (failed == 0) first_fail_at = i + 1;  // 1-based
                ++failed;
            } else {
                ++created;
            }
        }
        if (failed > 0) {
            g_api->log(GALAXY_LOG_WARN,
                       ("[test_plugin] test/create_timers: " +
                        std::to_string(failed) + " of " +
                        std::to_string(count) + " timers rejected " +
                        "(startTimer returned 0, max_timers limit)").c_str());
        }
        const std::string resp =
            "{\"requested\":" + std::to_string(count) +
            ",\"created\":" + std::to_string(created) +
            ",\"failed\":" + std::to_string(failed) +
            ",\"first_fail_at\":" + std::to_string(first_fail_at) + "}";
        return dup_string_buffer(resp);
    }

    if (id == kRpcTestHttp) {
        // H-01~H-11: trigger an httpRequest from inside the plugin.
        // Payload is a JSON string: {"url":"...","method":"GET","body":"...","connectMs":3000,"totalMs":10000}
        // The callback stores the result in g_http_result for later retrieval.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        // Simple JSON parse (no library; fields are optional).
        auto extract = [&body](const std::string& key) -> std::string {
            const size_t k = body.find("\"" + key + "\"");
            if (k == std::string::npos) return "";
            const size_t colon = body.find(':', k);
            if (colon == std::string::npos) return "";
            size_t i = colon + 1;
            while (i < body.size() && (body[i] == ' ' || body[i] == '\t')) ++i;
            if (i >= body.size()) return "";
            if (body[i] == '"') {
                size_t end = body.find('"', i + 1);
                if (end == std::string::npos) return "";
                return body.substr(i + 1, end - i - 1);
            }
            // numeric or unquoted
            size_t end = i;
            while (end < body.size() && body[end] != ',' && body[end] != '}' &&
                   body[end] != ' ' && body[end] != '\t') ++end;
            return body.substr(i, end - i);
        };
        const std::string url = extract("url");
        const std::string method = extract("method");
        const std::string reqBody = extract("body");
        const int32_t connectMs = std::atoi(extract("connectMs").c_str());
        const int32_t totalMs = std::atoi(extract("totalMs").c_str());
        // H-11: optional single custom header (headerName / headerValue).
        // Stored in static storage so the pointers remain valid for the
        // lifetime of the async httpRequest (the callback fires later).
        static std::string g_hdr_name;
        static std::string g_hdr_value;
        static GalaxyHttpHeader g_hdr_arr[1];
        g_hdr_name = extract("headerName");
        g_hdr_value = extract("headerValue");

        // Reset result.
        {
            std::lock_guard<std::mutex> lk(g_http_result.mu);
            g_http_result.ready = false;
            g_http_result.status_code = 0;
            g_http_result.error.clear();
            g_http_result.body.clear();
        }

        GalaxyHttpRequest req{};
        req.url = url.c_str();
        req.method = method.empty() ? "GET" : method.c_str();
        if (!g_hdr_name.empty()) {
            g_hdr_arr[0].name = g_hdr_name.c_str();
            g_hdr_arr[0].value = g_hdr_value.c_str();
            req.headers = g_hdr_arr;
            req.headerCount = 1;
        } else {
            req.headers = nullptr;
            req.headerCount = 0;
        }
        req.body = reinterpret_cast<const uint8_t*>(reqBody.data());
        req.bodyLen = static_cast<int32_t>(reqBody.size());
        req.connectTimeoutMs = connectMs > 0 ? connectMs : 3000;
        req.totalTimeoutMs = totalMs > 0 ? totalMs : 10000;

        g_api->httpRequest(&req, [](const GalaxyHttpResponse* resp, void* /*ud*/) {
            std::lock_guard<std::mutex> lk(g_http_result.mu);
            g_http_result.ready = true;
            g_http_result.status_code = resp->statusCode;
            g_http_result.error = resp->error ? resp->error : "";
            if (resp->body && resp->bodyLen > 0) {
                g_http_result.body.assign(
                    reinterpret_cast<const char*>(resp->body),
                    static_cast<size_t>(resp->bodyLen));
            }
            g_api->log(GALAXY_LOG_INFO,
                       ("http callback: status=" +
                        std::to_string(resp->statusCode) +
                        " error=\"" + g_http_result.error + "\"" +
                        " bodyLen=" + std::to_string(resp->bodyLen)).c_str());
        }, nullptr);

        return dup_string_buffer("{\"status\":\"initiated\"}");
    }

    if (id == kRpcTestHttpResult) {
        // Retrieve the last httpRequest callback result.
        std::lock_guard<std::mutex> lk(g_http_result.mu);
        std::string resp = "{\"ready\":" + std::string(g_http_result.ready ? "true" : "false");
        resp += ",\"statusCode\":" + std::to_string(g_http_result.status_code);
        resp += ",\"error\":\"" + g_http_result.error + "\"";
        resp += ",\"bodyLen\":" + std::to_string(g_http_result.body.size());
        resp += "}";
        return dup_string_buffer(resp);
    }

    if (id == kRpcTestDeadlock) {
        // E-23: toggle the deadlock-test trigger. When set, onGameStart
        // calls markDirty (a "global or room strand" API). The framework
        // should auto-post it back to the global strand, avoiding deadlock.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const int val = (body == "1" || body == "true") ? 1 : 0;
        g_deadlock_trigger.store(val, std::memory_order_relaxed);
        return dup_string_buffer(std::string("{\"deadlock_trigger\":") +
            std::to_string(val) + "}");
    }

    if (id == kRpcTestMarkDirtyOff) {
        // E-23 runtime verification: call markDirty from a worker thread
        // that is NOT the global strand. This exercises the exact same
        // auto-post branch (GalaxyServiceImpl::markDirty else-clause) that
        // a room-strand caller would hit. CreateRoom (0x0020) is not yet
        // routed, so onGameStart cannot be triggered via client messages;
        // this RPC provides a faithful runtime check of the same mechanism.
        //
        // Payload (optional): ASCII playerId. Defaults to ctx->playerId.
        int32_t target_pid = ctx->playerId;
        if (payloadLen > 0) {
            std::string s(reinterpret_cast<const char*>(payload),
                          static_cast<size_t>(payloadLen));
            try { target_pid = static_cast<int32_t>(std::stoi(s)); }
            catch (...) { /* keep ctx->playerId */ }
        }
        g_api->log(GALAXY_LOG_INFO,
                   ("E-23 off-strand markDirty test: spawning worker thread "
                    "to call markDirty(pid=" + std::to_string(target_pid) +
                    ")").c_str());
        std::atomic<int> done{0};
        std::thread worker([target_pid, &done]() {
            g_api->markDirty(target_pid);
            done.store(1, std::memory_order_release);
        });
        worker.join();
        const bool ok = done.load(std::memory_order_acquire) == 1;
        g_api->log(GALAXY_LOG_INFO,
                   ("E-23 off-strand markDirty test: worker returned " +
                    std::string(ok ? "OK (no deadlock)" : "FAIL")).c_str());
        return dup_string_buffer(
            std::string("{\"offstrand_markdirty\":\"") +
            (ok ? "returned_no_deadlock" : "failed") + "\"}");
    }

    if (id == kRpcTestStorage) {
        // §5 storage engine test RPC. Simple pipe-delimited text protocol
        // (avoids JSON array parsing). Fields are split by '|':
        //   write|collection|key|perm|ver|hexvalue   -> "ok" or "fail"
        //   read|collection|owner|key                -> "ok|hexvalue|version" or "fail"
        //   read_batch|collection|owner|k1,k2,k3     -> "ok|count|k1=hex1:ver1,k2=hex2:ver2,..."
        //   list|collection|owner|limit|cursor       -> "ok|count|k1=hex1:ver1:perm1,..."
        //   delete|collection|key                    -> "ok"
        //   delete_batch|collection|k1,k2,k3         -> "ok"
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        return dup_string_buffer(handle_storage_rpc(body));
    }

    if (id == kRpcTestBeforeHook) {
        // B-01/B-02: set the before-hook behavior mode.
        // Payload: "0" (pass), "1" (modify -> "new"), "2" (intercept -> empty).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int mode = 0;
        std::sscanf(body.c_str(), "%d", &mode);
        if (mode < 0 || mode > 2) mode = 0;
        g_before_hook_mode.store(mode, std::memory_order_relaxed);
        return dup_string_buffer(std::string("{\"before_hook_mode\":") +
            std::to_string(mode) + "}");
    }

    if (id == kRpcTestChatHook) {
        // C-10/C-11: set the onChatMessage behavior mode.
        // Payload: "0" (pass), "1" (intercept -> empty), "2" (modify "bad"->"***").
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int mode = 0;
        std::sscanf(body.c_str(), "%d", &mode);
        if (mode < 0 || mode > 2) mode = 0;
        g_chat_hook_mode.store(mode, std::memory_order_relaxed);
        return dup_string_buffer(std::string("{\"chat_hook_mode\":") +
            std::to_string(mode) + "}");
    }

    if (id == kRpcTestBigResponse) {
        // Rpc-03: return a response of the specified size (ASCII decimal).
        // A size > 1MB exercises the framework's response-size cap.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int size = 0;
        std::sscanf(body.c_str(), "%d", &size);
        if (size < 0) size = 0;
        uint8_t* buf = static_cast<uint8_t*>(
            g_api->galaxy_malloc(static_cast<size_t>(size)));
        if (buf && size > 0) {
            std::memset(buf, 'A', static_cast<size_t>(size));
        }
        return GalaxyBuffer{buf, static_cast<int32_t>(size)};
    }

    if (id == kRpcTestDupRpc) {
        // Rpc-05: simple handler for duplicate-registration verification.
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestKickPlayer) {
        // Sdk-08n: kick a player from a room (owner-only, PREPARING phase).
        // Payload: "room_id target_pid reason" (ASCII, space-separated).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0, target_pid = 0, reason = 0;
        std::sscanf(body.c_str(), "%d %d %d", &room_id, &target_pid, &reason);
        g_api->kickPlayerFromRoom(room_id, target_pid, reason);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestDismissRoom) {
        // Sdk-08i: dismiss (destroy) a room.
        // Payload: "room_id" or "room_id reason" (ASCII, space-separated).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0, reason = 0;
        std::sscanf(body.c_str(), "%d %d", &room_id, &reason);
        g_api->dismissRoom(room_id, reason);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestBcastExclude) {
        // Api-09: broadcast to a room excluding one player.
        // Payload: "room_id exclude_pid data_str" (ASCII, space-separated).
        // data_str is everything after the second space (may contain spaces).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0, exclude_pid = 0;
        const int n = std::sscanf(body.c_str(), "%d %d", &room_id, &exclude_pid);
        if (n < 2) return dup_string_buffer("fail|args");
        const size_t pos1 = body.find(' ');
        if (pos1 == std::string::npos) return dup_string_buffer("fail|args");
        const size_t pos2 = body.find(' ', pos1 + 1);
        if (pos2 == std::string::npos) return dup_string_buffer("fail|args");
        const std::string data_str = body.substr(pos2 + 1);
        g_api->broadcastRoomExclude(
            room_id, exclude_pid,
            reinterpret_cast<const uint8_t*>(data_str.data()),
            static_cast<int32_t>(data_str.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestBcastList) {
        // Api-10: broadcast to an explicit list of players in a room.
        // Payload: "room_id pid1,pid2,... data_str" (ASCII, space-separated).
        // data_str is everything after the second space.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        const int n = std::sscanf(body.c_str(), "%d", &room_id);
        if (n < 1) return dup_string_buffer("fail|args");
        const size_t pos1 = body.find(' ');
        if (pos1 == std::string::npos) return dup_string_buffer("fail|args");
        const size_t pos2 = body.find(' ', pos1 + 1);
        if (pos2 == std::string::npos) return dup_string_buffer("fail|args");
        const std::string pid_list_str = body.substr(pos1 + 1, pos2 - pos1 - 1);
        const std::string data_str = body.substr(pos2 + 1);
        // Parse comma-separated player ids.
        std::vector<int32_t> pids;
        {
            size_t start = 0;
            while (start <= pid_list_str.size()) {
                const size_t pos = pid_list_str.find(',', start);
                if (pos == std::string::npos) {
                    pids.push_back(std::atoi(pid_list_str.substr(start).c_str()));
                    break;
                }
                pids.push_back(std::atoi(
                    pid_list_str.substr(start, pos - start).c_str()));
                start = pos + 1;
            }
        }
        g_api->broadcastRoomList(
            room_id, pids.data(),
            static_cast<int32_t>(pids.size()),
            reinterpret_cast<const uint8_t*>(data_str.data()),
            static_cast<int32_t>(data_str.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestIsPlayerInRoom) {
        // Api-12: check whether a player is connected in a room.
        // Payload: "room_id pid" (ASCII, space-separated).
        // Returns "1" or "0".
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0, pid = 0;
        std::sscanf(body.c_str(), "%d %d", &room_id, &pid);
        const int32_t result = g_api->isPlayerConnectedInRoom(room_id, pid);
        return dup_string_buffer(result ? "1" : "0");
    }

    if (id == kRpcTestSetRoomLabel) {
        // Api-13: set a room's label string.
        // Payload: "room_id label" (ASCII, space-separated).
        // label is everything after the first space.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        const size_t pos = body.find(' ');
        const std::string label =
            (pos == std::string::npos) ? "" : body.substr(pos + 1);
        g_api->setRoomLabel(room_id, label.c_str());
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestGetRoomLabel) {
        // Api-13: get a room's label string.
        // Payload: "room_id" (ASCII).
        // Returns the label string (may be empty).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        char* label = g_api->getRoomLabel(room_id);
        const std::string result = label ? label : "";
        if (label) g_api->galaxy_free(label);
        return dup_string_buffer(result);
    }

    if (id == kRpcTestEndGame) {
        // Sdk-08s: end the current game of a room (PLAYING -> PREPARING),
        // firing onGameEnd. Payload: "room_id" (ASCII). No result data is
        // passed (the test only needs the onGameEnd hook + timing log).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        g_api->endGame(room_id, nullptr, 0);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestPlayerInfo) {
        // Api-05: query player info. Payload: "pid" (ASCII).
        // Returns JSON with online/serverTime/ip/roomId.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        std::sscanf(body.c_str(), "%d", &pid);
        const int32_t online = g_api->isPlayerOnline(pid);
        const int64_t server_time = g_api->getServerTime();
        char* ip = g_api->getPlayerIp(pid);
        const int32_t room_id = g_api->getPlayerRoomId(pid);
        std::string result = "{";
        result += "\"online\":" + std::to_string(online);
        result += ",\"serverTime\":" + std::to_string(server_time);
        result += ",\"ip\":\"" + std::string(ip ? ip : "") + "\"";
        result += ",\"roomId\":" + std::to_string(room_id);
        result += "}";
        if (ip) g_api->galaxy_free(ip);
        return dup_string_buffer(result);
    }

    if (id == kRpcTestTimerCancel) {
        // Api-06: create a global timer and a cron job, then cancel both
        // immediately. Returns JSON with timerId/cronId so the test can
        // verify the onTimer/onCronJob hooks never fire for those ids.
        //
        // Sdk-08v/w: if payload is "nocancel", the timer (one-shot, 200ms)
        // and cron job (* * * * *, every minute) are created but NOT
        // cancelled, so onTimer and onCronJob fire and can be verified via
        // HookTimer timing logs.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const bool nocancel = (body == "nocancel");
        const int32_t repeat = nocancel ? 0 : 1;
        const uint64_t timer_id = g_api->startTimer(-1, 200, repeat);
        const uint64_t cron_id = g_api->scheduleCronJob("* * * * *");
        if (!nocancel) {
            if (timer_id) g_api->cancelTimer(timer_id);
            if (cron_id) g_api->cancelCronJob(cron_id);
        }
        std::string result = "{";
        result += "\"timerId\":" + std::to_string(timer_id);
        result += ",\"cronId\":" + std::to_string(cron_id);
        result += "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestLogLevels) {
        // Api-07: call log() at DEBUG/INFO/WARN/ERROR. The test checks the
        // log file for each level's marker string.
        g_api->log(GALAXY_LOG_DEBUG, "[test_plugin] Api-07 DEBUG log marker");
        g_api->log(GALAXY_LOG_INFO,  "[test_plugin] Api-07 INFO log marker");
        g_api->log(GALAXY_LOG_WARN,  "[test_plugin] Api-07 WARN log marker");
        g_api->log(GALAXY_LOG_ERROR, "[test_plugin] Api-07 ERROR log marker");
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestSendMessage) {
        // Api-08: send a message to a specific player.
        // Payload: "target_pid data_str" (ASCII, space-separated).
        // data_str is everything after the first space (raw bytes).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int target_pid = 0;
        std::sscanf(body.c_str(), "%d", &target_pid);
        const size_t pos = body.find(' ');
        const std::string data_str =
            (pos == std::string::npos) ? "" : body.substr(pos + 1);
        g_api->sendMessage(target_pid,
            reinterpret_cast<const uint8_t*>(data_str.data()),
            static_cast<int32_t>(data_str.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestBcastGlobal) {
        // Api-11: broadcast to all connected players.
        // Payload: data_str (raw bytes sent to every online player).
        const std::string data_str(reinterpret_cast<const char*>(payload),
                                   static_cast<size_t>(payloadLen));
        g_api->broadcastGlobal(
            reinterpret_cast<const uint8_t*>(data_str.data()),
            static_cast<int32_t>(data_str.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestEncodeMsg) {
        // Api-14: encode a protobuf message via decode_message +
        // encode_message round-trip. Builds a VersionCheckRequest
        // (msgId=0x0002, registered in MessageFactory at startup) with a
        // known client_version string, decodes to a handle, re-encodes to
        // bytes, returns the hex so the test can verify field preservation.
        // msgId=0x0002 is used because it is one of the three framework
        // messages registered in MessageFactory::register_framework_messages
        // (Heartbeat 0x0001, VersionCheck 0x0002, Logout 0x0004); account
        // messages (0x0010-0x0015) are NOT registered there (they are parsed
        // directly in dispatch_account_message), so decode_message(0x0010)
        // would return NULL.
        const std::string client_version = "api14_version";
        std::string orig_pb;
        // Field 1 (string client_version): tag=0x0a, len, data.
        orig_pb += '\x0a';
        orig_pb += static_cast<char>(client_version.size());
        orig_pb += client_version;
        void* handle = g_api->decode_message(0x0002, "",
            reinterpret_cast<const uint8_t*>(orig_pb.data()),
            static_cast<int32_t>(orig_pb.size()));
        std::string result = "{\"handleNull\":" + std::to_string(handle ? 0 : 1);
        if (handle) {
            GalaxyBuffer outBuf{nullptr, 0};
            const int32_t ok = g_api->encode_message("", handle, &outBuf);
            result += ",\"encodeOk\":" + std::to_string(ok);
            if (outBuf.data && outBuf.length > 0) {
                std::string hex;
                hex.reserve(static_cast<size_t>(outBuf.length) * 2);
                static const char kHex[] = "0123456789abcdef";
                for (int32_t i = 0; i < outBuf.length; ++i) {
                    hex += kHex[(outBuf.data[i] >> 4) & 0xF];
                    hex += kHex[outBuf.data[i] & 0xF];
                }
                result += ",\"encoded\":\"" + hex + "\"";
            }
            if (outBuf.data) g_api->galaxy_free(outBuf.data);
            g_api->destroy_decoded_message(handle);
        }
        result += "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestBatchSave) {
        // Api-15: batch save players' data.
        // Payload: "pid1 pid2 pid3" (ASCII, space-separated).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int32_t pids[3] = {0, 0, 0};
        const int n = std::sscanf(body.c_str(), "%d %d %d",
                                  &pids[0], &pids[1], &pids[2]);
        if (n < 1) return dup_string_buffer("fail|args");
        g_api->batchSavePlayers(pids, n);
        std::string result = "{\"saved\":" + std::to_string(n) + "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestWouldLog) {
        // Api-16: check would_log for all 5 levels.
        std::string result = "{";
        result += "\"debug\":" + std::to_string(g_api->would_log(GALAXY_LOG_DEBUG));
        result += ",\"info\":" + std::to_string(g_api->would_log(GALAXY_LOG_INFO));
        result += ",\"warn\":" + std::to_string(g_api->would_log(GALAXY_LOG_WARN));
        result += ",\"error\":" + std::to_string(g_api->would_log(GALAXY_LOG_ERROR));
        result += ",\"fatal\":" + std::to_string(g_api->would_log(GALAXY_LOG_FATAL));
        result += "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestParseLevel) {
        // Api-17: parse "INFO" and "invalid" level names.
        int32_t info_level = -1;
        const int32_t info_ok = g_api->parse_level("INFO", &info_level);
        int32_t invalid_level = -1;
        const int32_t invalid_ok = g_api->parse_level("invalid", &invalid_level);
        std::string result = "{";
        result += "\"infoOk\":" + std::to_string(info_ok);
        result += ",\"infoLevel\":" + std::to_string(info_level);
        result += ",\"invalidOk\":" + std::to_string(invalid_ok);
        result += ",\"invalidLevel\":" + std::to_string(invalid_level);
        result += "}";
        return dup_string_buffer(result);
    }

    // ---- §2.1 wallet test RPCs (W-01~W-15) ----
    // These expose getWallet / updateWallet / batchUpdateWallet /
    // getWalletLedger — SDK APIs with no client-facing message ID.

    if (id == kRpcTestGetWallet) {
        // W-01: query a player's wallet balance (JSON).
        // Payload (binary, big-endian): [4-byte player_id]
        // Returns: the JSON string from getWallet (e.g. {"gold":100} or {}).
        //          For a new player the result may be "{}" or empty.
        if (payloadLen < 4) {
            return dup_string_buffer("{\"error\":\"bad_payload\"}");
        }
        const int32_t pid = read_be_i32(payload, 0);
        char* json = g_api->getWallet(pid);
        GalaxyBuffer buf = dup_string_buffer(json ? json : "");
        if (json) g_api->galaxy_free(json);
        return buf;
    }

    if (id == kRpcTestUpdateWallet) {
        // W-02~W-05: update a single player's wallet.
        // Payload (binary, big-endian):
        //   [4-byte player_id]
        //   [2-byte currency_len][currency]
        //   [8-byte amount (signed)]
        //   [2-byte mode_len][mode]   mode = "incr"|"decr"|"set"
        // Returns: JSON {"err":N} where N=1 (success) or 0 (failure).
        if (payloadLen < 4) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        size_t off = 0;
        const int32_t pid = read_be_i32(payload, off); off += 4;
        if (off + 2 > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const uint16_t cur_len = read_be_u16(payload, off); off += 2;
        if (off + cur_len + 8 > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const std::string currency(
            reinterpret_cast<const char*>(payload + off), cur_len);
        off += cur_len;
        const int64_t amount = read_be_i64(payload, off); off += 8;
        if (off + 2 > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const uint16_t mode_len = read_be_u16(payload, off); off += 2;
        if (off + mode_len > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const std::string mode(
            reinterpret_cast<const char*>(payload + off), mode_len);
        const int32_t ok = g_api->updateWallet(
            pid, currency.c_str(), amount, mode.c_str());
        const std::string resp = "{\"err\":" + std::to_string(ok) + "}";
        return dup_string_buffer(resp);
    }

    if (id == kRpcTestBatchUpdateWallet) {
        // W-06~W-07: batch update wallets (all-or-nothing).
        // Payload (binary, big-endian):
        //   [4-byte count]
        //   [count × 4-byte player_id]
        //   [2-byte currency_len][currency]
        //   [8-byte amount (signed)]
        //   [2-byte mode_len][mode]
        // Returns: JSON {"err":N} where N=1 (success) or 0 (failure).
        if (payloadLen < 4) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        size_t off = 0;
        const int32_t count = read_be_i32(payload, off); off += 4;
        if (count <= 0 || count > 256) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_count\"}");
        }
        if (off + static_cast<size_t>(count) * 4 + 2 >
            static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        std::vector<int32_t> pids(static_cast<size_t>(count));
        for (int32_t i = 0; i < count; ++i) {
            pids[static_cast<size_t>(i)] = read_be_i32(payload, off);
            off += 4;
        }
        const uint16_t cur_len = read_be_u16(payload, off); off += 2;
        if (off + cur_len + 8 > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const std::string currency(
            reinterpret_cast<const char*>(payload + off), cur_len);
        off += cur_len;
        const int64_t amount = read_be_i64(payload, off); off += 8;
        if (off + 2 > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const uint16_t mode_len = read_be_u16(payload, off); off += 2;
        if (off + mode_len > static_cast<size_t>(payloadLen)) {
            return dup_string_buffer("{\"err\":0,\"error\":\"bad_payload\"}");
        }
        const std::string mode(
            reinterpret_cast<const char*>(payload + off), mode_len);
        const int32_t ok = g_api->batchUpdateWallet(
            pids.data(), count, currency.c_str(), amount, mode.c_str());
        const std::string resp = "{\"err\":" + std::to_string(ok) + "}";
        return dup_string_buffer(resp);
    }

    if (id == kRpcTestGetWalletLedger) {
        // W-13~W-14: query a player's wallet ledger entries.
        // Payload (binary, big-endian):
        //   [4-byte player_id]
        //   [4-byte limit]
        //   [8-byte cursor (0 = start)]
        // Returns: JSON array of ledger entries:
        //   [{"id":N,"playerId":N,"currency":"...","amount":N,
        //     "metadata":"...","timestamp":N}, ...]
        if (payloadLen < 16) {
            return dup_string_buffer("[]");
        }
        const int32_t pid = read_be_i32(payload, 0);
        const int32_t limit = read_be_i32(payload, 4);
        const int64_t cursor = read_be_i64(payload, 8);
        GalaxyBuffer buf = g_api->getWalletLedger(pid, limit, cursor);
        std::string result = "[";
        if (buf.data && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
            const int32_t count = *reinterpret_cast<const int32_t*>(buf.data);
            const GalaxyLedgerEntry* entries =
                reinterpret_cast<const GalaxyLedgerEntry*>(
                    buf.data + sizeof(int32_t));
            for (int32_t i = 0; i < count; ++i) {
                if (i > 0) result += ",";
                result += "{";
                result += "\"id\":" + std::to_string(entries[i].id);
                result += ",\"playerId\":" + std::to_string(entries[i].playerId);
                result += ",\"currency\":\"" +
                    json_escape(entries[i].currency ? entries[i].currency : "") + "\"";
                result += ",\"amount\":" + std::to_string(entries[i].amount);
                result += ",\"metadata\":\"" +
                    json_escape(entries[i].metadata ? entries[i].metadata : "") + "\"";
                result += ",\"timestamp\":" + std::to_string(entries[i].timestamp);
                result += "}";
            }
        }
        result += "]";
        if (buf.data) g_api->galaxy_free(buf.data);
        return dup_string_buffer(result);
    }

    if (id == kRpcTestPurchase) {
        // Sdk-08ag / W-08~W-12: trigger onPurchaseItem via purchaseItem.
        //
        // Two payload modes:
        //  1) Empty payload (backward-compatible with Sdk-08ag): uses defaults
        //     (itemId="test_item", price=100, currency="gold"), auto-sets the
        //     wallet to price+1000, and uses expectedVersion=-1. This mode is
        //     only for hook-timing verification.
        //  2) Binary payload (W-08~W-12): gives full control over the purchase
        //     without auto-setting the wallet. Format (all big-endian):
        //       [4-byte player_id][2-byte item_id_len][item_id]
        //       [8-byte price][2-byte currency_len][currency]
        //       [8-byte expected_version]
        //     Returns JSON: {"err":N,"item":"...","playerId":N}
        int32_t target_pid = playerId;
        std::string itemId = "test_item";
        int64_t price = 100;
        std::string currency = "gold";
        int64_t expected_version = -1;
        bool auto_set_wallet = true;
        if (payloadLen >= 4) {
            // Binary mode.
            auto_set_wallet = false;
            size_t off = 0;
            target_pid = read_be_i32(payload, off); off += 4;
            if (off + 2 > static_cast<size_t>(payloadLen)) {
                return dup_string_buffer("{\"err\":-1,\"error\":\"bad_payload\"}");
            }
            const uint16_t item_len = read_be_u16(payload, off); off += 2;
            if (off + item_len > static_cast<size_t>(payloadLen)) {
                return dup_string_buffer("{\"err\":-1,\"error\":\"bad_payload\"}");
            }
            itemId.assign(reinterpret_cast<const char*>(payload + off), item_len);
            off += item_len;
            if (off + 8 > static_cast<size_t>(payloadLen)) {
                return dup_string_buffer("{\"err\":-1,\"error\":\"bad_payload\"}");
            }
            price = read_be_i64(payload, off); off += 8;
            if (off + 2 > static_cast<size_t>(payloadLen)) {
                return dup_string_buffer("{\"err\":-1,\"error\":\"bad_payload\"}");
            }
            const uint16_t cur_len = read_be_u16(payload, off); off += 2;
            if (off + cur_len > static_cast<size_t>(payloadLen)) {
                return dup_string_buffer("{\"err\":-1,\"error\":\"bad_payload\"}");
            }
            currency.assign(reinterpret_cast<const char*>(payload + off), cur_len);
            off += cur_len;
            if (off + 8 <= static_cast<size_t>(payloadLen)) {
                expected_version = read_be_i64(payload, off);
            }
        }
        if (auto_set_wallet) {
            g_api->updateWallet(target_pid, currency.c_str(), price + 1000, "set");
        }
        const int32_t err = g_api->purchaseItem(
            target_pid, itemId.c_str(), price, currency.c_str(),
            expected_version);
        const std::string resp = "{\"err\":" + std::to_string(err) +
            ",\"item\":\"" + itemId + "\"" +
            ",\"playerId\":" + std::to_string(target_pid) + "}";
        return dup_string_buffer(resp);
    }

    if (id == kRpcTestRoomSignal) {
        // Sdk-08ah: trigger onRoomSignal via the sendRoomSignal API.
        // Payload formats:
        //   "room_id"                      — uses fixed "test_signal_data"
        //   "room_id|<signal_data>"        — uses caller-supplied signal_data
        //     (signal_data may contain arbitrary bytes including non-ASCII;
        //      the '|' separator is the first one, so signal_data may itself
        //      contain '|'. This allows R-19/R-20 to inject oversized and
        //      non-ASCII payloads to test sendRoomSignal's validation.)
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        std::string signal_data = "test_signal_data";
        const size_t pipe = body.find('|');
        if (pipe != std::string::npos) {
            signal_data = body.substr(pipe + 1);
        }
        const int32_t ok = g_api->sendRoomSignal(room_id, signal_data.c_str());
        return dup_string_buffer(ok ? "ok" : "fail");
    }

    if (id == kRpcTestStartGame) {
        // R-36/R-37: owner-initiated game start (section 2.2).
        // Payload: "player_id" (ASCII). Returns err_code as decimal string.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int player_id = 0;
        std::sscanf(body.c_str(), "%d", &player_id);
        const int32_t rc = g_api->startGame(player_id);
        return dup_string_buffer(std::to_string(rc));
    }

    if (id == kRpcTestLockRoom) {
        // R-11: lock a room (prevent new joins). Payload: "room_id" (ASCII).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        g_api->lockRoom(room_id);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestUnlockRoom) {
        // R-12: unlock a room. Payload: "room_id" (ASCII).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        g_api->unlockRoom(room_id);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestSetRoomMeta) {
        // R-16: set room metadata blob. Payload: "room_id|hex_metadata" (ASCII).
        // hex_metadata is a hex string (e.g. "deadbeef"); empty hex = clear.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        const size_t bar = body.find('|');
        std::string hex_meta = (bar == std::string::npos) ? "" : body.substr(bar + 1);
        std::vector<uint8_t> bytes;
        bytes.reserve(hex_meta.size() / 2);
        for (size_t i = 0; i + 1 < hex_meta.size(); i += 2) {
            const int hi = hex_nibble(hex_meta[i]);
            const int lo = hex_nibble(hex_meta[i + 1]);
            if (hi < 0 || lo < 0) return dup_string_buffer("fail|bad_hex");
            bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
        }
        g_api->setRoomMetadata(room_id, bytes.data(),
                               static_cast<int32_t>(bytes.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestGetRoomMeta) {
        // R-16: read room metadata blob. Payload: "room_id" (ASCII).
        // Returns hex string (empty if room absent or metadata empty).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        GalaxyBuffer buf = g_api->getRoomMetadata(room_id);
        std::string hex;
        if (buf.data && buf.length > 0) {
            static const char* kHex = "0123456789abcdef";
            hex.reserve(static_cast<size_t>(buf.length) * 2);
            for (int32_t i = 0; i < buf.length; ++i) {
                const uint8_t b = buf.data[i];
                hex.push_back(kHex[(b >> 4) & 0xF]);
                hex.push_back(kHex[b & 0xF]);
            }
            g_api->galaxy_free(buf.data);
        }
        return dup_string_buffer(hex);
    }

    if (id == kRpcTestGetRoomPlayers) {
        // R-03/R-06/R-07: list seated player ids. Payload: "room_id" (ASCII).
        // Returns comma-separated pid list (empty if room absent).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        GalaxyBuffer buf = g_api->getRoomPlayers(room_id);
        std::string result;
        if (buf.data && buf.length >= 4) {
            // Layout: [int32 count][count int32 pids] (no backing storage).
            const int32_t count = *reinterpret_cast<const int32_t*>(buf.data);
            const int32_t* pids = reinterpret_cast<const int32_t*>(
                buf.data + sizeof(int32_t));
            for (int32_t i = 0; i < count; ++i) {
                if (i > 0) result.push_back(',');
                result += std::to_string(pids[i]);
            }
            g_api->galaxy_free(buf.data);
        }
        return dup_string_buffer(result);
    }

    if (id == kRpcTestGetRoomOwner) {
        // R-07: query room owner. Payload: "room_id" (ASCII).
        // Returns pid as decimal string, or "-1" if room absent.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        const int32_t owner = g_api->getRoomOwner(room_id);
        return dup_string_buffer(std::to_string(owner));
    }

    if (id == kRpcTestGetRoomCount) {
        // R-03/R-06: query room player count. Payload: "room_id" (ASCII).
        // Returns count as decimal string (0 if room absent/empty).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = 0;
        std::sscanf(body.c_str(), "%d", &room_id);
        const int32_t count = g_api->getRoomPlayerCount(room_id);
        return dup_string_buffer(std::to_string(count));
    }

    if (id == kRpcTestRoomBeforeHook) {
        // R-31/R-32/R-33/R-36: set the room before-hook interception mask.
        // Payload: decimal mask string (ASCII). Bits:
        //   1=onBeforeRoomCreate, 2=onBeforePlayerEnterRoom,
        //   4=onBeforePlayerLeaveRoom, 8=onBeforeGameStart.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int mask = 0;
        std::sscanf(body.c_str(), "%d", &mask);
        g_room_before_hook_mask.store(mask, std::memory_order_relaxed);
        return dup_string_buffer(std::string("{\"room_before_hook_mask\":") +
            std::to_string(mask) + "}");
    }

    if (id == kRpcTestChat) {
        // Sdk-08ad: trigger onChatMessage via the sendChannelMessage API.
        // Uses the world channel ("__world__") which players auto-join on
        // login. Payload: optional message string (default "test_chat").
        std::string msg = "test_chat";
        if (payloadLen > 0) {
            msg.assign(reinterpret_cast<const char*>(payload),
                       static_cast<size_t>(payloadLen));
        }
        g_api->sendChannelMessage("__world__", msg.c_str());
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestMatch) {
        // §2.5 match test control. Body formats:
        //   "mode <n>"               -> set g_match_request_mode (0/1/2)
        //   "mode <n> bogus <id>"    -> set mode + bogus id (M-10)
        //   "queue_size"             -> return getMatchQueueSize() captured
        //                                value (M-12). Also refreshes
        //                                g_match_queue_size_last.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        std::istringstream iss(body);
        std::string cmd;
        if (!(iss >> cmd)) {
            return dup_string_buffer("{\"error\":\"empty body\"}");
        }
        if (cmd == "mode") {
            int mode = 0;
            if (!(iss >> mode)) {
                return dup_string_buffer("{\"error\":\"missing mode\"}");
            }
            if (mode < 0 || mode > 2) mode = 0;
            g_match_request_mode.store(mode, std::memory_order_relaxed);
            std::string extra;
            if ((iss >> extra) && extra == "bogus") {
                int bogus = 0;
                if (iss >> bogus) {
                    g_match_bogus_id.store(bogus, std::memory_order_relaxed);
                }
            }
            return dup_string_buffer(
                std::string("{\"mode\":") + std::to_string(mode) +
                ",\"bogus\":" +
                std::to_string(g_match_bogus_id.load(
                    std::memory_order_relaxed)) + "}");
        }
        if (cmd == "queue_size") {
            int sz = g_api->getMatchQueueSize();
            g_match_queue_size_last.store(sz, std::memory_order_relaxed);
            return dup_string_buffer(
                std::string("{\"queue_size\":") + std::to_string(sz) + "}");
        }
        return dup_string_buffer("{\"error\":\"unknown cmd\"}");
    }

    if (id == kRpcTestTournament) {
        // Sdk-08ae: trigger onTournamentEnded by creating a tournament with
        // a 1-second duration. The tournament starts immediately (startTime=0)
        // and the end timer fires after 1 second, calling onTournamentEnded.
        // Returns the tournament id so the test can correlate.
        GalaxyTournamentConfig config{};
        config.name = "sdk08ae_test";
        config.sortOrder = "desc";
        config.startTime = 0;       // immediate start
        config.duration = 1;        // 1 second -> ENDED quickly
        config.maxAttempts = 0;
        config.joinRequired = 0;
        config.maxPlayers = 0;
        config.resetSchedule = "";
        char* tid = g_api->createTournament(&config);
        std::string result = "{\"tid\":\"" + std::string(tid ? tid : "") + "\"}";
        if (tid) g_api->galaxy_free(tid);
        return dup_string_buffer(result);
    }

    if (id == kRpcTestLbReset) {
        // Sdk-08af: trigger onLeaderboardReset via createLeaderboard +
        // clearLeaderboard. The clear fires onLeaderboardReset immediately.
        // Payload: optional leaderboard name (default "sdk08af_test_lb").
        std::string lb_name = "sdk08af_test_lb";
        if (payloadLen > 0) {
            lb_name.assign(reinterpret_cast<const char*>(payload),
                           static_cast<size_t>(payloadLen));
        }
        g_api->createLeaderboard(lb_name.c_str(), 100, "desc", "");
        g_api->clearLeaderboard(lb_name.c_str());
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestLbOp) {
        // §2.3: comprehensive leaderboard SDK API test RPC.
        // Payload: text command "subcmd|arg1|arg2|..." (pipe-delimited).
        // Subcommands:
        //   create|name|maxSize|sortOrder|resetSchedule
        //       sortOrder = "asc"|"desc", resetSchedule may be empty
        //   delete|name
        //   update|name|playerId|score[|metaHex]
        //   incr|name|playerId|delta[|metaHex]
        //   get_score|name|playerId          -> "score" or "none"
        //   get_rank|name|playerId           -> rank (0=not ranked)
        //   get_top|name|count               -> "pid:score,pid:score,..."
        //   get_surrounding|name|playerId|count -> "pid:score,..."
        //   get_page|name|offset|count       -> "pid:score,..."
        //   get_scores_batch|name|pid1,pid2,... -> "score1,score2,..."
        //   get_ranks_batch|name|pid1,pid2,...  -> "rank1,rank2,..."
        //   get_size|name                    -> size (-1=not found)
        //   list                             -> "name1,name2,..."
        //   remove_player|name|playerId
        //   clear|name
        //   save_snapshot
        // metaHex: optional hex-encoded metadata blob (e.g. "414243" = "ABC")
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        // Split on '|' into fields.
        std::vector<std::string> fields;
        {
            size_t start = 0;
            while (true) {
                size_t pos = body.find('|', start);
                if (pos == std::string::npos) {
                    fields.push_back(body.substr(start));
                    break;
                }
                fields.push_back(body.substr(start, pos - start));
                start = pos + 1;
            }
        }
        if (fields.empty()) {
            return dup_string_buffer("fail|bad_format");
        }
        const std::string& subcmd = fields[0];

        // Helper: decode hex string to bytes (empty hex = no metadata).
        auto decode_hex = [](const std::string& hex) -> std::vector<uint8_t> {
            std::vector<uint8_t> out;
            if (hex.empty()) return out;
            for (size_t i = 0; i + 1 < hex.size(); i += 2) {
                int hi = hex_nibble(hex[i]);
                int lo = hex_nibble(hex[i + 1]);
                if (hi < 0 || lo < 0) return out;  // bad hex -> empty
                out.push_back(static_cast<uint8_t>((hi << 4) | lo));
            }
            return out;
        };

        if (subcmd == "create") {
            // create|name|maxSize|sortOrder|resetSchedule
            if (fields.size() < 5) return dup_string_buffer("fail|bad_format");
            int max_size = 0;
            std::sscanf(fields[2].c_str(), "%d", &max_size);
            g_api->createLeaderboard(fields[1].c_str(), max_size,
                                     fields[3].c_str(), fields[4].c_str());
            return dup_string_buffer("ok");
        }
        if (subcmd == "delete") {
            if (fields.size() < 2) return dup_string_buffer("fail|bad_format");
            g_api->deleteLeaderboard(fields[1].c_str());
            return dup_string_buffer("ok");
        }
        if (subcmd == "update") {
            // update|name|playerId|score[|metaHex]
            if (fields.size() < 4) return dup_string_buffer("fail|bad_format");
            int pid = 0;
            std::sscanf(fields[2].c_str(), "%d", &pid);
            long long score = 0;
            std::sscanf(fields[3].c_str(), "%lld", &score);
            std::vector<uint8_t> meta;
            if (fields.size() >= 5) meta = decode_hex(fields[4]);
            g_api->updateScore(fields[1].c_str(), pid, score,
                               meta.empty() ? nullptr : meta.data(),
                               static_cast<int32_t>(meta.size()));
            return dup_string_buffer("ok");
        }
        if (subcmd == "incr") {
            // incr|name|playerId|delta[|metaHex]
            if (fields.size() < 4) return dup_string_buffer("fail|bad_format");
            int pid = 0;
            std::sscanf(fields[2].c_str(), "%d", &pid);
            long long delta = 0;
            std::sscanf(fields[3].c_str(), "%lld", &delta);
            std::vector<uint8_t> meta;
            if (fields.size() >= 5) meta = decode_hex(fields[4]);
            g_api->incrementScore(fields[1].c_str(), pid, delta,
                                  meta.empty() ? nullptr : meta.data(),
                                  static_cast<int32_t>(meta.size()));
            return dup_string_buffer("ok");
        }
        if (subcmd == "get_score") {
            if (fields.size() < 3) return dup_string_buffer("none");
            int pid = 0;
            std::sscanf(fields[2].c_str(), "%d", &pid);
            int64_t score = 0;
            int32_t found = g_api->getScore(fields[1].c_str(), pid, &score);
            if (!found) return dup_string_buffer("none");
            return dup_string_buffer(std::to_string(score));
        }
        if (subcmd == "get_rank") {
            if (fields.size() < 3) return dup_string_buffer("0");
            int pid = 0;
            std::sscanf(fields[2].c_str(), "%d", &pid);
            int32_t rank = g_api->getRank(fields[1].c_str(), pid);
            // SDK returns 0-based rank; convert to 1-based (0 = not ranked).
            // Actually SDK doc says "0-based, or -1 if not ranked". But
            // design spec says "1-based, 0 = not ranked". Let's check: the
            // engine getRank returns 1-based (0 = not on board). The SDK
            // wrapper may adjust. We return the raw value.
            return dup_string_buffer(std::to_string(rank));
        }
        if (subcmd == "get_top") {
            // get_top|name|count -> "pid:score,pid:score,..."
            // Framework convention: empty response = no response (section 6.2).
            // Return " " for empty results so the client always gets a frame.
            if (fields.size() < 3) return dup_string_buffer("fail|bad_format");
            int count = 0;
            std::sscanf(fields[2].c_str(), "%d", &count);
            GalaxyBuffer buf = g_api->getTopPlayers(fields[1].c_str(), count);
            std::string result;
            int pair_count = buf.length / 12;
            for (int i = 0; i < pair_count; ++i) {
                // GalaxyBuffer uses native endianness (cpp_host writes via
                // std::memcpy of native int32_t/int64_t).
                int32_t pid;
                int64_t score;
                std::memcpy(&pid, buf.data + i * 12, sizeof(int32_t));
                std::memcpy(&score, buf.data + i * 12 + 4, sizeof(int64_t));
                if (i > 0) result += ",";
                result += std::to_string(pid) + ":" + std::to_string(score);
            }
            if (buf.data) g_api->galaxy_free(buf.data);
            return dup_string_buffer(result.empty() ? " " : result);
        }
        if (subcmd == "get_surrounding") {
            // get_surrounding|name|playerId|count
            if (fields.size() < 4) return dup_string_buffer("fail|bad_format");
            int pid = 0, count = 0;
            std::sscanf(fields[2].c_str(), "%d", &pid);
            std::sscanf(fields[3].c_str(), "%d", &count);
            GalaxyBuffer buf = g_api->getSurroundingPlayers(
                fields[1].c_str(), pid, count);
            std::string result;
            int pair_count = buf.length / 12;
            for (int i = 0; i < pair_count; ++i) {
                int32_t p;
                int64_t score;
                std::memcpy(&p, buf.data + i * 12, sizeof(int32_t));
                std::memcpy(&score, buf.data + i * 12 + 4, sizeof(int64_t));
                if (i > 0) result += ",";
                result += std::to_string(p) + ":" + std::to_string(score);
            }
            if (buf.data) g_api->galaxy_free(buf.data);
            return dup_string_buffer(result.empty() ? " " : result);
        }
        if (subcmd == "get_page") {
            // get_page|name|offset|count
            if (fields.size() < 4) return dup_string_buffer("fail|bad_format");
            int offset = 0, count = 0;
            std::sscanf(fields[2].c_str(), "%d", &offset);
            std::sscanf(fields[3].c_str(), "%d", &count);
            GalaxyBuffer buf = g_api->getLeaderboardPage(
                fields[1].c_str(), offset, count);
            std::string result;
            int pair_count = buf.length / 12;
            for (int i = 0; i < pair_count; ++i) {
                int32_t p;
                int64_t score;
                std::memcpy(&p, buf.data + i * 12, sizeof(int32_t));
                std::memcpy(&score, buf.data + i * 12 + 4, sizeof(int64_t));
                if (i > 0) result += ",";
                result += std::to_string(p) + ":" + std::to_string(score);
            }
            if (buf.data) g_api->galaxy_free(buf.data);
            return dup_string_buffer(result.empty() ? " " : result);
        }
        if (subcmd == "get_scores_batch") {
            // get_scores_batch|name|pid1,pid2,...
            if (fields.size() < 3) return dup_string_buffer("fail|bad_format");
            // Parse comma-separated player IDs.
            std::vector<int32_t> pids;
            {
                size_t start = 0;
                while (start <= fields[2].size()) {
                    size_t pos = fields[2].find(',', start);
                    std::string token = (pos == std::string::npos)
                        ? fields[2].substr(start)
                        : fields[2].substr(start, pos - start);
                    int pid = 0;
                    std::sscanf(token.c_str(), "%d", &pid);
                    pids.push_back(pid);
                    if (pos == std::string::npos) break;
                    start = pos + 1;
                }
            }
            GalaxyBuffer buf = g_api->getScoresBatch(
                fields[1].c_str(), pids.data(),
                static_cast<int32_t>(pids.size()));
            std::string result;
            int n = buf.length / 8;
            for (int i = 0; i < n; ++i) {
                int64_t score;
                std::memcpy(&score, buf.data + i * 8, sizeof(int64_t));
                if (i > 0) result += ",";
                result += std::to_string(score);
            }
            if (buf.data) g_api->galaxy_free(buf.data);
            return dup_string_buffer(result.empty() ? " " : result);
        }
        if (subcmd == "get_ranks_batch") {
            // get_ranks_batch|name|pid1,pid2,...
            if (fields.size() < 3) return dup_string_buffer("fail|bad_format");
            std::vector<int32_t> pids;
            {
                size_t start = 0;
                while (start <= fields[2].size()) {
                    size_t pos = fields[2].find(',', start);
                    std::string token = (pos == std::string::npos)
                        ? fields[2].substr(start)
                        : fields[2].substr(start, pos - start);
                    int pid = 0;
                    std::sscanf(token.c_str(), "%d", &pid);
                    pids.push_back(pid);
                    if (pos == std::string::npos) break;
                    start = pos + 1;
                }
            }
            GalaxyBuffer buf = g_api->getRanksBatch(
                fields[1].c_str(), pids.data(),
                static_cast<int32_t>(pids.size()));
            std::string result;
            int n = buf.length / 4;
            for (int i = 0; i < n; ++i) {
                int32_t rank;
                std::memcpy(&rank, buf.data + i * 4, sizeof(int32_t));
                if (i > 0) result += ",";
                result += std::to_string(rank);
            }
            if (buf.data) g_api->galaxy_free(buf.data);
            return dup_string_buffer(result.empty() ? " " : result);
        }
        if (subcmd == "get_size") {
            if (fields.size() < 2) return dup_string_buffer("-1");
            int32_t sz = g_api->getLeaderboardSize(fields[1].c_str());
            return dup_string_buffer(std::to_string(sz));
        }
        if (subcmd == "list") {
            GalaxyBuffer buf = g_api->listLeaderboards();
            std::string result;
            // listLeaderboards returns concatenated null-terminated strings.
            const char* p = reinterpret_cast<const char*>(buf.data);
            bool first = true;
            for (int32_t i = 0; i < buf.length; ) {
                std::string name(p + i);
                if (!name.empty()) {
                    if (!first) result += ",";
                    result += name;
                    first = false;
                }
                i += static_cast<int32_t>(name.size()) + 1;  // skip null
            }
            if (buf.data) g_api->galaxy_free(buf.data);
            return dup_string_buffer(result.empty() ? " " : result);
        }
        if (subcmd == "remove_player") {
            if (fields.size() < 3) return dup_string_buffer("fail|bad_format");
            int pid = 0;
            std::sscanf(fields[2].c_str(), "%d", &pid);
            g_api->removePlayerFromLeaderboard(fields[1].c_str(), pid);
            return dup_string_buffer("ok");
        }
        if (subcmd == "clear") {
            if (fields.size() < 2) return dup_string_buffer("fail|bad_format");
            g_api->clearLeaderboard(fields[1].c_str());
            return dup_string_buffer("ok");
        }
        if (subcmd == "save_snapshot") {
            g_api->saveLeaderboardSnapshot();
            return dup_string_buffer("ok");
        }
        return dup_string_buffer("fail|unknown_subcmd:" + subcmd);
    }

    // ---- Account-system test RPCs (A-12 ~ A-27) ----
    // These expose IGalaxyService SDK APIs that have no client message ID,
    // enabling black-box tests of changePassword / updateProfile /
    // getPlayerProfile / exportAccount / deleteAccount / getActiveSessions /
    // revokeSession. Pipe-delimited text payloads (consistent with
    // kRpcTestStorage) avoid JSON parsing in C.

    if (id == kRpcTestChangePassword) {
        // A-12: change password via g_api->changePassword.
        // Payload: "pid|old_pw|new_pw". Returns the error code as a string.
        // On success (0) the caller's connection is disconnected by
        // changePassword, so this response may not be delivered; the test
        // should use try_recv and wait_for_disconnect.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const size_t p1 = body.find('|');
        const size_t p2 = (p1 == std::string::npos) ? std::string::npos
                                                    : body.find('|', p1 + 1);
        if (p1 == std::string::npos || p2 == std::string::npos) {
            return dup_string_buffer("fail|bad_format");
        }
        int pid = 0;
        std::sscanf(body.substr(0, p1).c_str(), "%d", &pid);
        const std::string old_pw = body.substr(p1 + 1, p2 - p1 - 1);
        const std::string new_pw = body.substr(p2 + 1);
        const int32_t err = g_api->changePassword(
            pid, old_pw.c_str(), new_pw.c_str());
        return dup_string_buffer(std::to_string(err));
    }

    if (id == kRpcTestUpdateProfile) {
        // A-13~A-16: update profile via g_api->updateProfile (returns void),
        // then getPlayerProfile so the test can observe whether the update
        // took effect (validation failure -> profile unchanged).
        // Payload: "pid|display_name|avatar_url|language|metadata"
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        std::vector<std::string> parts;
        size_t start = 0;
        for (size_t i = 0; i <= body.size(); ++i) {
            if (i == body.size() || body[i] == '|') {
                parts.push_back(body.substr(start, i - start));
                start = i + 1;
                if (parts.size() == 5) break;
            }
        }
        if (parts.size() < 5) {
            return dup_string_buffer("fail|bad_format");
        }
        int pid = 0;
        std::sscanf(parts[0].c_str(), "%d", &pid);
        g_api->updateProfile(pid, parts[1].c_str(), parts[2].c_str(),
                             parts[3].c_str(), parts[4].c_str());
        // Return the resulting profile so the test can diff against the
        // attempted values to detect validation rejection (1099).
        GalaxyPlayerProfile prof = g_api->getPlayerProfile(pid);
        std::string result = "{";
        result += "\"displayName\":\"" + std::string(prof.displayName ? prof.displayName : "") + "\"";
        result += ",\"avatarUrl\":\"" + std::string(prof.avatarUrl ? prof.avatarUrl : "") + "\"";
        result += ",\"language\":\"" + std::string(prof.language ? prof.language : "") + "\"";
        result += ",\"metadata\":\"" + std::string(prof.metadata ? prof.metadata : "") + "\"";
        result += "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestGetPlayerProfile) {
        // A-13: query a player's profile via g_api->getPlayerProfile.
        // Payload: "pid" (ASCII). Returns JSON of the profile fields.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        std::sscanf(body.c_str(), "%d", &pid);
        GalaxyPlayerProfile prof = g_api->getPlayerProfile(pid);
        std::string result = "{";
        result += "\"playerId\":" + std::to_string(prof.playerId);
        result += ",\"displayName\":\"" + std::string(prof.displayName ? prof.displayName : "") + "\"";
        result += ",\"avatarUrl\":\"" + std::string(prof.avatarUrl ? prof.avatarUrl : "") + "\"";
        result += ",\"language\":\"" + std::string(prof.language ? prof.language : "") + "\"";
        result += ",\"metadata\":\"" + std::string(prof.metadata ? prof.metadata : "") + "\"";
        result += "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestExportAccount) {
        // A-21: export account data via g_api->exportAccount.
        // Payload: "pid" (ASCII). Returns the GDPR JSON export.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        std::sscanf(body.c_str(), "%d", &pid);
        char* json = g_api->exportAccount(pid);
        GalaxyBuffer buf = dup_string_buffer(json ? json : "");
        if (json) g_api->galaxy_free(json);
        return buf;
    }

    if (id == kRpcTestDeleteAccount) {
        // A-22: delete account via g_api->deleteAccount.
        // Payload: "pid" (ASCII). Returns "ok". On success the player's
        // connections are disconnected, so this response may not be delivered.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        std::sscanf(body.c_str(), "%d", &pid);
        g_api->deleteAccount(pid);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestGetActiveSessions) {
        // A-26: query active sessions via g_api->getActiveSessions.
        // Payload: "pid" (ASCII). Returns a JSON array of session objects.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        std::sscanf(body.c_str(), "%d", &pid);
        GalaxyBuffer buf = g_api->getActiveSessions(pid);
        std::string result = "[";
        if (buf.data && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
            const int32_t count = *reinterpret_cast<const int32_t*>(buf.data);
            const GalaxySessionInfo* sessions =
                reinterpret_cast<const GalaxySessionInfo*>(
                    buf.data + sizeof(int32_t));
            for (int32_t i = 0; i < count; ++i) {
                if (i > 0) result += ",";
                result += "{";
                result += "\"tokenHash\":\"" + std::string(sessions[i].tokenHash ? sessions[i].tokenHash : "") + "\"";
                result += ",\"createdAt\":" + std::to_string(sessions[i].createdAt);
                result += ",\"lastActiveAt\":" + std::to_string(sessions[i].lastActiveAt);
                result += ",\"clientIp\":\"" + std::string(sessions[i].clientIp ? sessions[i].clientIp : "") + "\"";
                result += "}";
            }
        }
        result += "]";
        if (buf.data) g_api->galaxy_free(buf.data);
        return dup_string_buffer(result);
    }

    if (id == kRpcTestRevokeSession) {
        // A-27: revoke a session via g_api->revokeSession.
        // Payload: "pid|token_hash". Returns "ok" or "fail".
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const size_t p1 = body.find('|');
        if (p1 == std::string::npos) {
            return dup_string_buffer("fail|bad_format");
        }
        int pid = 0;
        std::sscanf(body.substr(0, p1).c_str(), "%d", &pid);
        const std::string token_hash = body.substr(p1 + 1);
        const int32_t ok = g_api->revokeSession(pid, token_hash.c_str());
        return dup_string_buffer(ok ? "ok" : "fail");
    }

    // ---- §2.7 notification RPCs (N-01~N-10) ----

    if (id == kRpcTestSendNotif) {
        // N-01/N-02/N-09/N-10: send a notification to a single player.
        // Payload: "pid code persistent|content"
        //   pid: target player id
        //   code: notification code (1000+ for game logic)
        //   persistent: 0=realtime only, 1=persist to DB
        //   content: JSON string (everything after '|')
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0, code = 0, persistent = 0;
        const size_t bar = body.find('|');
        const std::string header = (bar == std::string::npos) ? body : body.substr(0, bar);
        std::sscanf(header.c_str(), "%d %d %d", &pid, &code, &persistent);
        const std::string content = (bar == std::string::npos) ? "" : body.substr(bar + 1);
        g_api->sendNotification(pid, code, content.c_str(), persistent);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestSendNotifBatch) {
        // N-06: batch send notification to multiple players.
        // Payload: "pid1,pid2,... code persistent|content"
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const size_t bar = body.find('|');
        const std::string header = (bar == std::string::npos) ? body : body.substr(0, bar);
        const std::string content = (bar == std::string::npos) ? "" : body.substr(bar + 1);
        // Parse: "pid1,pid2,... code persistent"
        const size_t sp1 = header.find(' ');
        if (sp1 == std::string::npos) return dup_string_buffer("fail|args");
        const std::string pid_list_str = header.substr(0, sp1);
        int code = 0, persistent = 0;
        std::sscanf(header.substr(sp1 + 1).c_str(), "%d %d", &code, &persistent);
        // Parse comma-separated player ids.
        std::vector<int32_t> pids;
        {
            size_t start = 0;
            while (start <= pid_list_str.size()) {
                const size_t pos = pid_list_str.find(',', start);
                if (pos == std::string::npos) {
                    pids.push_back(std::atoi(pid_list_str.substr(start).c_str()));
                    break;
                }
                pids.push_back(std::atoi(
                    pid_list_str.substr(start, pos - start).c_str()));
                start = pos + 1;
            }
        }
        g_api->sendNotificationBatch(pids.data(), static_cast<int32_t>(pids.size()),
                                     code, content.c_str(), persistent);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestGetNotifs) {
        // N-03/N-04/N-05/N-10: get notifications for a player.
        // Payload: "pid cursor limit" (ASCII, space-separated)
        // Returns: JSON array of notifications:
        //   [{"id":N,"code":N,"content":"...","senderId":N,
        //     "createdAt":N,"read":N}, ...]
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        long long cursor = 0;  // int64
        int limit = 10;
        std::sscanf(body.c_str(), "%d %lld %d", &pid, &cursor, &limit);
        GalaxyBuffer buf = g_api->getNotifications(pid, cursor, limit);
        std::string result = "[";
        if (buf.data && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
            const int32_t count = *reinterpret_cast<const int32_t*>(buf.data);
            const GalaxyNotification* entries =
                reinterpret_cast<const GalaxyNotification*>(
                    buf.data + sizeof(int32_t));
            for (int32_t i = 0; i < count; ++i) {
                if (i > 0) result += ",";
                result += "{";
                result += "\"id\":" + std::to_string(entries[i].id);
                result += ",\"code\":" + std::to_string(entries[i].code);
                result += ",\"content\":\"" +
                    json_escape(entries[i].content ? entries[i].content : "") + "\"";
                result += ",\"senderId\":" + std::to_string(entries[i].senderId);
                result += ",\"createdAt\":" + std::to_string(entries[i].createdAt);
                result += ",\"read\":" + std::to_string(entries[i].readFlag);
                result += "}";
            }
        }
        result += "]";
        if (buf.data) g_api->galaxy_free(buf.data);
        return dup_string_buffer(result);
    }

    if (id == kRpcTestMarkRead) {
        // N-05: mark notifications as read.
        // Payload: "pid id1,id2,..." (ASCII)
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const size_t sp = body.find(' ');
        if (sp == std::string::npos) return dup_string_buffer("fail|args");
        int pid = 0;
        std::sscanf(body.substr(0, sp).c_str(), "%d", &pid);
        const std::string ids_str = body.substr(sp + 1);
        // Parse comma-separated notification ids.
        std::vector<int64_t> ids;
        {
            size_t start = 0;
            while (start <= ids_str.size()) {
                const size_t pos = ids_str.find(',', start);
                if (pos == std::string::npos) {
                    ids.push_back(std::atoll(ids_str.substr(start).c_str()));
                    break;
                }
                ids.push_back(std::atoll(
                    ids_str.substr(start, pos - start).c_str()));
                start = pos + 1;
            }
        }
        g_api->markNotificationsRead(pid, ids.data(),
                                      static_cast<int32_t>(ids.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestStartTimerCustom) {
        // Problem 3: start a timer with a 64-bit millisecond delay.
        // Payload: "room_id ms repeat" (all ASCII integers).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int room_id = -1, repeat = 0;
        long long ms = 0;
        std::sscanf(body.c_str(), "%d %lld %d", &room_id, &ms, &repeat);
        const uint64_t tid = g_api->startTimer(room_id, ms, repeat ? 1 : 0);
        return dup_string_buffer(std::to_string(tid));
    }

    if (id == kRpcTestScheduleCronCustom) {
        // Problem 3: schedule a cron job from a cron expression supplied by
        // the payload. Returns the job id (0 = rejected).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const uint64_t jid = g_api->scheduleCronJob(body.c_str());
        return dup_string_buffer(std::to_string(jid));
    }

    if (id == kRpcTestMatchCancelHook) {
        // Problem 7: arm onMatchCanceled to call cancelMatch(target) once.
        // Payload: "target_pid" (0 = disarm).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int target = 0;
        std::sscanf(body.c_str(), "%d", &target);
        g_match_cancel_target.store(target, std::memory_order_relaxed);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestExpandCancelHook) {
        // Problem 7: arm onMatchCriteriaExpand to cancel the hook's player
        // once (mutating the match pool while the expand tick runs).
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int enabled = 0;
        std::sscanf(body.c_str(), "%d", &enabled);
        g_expand_cancel_enabled.store(enabled ? 1 : 0, std::memory_order_relaxed);
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestNotifOnTimer) {
        // Problem 18: schedule a global one-shot timer whose onTimer hook
        // calls sendNotification. The hook runs in a system context, so the
        // persisted sender_id must be -1 (kSystemSender).
        // Payload: "pid code|content"
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const size_t bar = body.find('|');
        const std::string header = (bar == std::string::npos) ? body : body.substr(0, bar);
        const std::string content = (bar == std::string::npos) ? "" : body.substr(bar + 1);
        int pid = 0, code = 0;
        std::sscanf(header.c_str(), "%d %d", &pid, &code);
        g_pending_timer_notif.active = true;
        g_pending_timer_notif.pid = pid;
        g_pending_timer_notif.code = code;
        g_pending_timer_notif.content = content;
        const uint64_t tid = g_api->startTimer(-1, 100, 0);
        if (tid == 0) {
            g_pending_timer_notif.active = false;
            return dup_string_buffer("fail|timer");
        }
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestStorageOnTimer) {
        // Problem 15: attempt writeStorageObject from a global timer hook
        // (system context, currentCallerPlayerId()==0 -> must be rejected).
        // Payload: "collection|key|hexvalue"
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        const size_t b1 = body.find('|');
        const size_t b2 = (b1 == std::string::npos) ? std::string::npos
                                                     : body.find('|', b1 + 1);
        if (b1 == std::string::npos || b2 == std::string::npos) {
            return dup_string_buffer("fail|args");
        }
        g_pending_timer_storage.collection = body.substr(0, b1);
        g_pending_timer_storage.key = body.substr(b1 + 1, b2 - b1 - 1);
        g_pending_timer_storage.value.clear();
        const std::string hex = body.substr(b2 + 1);
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            int hi = hex_nibble(hex[i]);
            int lo = hex_nibble(hex[i + 1]);
            if (hi < 0 || lo < 0) break;
            g_pending_timer_storage.value.push_back(
                static_cast<uint8_t>((hi << 4) | lo));
        }
        g_pending_timer_storage.active = true;
        const uint64_t tid = g_api->startTimer(-1, 100, 0);
        if (tid == 0) {
            g_pending_timer_storage.active = false;
            return dup_string_buffer("fail|timer");
        }
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestDeleteNotifs) {
        // N-07: delete notifications with id < before_time (exclusive id cursor;
        // <= 0 deletes all of the player's notifications).
        // Payload: "pid before_time" (ASCII, before_time is an int64 id cursor)
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int pid = 0;
        long long before_time = 0;  // int64
        std::sscanf(body.c_str(), "%d %lld", &pid, &before_time);
        g_api->deleteNotifications(pid, before_time);
        return dup_string_buffer("ok");
    }

    // ---- §2.8 tournament test RPCs (T-01~T-13) ----
    // These wrap the SDK tournament APIs (void join/submit, returning tid/info
    // for create/info/list). join/submit rejection codes are logged by
    // GalaxyServiceImpl; tests grep the log for "err=6xxx".

    if (id == kRpcTestTourCreate) {
        // Payload: "name|sortOrder|startTime|duration|maxAttempts|joinRequired|
        //           maxPlayers|resetSchedule" (pipe-delimited, ASCII).
        // Returns JSON: {"tid":"<uuid>","status":N} or {"tid":"","status":-1}.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        std::vector<std::string> f;
        {
            size_t start = 0;
            while (true) {
                size_t pos = body.find('|', start);
                if (pos == std::string::npos) {
                    f.push_back(body.substr(start));
                    break;
                }
                f.push_back(body.substr(start, pos - start));
                start = pos + 1;
            }
        }
        while (f.size() < 8) f.push_back("");
        GalaxyTournamentConfig config{};
        config.name = f[0].c_str();
        config.sortOrder = f[1].empty() ? "desc" : f[1].c_str();
        config.startTime = f[2].empty() ? 0 : std::strtoll(f[2].c_str(), nullptr, 10);
        config.duration = f[3].empty() ? 0 : static_cast<int32_t>(std::strtol(f[3].c_str(), nullptr, 10));
        config.maxAttempts = f[4].empty() ? 0 : static_cast<int32_t>(std::strtol(f[4].c_str(), nullptr, 10));
        config.joinRequired = f[5].empty() ? 0 : static_cast<int32_t>(std::strtol(f[5].c_str(), nullptr, 10));
        config.maxPlayers = f[6].empty() ? 0 : static_cast<int32_t>(std::strtol(f[6].c_str(), nullptr, 10));
        config.resetSchedule = f[7].c_str();
        char* tid = g_api->createTournament(&config);
        std::string tid_s(tid ? tid : "");
        if (tid) g_api->galaxy_free(tid);
        if (tid_s.empty()) {
            return dup_string_buffer("{\"tid\":\"\",\"status\":-1}");
        }
        // Query status immediately to tell ACTIVE vs SCHEDULED.
        GalaxyTournamentInfo info = g_api->getTournamentInfo(tid_s.c_str());
        std::string result = "{\"tid\":\"" + json_escape(tid_s) +
            "\",\"status\":" + std::to_string(info.status) + "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestTourJoin) {
        // Payload: "tid" (ASCII). Uses currentCallerPlayerId (the logged-in
        // player on this socket). Error codes logged by GalaxyServiceImpl.
        const std::string tid(reinterpret_cast<const char*>(payload),
                              static_cast<size_t>(payloadLen));
        g_api->joinTournament(tid.c_str());
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestTourSubmit) {
        // Payload: "tid|playerId|score|metadata" (pipe-delimited, ASCII).
        // metadata may be empty. Error codes logged by GalaxyServiceImpl.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        std::vector<std::string> f;
        {
            size_t start = 0;
            while (true) {
                size_t pos = body.find('|', start);
                if (pos == std::string::npos) {
                    f.push_back(body.substr(start));
                    break;
                }
                f.push_back(body.substr(start, pos - start));
                start = pos + 1;
            }
        }
        while (f.size() < 4) f.push_back("");
        const std::string& tid = f[0];
        int32_t pid = static_cast<int32_t>(std::strtol(f[1].c_str(), nullptr, 10));
        int64_t score = std::strtoll(f[2].c_str(), nullptr, 10);
        const std::string& meta = f[3];
        g_api->submitTournamentScore(tid.c_str(), pid, score,
            reinterpret_cast<const uint8_t*>(meta.data()),
            static_cast<int32_t>(meta.size()));
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestTourCancel) {
        // Payload: "tid" (ASCII).
        const std::string tid(reinterpret_cast<const char*>(payload),
                              static_cast<size_t>(payloadLen));
        g_api->cancelTournament(tid.c_str());
        return dup_string_buffer("ok");
    }

    if (id == kRpcTestTourInfo) {
        // Payload: "tid" (ASCII).
        // Returns JSON: {"tid":"...","name":"...","status":N,"sortOrder":"...",
        //  "startTime":N,"duration":N,"maxAttempts":N,"joinRequired":N,
        //  "maxPlayers":N,"currentPlayers":N} or {"tid":""} if not found.
        const std::string tid(reinterpret_cast<const char*>(payload),
                              static_cast<size_t>(payloadLen));
        GalaxyTournamentInfo info = g_api->getTournamentInfo(tid.c_str());
        std::string result = "{";
        result += "\"tid\":\"" + json_escape(info.tournamentId ? info.tournamentId : "") + "\"";
        if (!info.tournamentId || info.tournamentId[0] == '\0') {
            result += "}";
            return dup_string_buffer(result);
        }
        result += ",\"name\":\"" + json_escape(info.name ? info.name : "") + "\"";
        result += ",\"status\":" + std::to_string(info.status);
        result += ",\"sortOrder\":\"" + json_escape(info.sortOrder ? info.sortOrder : "") + "\"";
        result += ",\"startTime\":" + std::to_string(info.startTime);
        result += ",\"duration\":" + std::to_string(info.duration);
        result += ",\"maxAttempts\":" + std::to_string(info.maxAttempts);
        result += ",\"joinRequired\":" + std::to_string(info.joinRequired);
        result += ",\"maxPlayers\":" + std::to_string(info.maxPlayers);
        result += ",\"currentPlayers\":" + std::to_string(info.currentPlayers);
        result += "}";
        return dup_string_buffer(result);
    }

    if (id == kRpcTestTourList) {
        // Payload: "status" (ASCII, -1 for all).
        // Returns JSON array of tournament info objects.
        const std::string body(reinterpret_cast<const char*>(payload),
                               static_cast<size_t>(payloadLen));
        int32_t status = body.empty() ? -1 : static_cast<int32_t>(std::strtol(body.c_str(), nullptr, 10));
        GalaxyBuffer buf = g_api->getTournamentList(status);
        std::string result = "[";
        if (buf.data && buf.length >= static_cast<int32_t>(sizeof(int32_t))) {
            const int32_t count = *reinterpret_cast<const int32_t*>(buf.data);
            const GalaxyTournamentInfo* entries =
                reinterpret_cast<const GalaxyTournamentInfo*>(
                    buf.data + sizeof(int32_t));
            for (int32_t i = 0; i < count; ++i) {
                if (i > 0) result += ",";
                const GalaxyTournamentInfo& g = entries[i];
                result += "{";
                result += "\"tid\":\"" + json_escape(g.tournamentId ? g.tournamentId : "") + "\"";
                result += ",\"name\":\"" + json_escape(g.name ? g.name : "") + "\"";
                result += ",\"status\":" + std::to_string(g.status);
                result += ",\"sortOrder\":\"" + json_escape(g.sortOrder ? g.sortOrder : "") + "\"";
                result += ",\"startTime\":" + std::to_string(g.startTime);
                result += ",\"duration\":" + std::to_string(g.duration);
                result += ",\"maxAttempts\":" + std::to_string(g.maxAttempts);
                result += ",\"joinRequired\":" + std::to_string(g.joinRequired);
                result += ",\"maxPlayers\":" + std::to_string(g.maxPlayers);
                result += ",\"currentPlayers\":" + std::to_string(g.currentPlayers);
                result += "}";
            }
        }
        result += "]";
        if (buf.data) g_api->galaxy_free(buf.data);
        return dup_string_buffer(result);
    }

    // Unknown RPC: no response.
    return GalaxyBuffer{nullptr, 0};
}

}  // namespace

// ---------------------------------------------------------------------------
// Plugin entry points (section 6.4).
// ---------------------------------------------------------------------------

extern "C" {

GALAXY_PLUGIN_EXPORT GALAXY_CDECL const GalaxyHooks* galaxy_plugin_init(
    const GalaxyAPI* api, int32_t abiVersionMajor, int32_t abiVersionMinor) {
    g_api = api;
    g_api->log(GALAXY_LOG_INFO,
               ("test plugin init (abi " + std::to_string(abiVersionMajor) +
                "." + std::to_string(abiVersionMinor) + ")").c_str());

    // Register the echo business message handler (section 6.3).
    api->register_handler(kMsgEcho, &handle_echo);
    // B-07: duplicate handler registration — the framework should log WARN
    // ("duplicate business handler for msg_id=0x1001, overwriting") and let
    // the second registration overwrite the first. The handler is the same
    // function so functionality is unchanged; the WARN is the test signal.
    api->register_handler(kMsgEcho, &handle_echo);
    // Register the test RPC endpoints (section 6.3).
    api->register_rpc(kRpcTestMalloc);
    api->register_rpc(kRpcTestStrandId);
    api->register_rpc(kRpcTestRuntimeCtx);
    api->register_rpc(kRpcTestSlowHookMs);
    api->register_rpc(kRpcTestBlockStrand);
    api->register_rpc(kRpcTestApiSmoke);
    api->register_rpc(kRpcTestPurchaseApprove);
    api->register_rpc(kRpcTestCreateTimers);
    api->register_rpc(kRpcTestHttp);
    api->register_rpc(kRpcTestHttpResult);
    api->register_rpc(kRpcTestDeadlock);
    api->register_rpc(kRpcTestMarkDirtyOff);
    api->register_rpc(kRpcTestStorage);
    api->register_rpc(kRpcTestBeforeHook);
    api->register_rpc(kRpcTestChatHook);
    api->register_rpc(kRpcTestBigResponse);
    api->register_rpc(kRpcTestDupRpc);
    api->register_rpc(kRpcTestKickPlayer);
    api->register_rpc(kRpcTestDismissRoom);
    api->register_rpc(kRpcTestBcastExclude);
    api->register_rpc(kRpcTestBcastList);
    api->register_rpc(kRpcTestIsPlayerInRoom);
    api->register_rpc(kRpcTestSetRoomLabel);
    api->register_rpc(kRpcTestGetRoomLabel);
    api->register_rpc(kRpcTestEndGame);
    api->register_rpc(kRpcTestPlayerInfo);
    api->register_rpc(kRpcTestTimerCancel);
    api->register_rpc(kRpcTestLogLevels);
    api->register_rpc(kRpcTestSendMessage);
    api->register_rpc(kRpcTestBcastGlobal);
    api->register_rpc(kRpcTestEncodeMsg);
    api->register_rpc(kRpcTestBatchSave);
    api->register_rpc(kRpcTestWouldLog);
    api->register_rpc(kRpcTestParseLevel);
    // Sdk-08ad~Sdk-08ah: RPCs that trigger hard-to-reach hooks via the
    // corresponding C SDK APIs (chat, tournament, leaderboard, purchase,
    // room signal). These have no direct client-message trigger path.
    api->register_rpc(kRpcTestPurchase);
    api->register_rpc(kRpcTestRoomSignal);
    api->register_rpc(kRpcTestStartGame);
    api->register_rpc(kRpcTestLockRoom);
    api->register_rpc(kRpcTestUnlockRoom);
    api->register_rpc(kRpcTestSetRoomMeta);
    api->register_rpc(kRpcTestGetRoomMeta);
    api->register_rpc(kRpcTestGetRoomPlayers);
    api->register_rpc(kRpcTestGetRoomOwner);
    api->register_rpc(kRpcTestGetRoomCount);
    api->register_rpc(kRpcTestRoomBeforeHook);
    api->register_rpc(kRpcTestChat);
    api->register_rpc(kRpcTestMatch);
    api->register_rpc(kRpcTestTournament);
    api->register_rpc(kRpcTestLbReset);
    // A-12~A-27: account-system SDK API test RPCs (changePassword,
    // updateProfile, getPlayerProfile, exportAccount, deleteAccount,
    // getActiveSessions, revokeSession). These have no client message ID.
    api->register_rpc(kRpcTestChangePassword);
    api->register_rpc(kRpcTestUpdateProfile);
    api->register_rpc(kRpcTestGetPlayerProfile);
    api->register_rpc(kRpcTestExportAccount);
    api->register_rpc(kRpcTestDeleteAccount);
    api->register_rpc(kRpcTestGetActiveSessions);
    api->register_rpc(kRpcTestRevokeSession);
    // W-01~W-15: wallet SDK API test RPCs (getWallet / updateWallet /
    // batchUpdateWallet / getWalletLedger). These have no client message ID.
    api->register_rpc(kRpcTestGetWallet);
    api->register_rpc(kRpcTestUpdateWallet);
    api->register_rpc(kRpcTestBatchUpdateWallet);
    api->register_rpc(kRpcTestGetWalletLedger);
    // N-01~N-10: notification SDK API test RPCs (sendNotification /
    // sendNotificationBatch / getNotifications / markNotificationsRead /
    // deleteNotifications). These have no client message ID.
    api->register_rpc(kRpcTestSendNotif);
    api->register_rpc(kRpcTestSendNotifBatch);
    api->register_rpc(kRpcTestGetNotifs);
    api->register_rpc(kRpcTestMarkRead);
    api->register_rpc(kRpcTestDeleteNotifs);
    api->register_rpc(kRpcTestNotifOnTimer);
    api->register_rpc(kRpcTestStorageOnTimer);
    api->register_rpc(kRpcTestStartTimerCustom);
    api->register_rpc(kRpcTestScheduleCronCustom);
    api->register_rpc(kRpcTestMatchCancelHook);
    api->register_rpc(kRpcTestExpandCancelHook);
    api->register_rpc(kRpcTestTourCreate);
    api->register_rpc(kRpcTestTourJoin);
    api->register_rpc(kRpcTestTourSubmit);
    api->register_rpc(kRpcTestTourCancel);
    api->register_rpc(kRpcTestTourInfo);
    api->register_rpc(kRpcTestTourList);
    // §2.3: leaderboard comprehensive API test RPC (create/update/incr/
    // getScore/getRank/getTop/getSurrounding/getPage/getScoresBatch/
    // getRanksBatch/getSize/list/removePlayer/clear/delete/saveSnapshot).
    api->register_rpc(kRpcTestLbOp);
    // Rpc-05: duplicate RPC registration — the framework should log WARN
    // ("duplicate RPC registration for rpcId 'test/dup_rpc', overwriting")
    // and let the second registration overwrite. Black-box tests verify the
    // WARN appears at startup and the RPC still responds.
    api->register_rpc(kRpcTestDupRpc);

    // Fill the hooks table — all 37 hooks (mandatory + optional).
    g_hooks = GalaxyHooks{};
    g_hooks.onVersionCheck          = &on_version_check;
    g_hooks.onPlayerRegistered      = &on_player_registered;
    g_hooks.onDeviceAuth            = &on_device_auth;
    g_hooks.onCustomAuth            = &on_custom_auth;
    g_hooks.onPlayerLoaded          = &on_player_loaded;
    g_hooks.onPlayerSave            = &on_player_save;
    g_hooks.onBeforeRoomCreate      = &on_before_room_create;
    g_hooks.onRoomCreated           = &on_room_created;
    g_hooks.onRoomDestroyed         = &on_room_destroyed;
    g_hooks.onBeforePlayerEnterRoom = &on_before_player_enter_room;
    g_hooks.onPlayerEnterRoom       = &on_player_enter_room;
    g_hooks.onBeforePlayerLeaveRoom = &on_before_player_leave_room;
    g_hooks.onPlayerLeaveRoom       = &on_player_leave_room;
    g_hooks.onPlayerKicked          = &on_player_kicked;
    g_hooks.onRoomOwnerChanged      = &on_room_owner_changed;
    g_hooks.onPlayerReadyChanged    = &on_player_ready_changed;
    g_hooks.onBeforeGameStart       = &on_before_game_start;
    g_hooks.onGameStart             = &on_game_start;
    g_hooks.onGameEnd               = &on_game_end;
    g_hooks.onPlayerDisconnected    = &on_player_disconnected;
    g_hooks.onPlayerReconnected     = &on_player_reconnected;
    g_hooks.onTimer                 = &on_timer;
    g_hooks.onCronJob               = &on_cron_job;
    g_hooks.onMatchEnqueued         = &on_match_enqueued;
    g_hooks.onMatchRequest          = &on_match_request;
    g_hooks.onMatchCriteriaExpand   = &on_match_criteria_expand;
    g_hooks.onMatchCanceled         = &on_match_canceled;
    g_hooks.onMatchSuccess          = &on_match_success;
    g_hooks.onServerShutdown        = &on_server_shutdown;
    g_hooks.onChatMessage           = &on_chat_message;
    g_hooks.onTournamentEnded       = &on_tournament_ended;
    g_hooks.onLeaderboardReset      = &on_leaderboard_reset;
    g_hooks.onPurchaseItem          = &on_purchase_item;
    g_hooks.onRoomSignal            = &on_room_signal;
    g_hooks.onRpcRequest            = &on_rpc_request;
    g_hooks.onBeforeMessage         = &on_before_message;
    g_hooks.onAfterMessage          = &on_after_message;
    return &g_hooks;
}

GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void) {
    g_api->log(GALAXY_LOG_INFO, "test plugin shutdown");
    g_api = nullptr;
}

}  // extern "C"
