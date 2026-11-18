// examples/sample_cpp_plugin/sample_plugin.cpp
//
// GalaxyFramework minimal C++ plugin example (section 6.6 of server_design.md).
//
// This plugin demonstrates the nine core flows every game needs:
//   1. Login        - onVersionCheck / onPlayerRegistered / onPlayerLoaded
//   2. Room-entry   - onBeforeRoomCreate / onPlayerEnterRoom
//   3. Game-start   - onBeforeGameStart / onGameStart
//   4. Settlement   - onGameEnd (leaderboard + wallet + save)
//   5. Chat         - onChatMessage (profanity filter)
//   6. Notification - sendNotification on key events
//   7. Storage      - onPlayerSave / onPlayerLoaded (key-value persistence)
//   8. RPC          - register_rpc + onRpcRequest ("get_player_stats")
//   9. HTTP         - httpRequest (report match result to external service)
//
// The plugin is a skeleton: each hook shows the idiomatic call but does not
// implement full game rules. It is intentionally short so developers can see
// the whole contract in one file.
//
// Build: see examples/sample_cpp_plugin/CMakeLists.txt. The output is a
// shared library (sample_cpp_plugin.so / .dll) loaded by the C++ host at
// startup via the `logic.path` config key.
//
// Section 6.7 contract 5: plugins may only #include "galaxy_plugin.h" from
// the framework; standard library headers are permitted.

#include "galaxy_plugin.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

// The API table pointer, saved at init. Valid for the plugin's entire
// lifetime (section 6.7 contract 3).
const GalaxyAPI* g_api = nullptr;

// The hooks table returned to the framework. Must outlive the plugin (the
// framework holds the pointer until galaxy_plugin_shutdown).
GalaxyHooks g_hooks{};

// Business message ids (section 4.6: game logic range 0x1000-0xFFFF).
constexpr uint16_t kMsgPlayMove = 0x1001;

// RPC ids (section 6.3: ASCII, max 64 bytes).
constexpr const char* kRpcGetPlayerStats = "get_player_stats";

// Leaderboard name used by the settlement flow.
constexpr const char* kLeaderboardSeason = "season_rank";

// Storage collection for player game state.
constexpr const char* kStorageCollection = "player_state";
constexpr const char* kStorageKeyStats = "stats";

// Helper: wrap a std::string into a galaxy_malloc'd null-terminated char*.
// Ownership transfers to the framework, which frees via galaxy_free.
char* dup_cstr(const std::string& s) {
    char* p = static_cast<char*>(g_api->galaxy_malloc(s.size() + 1));
    std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

// Helper: wrap a byte buffer into a GalaxyBuffer allocated via galaxy_malloc.
GalaxyBuffer dup_buffer(const uint8_t* data, int32_t len) {
    GalaxyBuffer b{nullptr, 0};
    if (len <= 0) return b;
    b.data = static_cast<uint8_t*>(g_api->galaxy_malloc(static_cast<size_t>(len)));
    std::memcpy(b.data, data, static_cast<size_t>(len));
    b.length = len;
    return b;
}

// Helper: wrap a std::string (as bytes) into a GalaxyBuffer.
GalaxyBuffer dup_string_buffer(const std::string& s) {
    return dup_buffer(reinterpret_cast<const uint8_t*>(s.data()),
                      static_cast<int32_t>(s.size()));
}

// ---------------------------------------------------------------------------
// Business message handler (section 6.3): "play_move".
// A client sends a move payload; the plugin echoes an acknowledgement.
// Demonstrates the message-registration + handler flow.
// ---------------------------------------------------------------------------
GalaxyBuffer handle_play_move(const GalaxyRuntimeContext* ctx, int32_t playerId,
                               const uint8_t* data, int32_t dataLen) {
    (void)playerId;  // ctx->playerId is the caller
    (void)data;       // payload semantics are game-specific; only length is logged
    // In a real game: validate the move, update room state, broadcast to others.
    g_api->log(GALAXY_LOG_INFO, ("player " + std::to_string(ctx->playerId) +
                                  " played a move (" + std::to_string(dataLen) + " bytes)").c_str());
    // Acknowledge with a fixed payload.
    const char kAck[] = "ok";
    return dup_buffer(reinterpret_cast<const uint8_t*>(kAck),
                      static_cast<int32_t>(sizeof(kAck) - 1));
}

// ---------------------------------------------------------------------------
// Hooks (section 6.2). Each hook shows the idiomatic API call for its flow.
// ---------------------------------------------------------------------------

// Flow 1: Login - version check. Accept any client whose version starts with
// "1.". Runs on the global strand during the two-phase handshake.
int32_t on_version_check(const GalaxyRuntimeContext* ctx, const char* clientVersion) {
    (void)ctx;
    const std::string v = clientVersion ? clientVersion : "";
    const bool ok = v.rfind("1.", 0) == 0;
    g_api->log(GALAXY_LOG_INFO, ("version check: " + v + (ok ? " -> accept" : " -> reject")).c_str());
    return ok ? 1 : 0;
}

// Flow 1: Login - a new account was registered. Send a welcome notification.
void on_player_registered(const GalaxyRuntimeContext* ctx, int32_t playerId) {
    (void)ctx;
    g_api->sendNotification(playerId, 1001, "Welcome to GalaxyFramework!", 1);
}

void on_device_auth(const GalaxyRuntimeContext* ctx, const char* deviceId, int32_t playerId) {
    (void)ctx; (void)deviceId; (void)playerId;
}

void on_custom_auth(const GalaxyRuntimeContext* ctx, const char* customId, int32_t playerId) {
    (void)ctx; (void)customId; (void)playerId;
}

// Flow 7: Storage - player loaded. Read persisted stats from the storage engine.
void on_player_loaded(const GalaxyRuntimeContext* ctx, int32_t playerId,
                       const uint8_t* data, int32_t dataLen) {
    (void)ctx;  // hook does not need runtime context for storage reads
    (void)data; (void)dataLen;  // legacy blob; prefer storage engine
    GalaxyBuffer out{nullptr, 0};
    if (g_api->readStorageObject(kStorageCollection, playerId, kStorageKeyStats, &out)) {
        g_api->log(GALAXY_LOG_DEBUG, ("player " + std::to_string(playerId) +
                                       " loaded " + std::to_string(out.length) + " bytes").c_str());
        g_api->galaxy_free(out.data);
    }
}

// Flow 7: Storage - player save. Persist stats via the storage engine.
// Symmetric with on_player_loaded (which reads via readStorageObject). The
// legacy return-blob path is unused here; an empty buffer means the framework
// persists nothing via the legacy blob. Buffer-return ownership is already
// demonstrated by on_match_request / on_rpc_request.
GalaxyBuffer on_player_save(const GalaxyRuntimeContext* ctx, int32_t playerId) {
    (void)ctx;
    const std::string stats = "pid=" + std::to_string(playerId) + ";wins=0;losses=0";
    g_api->writeStorageObject(kStorageCollection, kStorageKeyStats,
                               reinterpret_cast<const uint8_t*>(stats.data()),
                               static_cast<int32_t>(stats.size()), 1, -1);
    return GalaxyBuffer{nullptr, 0};
}

// Flow 2: Room-entry - allow all room creations.
int32_t on_before_room_create(const GalaxyRuntimeContext* ctx, int32_t creatorId,
                               const char* category, int32_t maxPlayers,
                               int32_t encrypted, const uint8_t* metadata,
                               int32_t metadataLen, const char* label) {
    (void)ctx; (void)creatorId; (void)category; (void)maxPlayers;
    (void)encrypted; (void)metadata; (void)metadataLen; (void)label;
    return 1;
}

void on_room_created(const GalaxyRuntimeContext* ctx, int32_t roomId,
                      const char* category, int32_t maxPlayers,
                      const uint8_t* metadata, int32_t metadataLen, const char* label) {
    (void)ctx;  // hook logs only room identity, not caller context
    (void)metadata; (void)metadataLen;
    g_api->log(GALAXY_LOG_INFO,
               ("room " + std::to_string(roomId) + " created (category=" +
                (category ? category : "") + ", max=" + std::to_string(maxPlayers) +
                ", label=" + (label ? label : "") + ")").c_str());
}

void on_room_destroyed(const GalaxyRuntimeContext* ctx, int32_t roomId) {
    (void)ctx;
    g_api->log(GALAXY_LOG_INFO, ("room " + std::to_string(roomId) + " destroyed").c_str());
}

// Flow 2: Room-entry - allow the player in.
int32_t on_before_player_enter_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                                     int32_t playerId) {
    (void)ctx; (void)roomId; (void)playerId;
    return 1;
}

void on_player_enter_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                           int32_t playerId) {
    (void)ctx;
    // Broadcast a join notice to the room (excluding the joiner).
    const char kMsg[] = "player joined";
    g_api->broadcastRoomExclude(roomId, playerId,
                                 reinterpret_cast<const uint8_t*>(kMsg),
                                 static_cast<int32_t>(sizeof(kMsg) - 1));
}

int32_t on_before_player_leave_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                                     int32_t playerId, int32_t kickedFlag) {
    (void)ctx; (void)roomId; (void)playerId; (void)kickedFlag;
    return 1;
}

void on_player_leave_room(const GalaxyRuntimeContext* ctx, int32_t roomId,
                           int32_t playerId, int32_t kickedFlag) {
    (void)ctx; (void)roomId; (void)playerId; (void)kickedFlag;
}

void on_player_kicked(const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId,
                       int32_t kickerId, int32_t reason) {
    (void)ctx; (void)roomId; (void)playerId; (void)kickerId; (void)reason;
}

void on_room_owner_changed(const GalaxyRuntimeContext* ctx, int32_t roomId,
                            int32_t newOwnerId) {
    (void)ctx; (void)roomId; (void)newOwnerId;
}

void on_player_ready_changed(const GalaxyRuntimeContext* ctx, int32_t roomId,
                              int32_t playerId, int32_t isReadyFlag) {
    (void)ctx; (void)roomId;
    g_api->log(GALAXY_LOG_DEBUG,
               ("player " + std::to_string(playerId) + " ready=" +
                (isReadyFlag ? "1" : "0")).c_str());
}

// Flow 3: Game-start - allow the game to start.
int32_t on_before_game_start(const GalaxyRuntimeContext* ctx, int32_t roomId,
                              const int32_t* playerIds, int32_t playerCount) {
    (void)ctx; (void)playerIds;
    g_api->log(GALAXY_LOG_INFO,
               ("game start in room " + std::to_string(roomId) + " with " +
                std::to_string(playerCount) + " players").c_str());
    return 1;
}

void on_game_start(const GalaxyRuntimeContext* ctx, int32_t roomId,
                    const int32_t* playerIds, int32_t playerCount) {
    (void)ctx; (void)playerIds; (void)playerCount;
    const char kMsg[] = "game_start";
    g_api->broadcastRoom(roomId, reinterpret_cast<const uint8_t*>(kMsg),
                          static_cast<int32_t>(sizeof(kMsg) - 1));
}

// Flow 4: Settlement + Flow 6: Notification + Flow 9: HTTP report.
void on_game_end(const GalaxyRuntimeContext* ctx, int32_t roomId,
                  const uint8_t* resultData, int32_t resultDataLen) {
    (void)ctx;  // settlement uses room/player ids, not caller context
    (void)resultData; (void)resultDataLen;
    // Increment each participant's score on the season leaderboard.
    int32_t count = g_api->getRoomPlayerCount(roomId);
    if (count > 0) {
        GalaxyBuffer buf = g_api->getRoomPlayers(roomId);
        if (buf.data) {
            auto* pids = reinterpret_cast<const int32_t*>(buf.data);
            for (int32_t i = 0; i < count; ++i) {
                g_api->incrementScore(kLeaderboardSeason, pids[i], 1, nullptr, 0);
            }
            g_api->galaxy_free(buf.data);
        }
    }
    // Notify players the game ended.
    const char kMsg[] = "game_over";
    g_api->broadcastRoom(roomId, reinterpret_cast<const uint8_t*>(kMsg),
                          static_cast<int32_t>(sizeof(kMsg) - 1));
    g_api->saveLeaderboardSnapshot();
    // Flow 9: report the result to an external service asynchronously.
    GalaxyHttpRequest req{};
    req.url = "http://localhost:9999/game/result";
    req.method = "POST";
    req.connectTimeoutMs = 3000;
    req.totalTimeoutMs = 5000;
    const std::string body = "{\"room\":" + std::to_string(roomId) + "}";
    req.body = reinterpret_cast<const uint8_t*>(body.data());
    req.bodyLen = static_cast<int32_t>(body.size());
    g_api->httpRequest(&req, [](const GalaxyHttpResponse* resp, void* /*userdata*/) {
        if (resp->error && resp->error[0]) {
            g_api->log(GALAXY_LOG_WARN, ("http report failed: " + std::string(resp->error)).c_str());
        } else {
            g_api->log(GALAXY_LOG_INFO, "http report ok");
        }
    }, nullptr);
}

void on_player_disconnected(const GalaxyRuntimeContext* ctx, int32_t playerId,
                             int32_t roomId, int32_t intentionalFlag) {
    (void)ctx; (void)roomId; (void)intentionalFlag;
    g_api->log(GALAXY_LOG_INFO,
               ("player " + std::to_string(playerId) + " disconnected").c_str());
}

void on_player_reconnected(const GalaxyRuntimeContext* ctx, int32_t playerId,
                            int32_t roomId) {
    (void)ctx; (void)roomId;
    g_api->log(GALAXY_LOG_INFO,
               ("player " + std::to_string(playerId) + " reconnected").c_str());
}

void on_timer(const GalaxyRuntimeContext* ctx, uint64_t timerId) {
    (void)ctx;
    g_api->log(GALAXY_LOG_DEBUG, ("timer " + std::to_string(timerId) + " fired").c_str());
}

void on_cron_job(const GalaxyRuntimeContext* ctx, uint64_t jobId) {
    (void)ctx;
    g_api->log(GALAXY_LOG_DEBUG, ("cron " + std::to_string(jobId) + " fired").c_str());
}

void on_match_enqueued(const GalaxyRuntimeContext* ctx, int32_t playerId,
                        int32_t requiredPlayers, const uint8_t* userMatchData,
                        int32_t userMatchDataLen, const char* matchCriteria) {
    (void)ctx; (void)userMatchData; (void)userMatchDataLen; (void)matchCriteria;
    g_api->log(GALAXY_LOG_INFO,
               ("player " + std::to_string(playerId) + " queued (need " +
                std::to_string(requiredPlayers) + ")").c_str());
}

// Match policy: take the first `requiredPlayers` entries verbatim.
GalaxyBuffer on_match_request(const GalaxyRuntimeContext* ctx,
                               const GalaxyMatchEntry* entries, int32_t entryCount,
                               int32_t requiredPlayers) {
    (void)ctx;
    if (entryCount < requiredPlayers) {
        return GalaxyBuffer{nullptr, 0};  // no match this round
    }
    std::vector<int32_t> picked;
    picked.reserve(static_cast<size_t>(requiredPlayers));
    for (int32_t i = 0; i < requiredPlayers; ++i) {
        picked.push_back(entries[i].playerId);
    }
    return dup_buffer(reinterpret_cast<const uint8_t*>(picked.data()),
                      static_cast<int32_t>(picked.size() * sizeof(int32_t)));
}

char* on_match_criteria_expand(const GalaxyRuntimeContext* ctx,
                                const char* currentCriteria, int32_t round) {
    (void)ctx;
    // After round 3, match all (return empty string).
    if (round >= 3) {
        return dup_cstr("");
    }
    return dup_cstr(currentCriteria ? currentCriteria : "");
}

void on_match_canceled(const GalaxyRuntimeContext* ctx, int32_t playerId, int32_t reason) {
    (void)ctx; (void)reason;
    g_api->log(GALAXY_LOG_INFO,
               ("match canceled for player " + std::to_string(playerId)).c_str());
}

void on_match_success(const GalaxyRuntimeContext* ctx, const int32_t* playerIds,
                       int32_t playerCount) {
    (void)ctx;
    (void)playerIds;  // sample only logs the count; real games broadcast a start frame
    g_api->log(GALAXY_LOG_INFO,
               ("match success: " + std::to_string(playerCount) + " players").c_str());
}

void on_server_shutdown(const GalaxyRuntimeContext* ctx) {
    (void)ctx;
    g_api->log(GALAXY_LOG_INFO, "server shutting down");
}

// Flow 5: Chat - drop messages containing a banned word.
char* on_chat_message(const GalaxyRuntimeContext* ctx, int32_t playerId,
                       const char* channelId, const char* message) {
    (void)ctx; (void)playerId; (void)channelId;
    const std::string msg = message ? message : "";
    if (msg.find("badword") != std::string::npos) {
        return nullptr;  // drop the message
    }
    return dup_cstr(msg);
}

void on_tournament_ended(const GalaxyRuntimeContext* ctx, const char* tournamentId) {
    (void)ctx;
    g_api->log(GALAXY_LOG_INFO,
               ("tournament " + std::string(tournamentId ? tournamentId : "") +
                " ended").c_str());
}

void on_leaderboard_reset(const GalaxyRuntimeContext* ctx, const char* name) {
    (void)ctx;
    g_api->log(GALAXY_LOG_INFO,
               ("leaderboard '" + std::string(name ? name : "") + "' reset").c_str());
}

// Flow 6: Purchase validation - approve all purchases under 1000 gold.
int32_t on_purchase_item(const GalaxyRuntimeContext* ctx, int32_t playerId,
                          const char* itemId, int64_t price, const char* currency) {
    (void)ctx; (void)playerId; (void)itemId;
    const bool ok = price < 1000 && currency && std::string(currency) == "gold";
    return ok ? 1 : 0;
}

void on_room_signal(const GalaxyRuntimeContext* ctx, int32_t roomId,
                     const char* signalData) {
    (void)ctx;
    g_api->log(GALAXY_LOG_DEBUG,
               ("room " + std::to_string(roomId) + " signal: " +
                std::string(signalData ? signalData : "")).c_str());
}

// Flow 8: RPC - return a trivial stats blob for "get_player_stats".
GalaxyBuffer on_rpc_request(const GalaxyRuntimeContext* ctx, int32_t playerId,
                             const char* rpcId, const uint8_t* payload, int32_t payloadLen) {
    (void)ctx; (void)payload; (void)payloadLen;
    if (rpcId && std::string(rpcId) == kRpcGetPlayerStats) {
        const std::string stats = "{\"pid\":" + std::to_string(playerId) + ",\"wins\":0}";
        return dup_string_buffer(stats);
    }
    return GalaxyBuffer{nullptr, 0};  // no response
}

// Optional before/after message hooks are left NULL (defaults apply).

}  // namespace

// ---------------------------------------------------------------------------
// Plugin entry points (section 6.4). The framework locates these via dlsym /
// GetProcAddress after loading the shared library.
// ---------------------------------------------------------------------------

extern "C" {

GALAXY_PLUGIN_EXPORT GALAXY_CDECL const GalaxyHooks* galaxy_plugin_init(const GalaxyAPI* api,
                                                     int32_t abiVersionMajor,
                                                     int32_t abiVersionMinor) {
    g_api = api;
    g_api->log(GALAXY_LOG_INFO,
               ("sample plugin init (abi " + std::to_string(abiVersionMajor) + "." +
                std::to_string(abiVersionMinor) + ")").c_str());

    // Register the business message handler (section 6.3).
    api->register_handler(kMsgPlayMove, &handle_play_move);
    // Register the RPC endpoint (section 6.3).
    api->register_rpc(kRpcGetPlayerStats);

    // Ensure the season leaderboard exists (idempotent on the framework side).
    api->createLeaderboard(kLeaderboardSeason, 10000, "desc", "");

    // Fill the mandatory hooks table. Optional hooks (onChatMessage etc.)
    // may be left NULL, but we set onChatMessage to demonstrate the filter.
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
    g_hooks.onChatMessage           = &on_chat_message;       // optional
    g_hooks.onTournamentEnded       = &on_tournament_ended;
    g_hooks.onLeaderboardReset      = &on_leaderboard_reset;
    g_hooks.onPurchaseItem          = &on_purchase_item;
    g_hooks.onRoomSignal            = &on_room_signal;
    g_hooks.onRpcRequest            = &on_rpc_request;
    g_hooks.onBeforeMessage         = nullptr;                 // optional: default
    g_hooks.onAfterMessage          = nullptr;                 // optional: default
    return &g_hooks;
}

GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void) {
    g_api->log(GALAXY_LOG_INFO, "sample plugin shutdown");
    g_api = nullptr;
}

}  // extern "C"
