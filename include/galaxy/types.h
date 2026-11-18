// galaxy/types.h
//
// Framework-internal public types shared across all business subsystems
// (section 6.1 / 9.1 of server_design.md). These structs are used by the
// IGalaxyService interface and by every subsystem engine (account, room,
// leaderboard, chat, match, notification, tournament, http, storage).
//
// This header is framework-internal: it lives under include/galaxy/ and is
// NOT part of the publicly released SDK (section 9.1: "include/galaxy/ does
// not ship with the SDK"). C++ plugin developers only consume
// sdk/sdk-cpp/galaxy_plugin.h.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace galaxy {

// Room summary returned by getRoomList (section 2.2).
struct RoomSummary {
    int roomId = 0;
    std::string category;
    int currentPlayers = 0;
    int maxPlayers = 0;
    int state = 0;          // 0=PREPARING, 1=PLAYING
    bool encrypted = false;
    bool locked = false;
    std::string label;
};

// Public player profile (section 2.1). Framework does not expose email,
// password hash or ban info to game logic.
struct PlayerProfile {
    int playerId = 0;
    std::string displayName;
    std::string avatarUrl;
    std::string language;
    std::string metadata;
};

// A notification record (section 2.7).
struct Notification {
    int64_t id = 0;
    int code = 0;
    std::string content;
    int senderId = -1;
    int64_t createdAt = 0;
    bool read = false;
};

// Active session info for security management (section 2.1).
struct SessionInfo {
    std::string tokenHash;
    int64_t createdAt = 0;
    int64_t lastActiveAt = 0;
    std::string clientIp;
};

// A chat message record (section 2.4).
struct ChatMessage {
    int64_t id = 0;
    std::string channelId;
    int senderId = 0;
    std::string message;
    int64_t timestamp = 0;
};

// Configuration for creating a tournament (section 2.8).
struct TournamentConfig {
    std::string name;
    std::string sortOrder;      // "asc" or "desc"
    int64_t startTime = 0;      // Unix seconds, 0 = immediate
    int duration = 0;           // seconds
    int maxAttempts = 0;        // 0 = unlimited
    bool joinRequired = false;
    int maxPlayers = 0;         // 0 = unlimited
    std::string resetSchedule;  // cron expression, empty = no reset
};

// Tournament info returned by queries (section 2.8).
struct TournamentInfo {
    std::string tournamentId;
    std::string name;
    int status = 0;             // 0=SCHEDULED, 1=ACTIVE, 2=ENDED, 3=CANCELED
    std::string sortOrder;
    int64_t startTime = 0;
    int duration = 0;
    int maxAttempts = 0;
    bool joinRequired = false;
    int maxPlayers = 0;
    int currentPlayers = 0;
};

// A storage object record (section 5).
struct StorageObject {
    int64_t id = 0;
    std::string collection;
    std::string key;
    int ownerId = 0;
    std::vector<uint8_t> value;
    int permission = 0;
    int64_t version = 0;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

// HTTP request descriptor (section 3.1 HTTP async request thread).
struct HttpRequest {
    std::string url;
    std::string method;        // "GET", "POST", "PUT", "DELETE"
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;
    int connectTimeoutMs = 3000;   // TCP connect phase timeout
    int totalTimeoutMs = 10000;    // Full request timeout (connect + transfer)
};

// HTTP response descriptor (section 3.1).
struct HttpResponse {
    int statusCode = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;
    std::string error;         // Non-empty indicates request failure
};

// A wallet ledger entry (section 2.1).
struct LedgerEntry {
    int64_t id = 0;
    int playerId = 0;
    std::string currency;
    int64_t amount = 0;        // Positive = increment, negative = decrement
    std::string metadata;      // JSON, e.g. {"action":"purchase","itemId":"x"}
    int64_t timestamp = 0;
};

// Match pool entry summary passed to IGameLogicHost::onMatchRequest
// (section 6.2 auxiliary struct). The framework converts the internal
// MatchEntry into this summary before invoking the host hook.
struct MatchEntrySummary {
    int playerId = 0;
    int requiredPlayers = 0;
    int64_t enterTime = 0;
    std::vector<uint8_t> userMatchData;
    std::string matchCriteria;
};

// Execution context passed to every hook and message handler (section 6.5).
// Defined here (rather than in IGalaxyService.h / IGameLogicHost.h) because
// both interfaces reference it as the first parameter of their methods.
// This layout avoids a cross-include between the two interface headers.
//
// Convention (section 6.5, mirroring Nakama's Runtime Context): the framework
// passes RuntimeContext as the first argument to ALL registered functions
// across all runtimes (hooks, RPC handlers, message before/after hooks,
// match handlers, timer callbacks). Business code reads execution context
// (caller identity, session, room, execution mode) from it.
//
// Lifetime: valid only during the hook/handler call. Business code MUST NOT
// cache pointers to RuntimeContext fields beyond the call (section 6.4:
// strings/buffers are valid only during the call).
struct RuntimeContext {
    int playerId = 0;               // Current player ID (0 for server-internal calls)
    int sessionId = 0;              // Session ID (0 for non-connection context)
    std::string clientIp;           // Client IP
    int clientPort = 0;             // Client port
    std::string executionMode;      // Execution mode. Values actually assigned
                                    // by the framework (section 6.5):
                                    // "version_check", "rpc", "before",
                                    // "after", "match", "matchmaker",
                                    // "leaderboard_reset", "timer", "cron",
                                    // "chat", "custom_auth", "device_auth",
                                    // "disconnect", "load", "purchase",
                                    // "register", "room", "save",
                                    // "tournament"
                                    // NOTE: it is "tournament", NOT
                                    // "tournament_end" (historically mis-
                                    // documented). There is no "run_once".
    int roomId = 0;                 // Current room ID (0 if not in a room)
    int64_t serverTime = 0;         // Server time in ms (system clock, display only)
    std::string serverVersion;      // Framework version string
};

}  // namespace galaxy
