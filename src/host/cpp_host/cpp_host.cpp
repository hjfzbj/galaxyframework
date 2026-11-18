// host/cpp_host/cpp_host.cpp
//
// C++ plugin host implementation (sections 6.4 / 6.7 of server_design.md).
//
// CppHost implements IGameLogicHost by delegating every hook to a
// dynamically-loaded C plugin (.so / .dll). The plugin exports
// galaxy_plugin_init / galaxy_plugin_shutdown and returns a GalaxyHooks
// table of C function pointers. CppHost marshals between C++ types and the
// C ABI defined in galaxy_plugin.h.
//
// Memory ownership (section 6.7 contract 2): hooks that return GalaxyBuffer
// or char* transfer ownership to CppHost, which copies the data into C++
// containers and frees the plugin-allocated memory via galaxy_free_impl
// immediately after copying. GalaxyAPI thunks that return char* or
// GalaxyBuffer allocate via galaxy_malloc (backed by galaxy_malloc_impl);
// the plugin frees via galaxy_free.

#include "cpp_host.hpp"

#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "galaxy/IGalaxyService.h"
#include "galaxy/types.h"
#include "log/logger.hpp"
#include "galaxy_service.hpp"  // GalaxyServiceImpl, BusinessHandler
#include "utils/platform/platform.hpp"

#include <google/protobuf/message_lite.h>  // decode_message handle type (section 4.3)

// The C plugin SDK header (section 6.4). Lives under sdk/sdk-cpp/ which is
// not on the default include path; we add it via the build system.
#include "galaxy_plugin.h"
// Generated framework version header (section 9.4). Exposed PUBLIC via
// galaxy_core; included explicitly here so the static_assert below has both
// the SDK ABI version (galaxy_plugin.h) and the framework version
// (galaxy_version.h) in scope.
#include "galaxy_version.h"

// Section 9.4: "SDK and framework versions are strongly bound" — the SDK ABI
// version carried in galaxy_plugin.h must stay in lockstep with the framework
// semantic version defined in CMakeLists.txt. A major version change denotes
// an ABI break (section 9.4), so the ABI major MUST equal the framework
// major. If someone bumps GALAXY_VERSION_MAJOR in CMake without updating
// GALAXY_ABI_VERSION_MAJOR in sdk/sdk-cpp/galaxy_plugin.h (or vice versa),
// this assertion fails at framework compile time, preventing silent ABI drift.
// The minor versions are intentionally NOT asserted equal: ABI minor tracks
// append-only struct extensions within a major version, while framework minor
// tracks feature releases — they may legitimately diverge.
static_assert(GALAXY_ABI_VERSION_MAJOR == GALAXY_VERSION_MAJOR,
              "SDK ABI major version (sdk/sdk-cpp/galaxy_plugin.h) must match "
              "framework major version (CMakeLists.txt GALAXY_VERSION_MAJOR) "
              "per server_design.md section 9.4. A mismatch indicates the SDK "
              "header was not updated alongside a framework major-version bump.");

namespace galaxy {

namespace {
// File-scope pointer to the active IGalaxyService, used by GalaxyAPI thunks
// (which are plain C function pointers with no capture). Single CppHost
// instance per process (section 6.4).
IGalaxyService* g_service = nullptr;

// File-scope pointer to the concrete GalaxyServiceImpl, used by the
// register_handler / register_rpc thunks (these methods are on
// GalaxyServiceImpl, not on the IGalaxyService base interface).
GalaxyServiceImpl* g_service_impl = nullptr;

// File-scope vector of registered business handlers (msgId, C function pointer).
// Used by the register_handler thunk to store the plugin's handler during
// galaxy_plugin_init; the CppHost constructor then wraps each in a
// BusinessHandler lambda and registers it with GalaxyServiceImpl.
// A vector (not a map) preserves duplicate registrations so the service's
// duplicate-detection WARN fires (section 6.3).
std::vector<std::pair<uint16_t, GalaxyBusinessHandler>>* g_handlers = nullptr;

// Owned strings that back returned C structs (GalaxyPlayerProfile,
// GalaxyTournamentInfo). These are valid only until the next call to the
// corresponding API thunk. The plugin must not cache or free the pointers.
// Kept at file scope (rather than in Impl) because the thunks are plain C
// function pointers and cannot access private Impl members.
struct OwnedStrings {
    std::string profile_displayName;
    std::string profile_avatarUrl;
    std::string profile_language;
    std::string profile_metadata;
    std::string tour_tournamentId;
    std::string tour_name;
    std::string tour_sortOrder;
};
OwnedStrings* g_owned = nullptr;

}  // namespace

// ---------------------------------------------------------------------------
// CppHost::Impl — PIMPL internals
// ---------------------------------------------------------------------------
struct CppHost::Impl {
    IGalaxyService& service;
    core::platform::DynamicLibraryHandle plugin_handle = nullptr;
    GalaxyAPI api{};               // owned, valid for plugin lifetime
    const GalaxyHooks* hooks = nullptr;
    GalaxyPluginInitFn init_fn = nullptr;
    GalaxyPluginShutdownFn shutdown_fn = nullptr;
    OwnedStrings owned;            // backs struct-returning thunks

    explicit Impl(IGalaxyService& svc) : service(svc) {}
};

// ---------------------------------------------------------------------------
// galaxy_malloc / galaxy_free (section 6.7 contract 2)
// ---------------------------------------------------------------------------
static void* galaxy_malloc_impl(size_t size) {
    return std::malloc(size);
}

static void galaxy_free_impl(void* ptr) {
    std::free(ptr);
}

// ---------------------------------------------------------------------------
// Helper functions for marshaling
// ---------------------------------------------------------------------------

// Copy a std::string into a galaxy_malloc'd null-terminated char*.
// Returns nullptr on allocation failure (OOM); callers must tolerate a null
// return (section 6.7 contract 2 — defensive OOM handling, item 50).
static char* dup_string_to_c(const std::string& s) {
    char* p = static_cast<char*>(galaxy_malloc_impl(s.size() + 1));
    if (!p) return nullptr;
    std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

// Copy a std::vector<uint8_t> into a GalaxyBuffer allocated via galaxy_malloc.
// Returns an empty buffer on allocation failure.
static GalaxyBuffer dup_buffer(const std::vector<uint8_t>& v) {
    GalaxyBuffer b;
    if (v.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(v.size()));
    if (!b.data) {
        b.length = 0;
        return b;
    }
    std::memcpy(b.data, v.data(), v.size());
    b.length = static_cast<int32_t>(v.size());
    return b;
}

// Build a GalaxyRuntimeContext from a C++ RuntimeContext. The returned struct
// holds pointers into the C++ strings; it is valid only while those strings
// are alive (i.e. during the hook call).
static GalaxyRuntimeContext make_galaxy_ctx(const RuntimeContext& c) {
    GalaxyRuntimeContext g;
    g.playerId = c.playerId;
    g.sessionId = c.sessionId;
    g.clientIp = c.clientIp.c_str();
    g.clientPort = c.clientPort;
    g.executionMode = c.executionMode.c_str();
    g.roomId = c.roomId;
    g.serverTime = c.serverTime;
    g.serverVersion = c.serverVersion.c_str();
    return g;
}

// ---------------------------------------------------------------------------
// GalaxyAPI thunks — one for every field in GalaxyAPI (section 6.7).
// Each is a static function matching the GalaxyAPI function pointer signature.
// They read g_service to call the IGalaxyService method.
// ---------------------------------------------------------------------------

// ---- Message registration (section 6.3) ----

static void thunk_register_handler(uint16_t msgId, GalaxyBusinessHandler handler) {
    if (g_handlers) {
        g_handlers->emplace_back(msgId, handler);
    }
    // The actual BusinessHandler registration with GalaxyServiceImpl is done
    // after galaxy_plugin_init returns (in the CppHost constructor), once we
    // know all registered handlers. Using a vector preserves duplicates so
    // the service's duplicate-detection WARN fires (section 6.3).
}

static void thunk_register_rpc(const char* rpcId) {
    if (g_service_impl && rpcId) {
        g_service_impl->register_rpc(std::string(rpcId));
    }
}

// ---- Basic communication (section 6.1) ----

static void thunk_sendMessage(int32_t playerId, const uint8_t* data, int32_t dataLen) {
    std::vector<uint8_t> v(data, data + dataLen);
    g_service->sendMessage(playerId, v);
}

static void thunk_broadcastRoom(int32_t roomId, const uint8_t* data, int32_t dataLen) {
    std::vector<uint8_t> v(data, data + dataLen);
    g_service->broadcastRoom(roomId, v);
}

static void thunk_broadcastRoomExclude(int32_t roomId, int32_t excludePlayerId,
                                        const uint8_t* data, int32_t dataLen) {
    std::vector<uint8_t> v(data, data + dataLen);
    g_service->broadcastRoom(roomId, excludePlayerId, v);
}

static void thunk_broadcastRoomList(int32_t roomId, const int32_t* playerIds,
                                     int32_t playerCount,
                                     const uint8_t* data, int32_t dataLen) {
    std::vector<int> pids(playerIds, playerIds + playerCount);
    std::vector<uint8_t> v(data, data + dataLen);
    g_service->broadcastRoom(roomId, pids, v);
}

static void thunk_broadcastGlobal(const uint8_t* data, int32_t dataLen) {
    std::vector<uint8_t> v(data, data + dataLen);
    g_service->broadcastGlobal(v);
}

// ---- Timers (section 6.1) ----

static uint64_t thunk_startTimer(int32_t roomId, int32_t ms, int32_t repeatFlag) {
    return g_service->startTimer(roomId, ms, repeatFlag != 0);
}

static void thunk_cancelTimer(uint64_t timerId) {
    g_service->cancelTimer(timerId);
}

static uint64_t thunk_scheduleCronJob(const char* cronExpr) {
    return g_service->scheduleCronJob(std::string(cronExpr));
}

static void thunk_cancelCronJob(uint64_t jobId) {
    g_service->cancelCronJob(jobId);
}

// ---- Room control (section 6.1) ----

static void thunk_endGame(int32_t roomId, const uint8_t* resultData, int32_t resultDataLen) {
    std::vector<uint8_t> v(resultData, resultData + resultDataLen);
    g_service->endGame(roomId, v);
}

static int32_t thunk_startGame(int32_t playerId) {
    return g_service->startGame(playerId);
}

static void thunk_kickPlayerFromRoom(int32_t roomId, int32_t playerId, int32_t reason) {
    g_service->kickPlayerFromRoom(roomId, playerId, reason);
}

static void thunk_dismissRoom(int32_t roomId, int32_t reason) {
    g_service->dismissRoom(roomId, reason);
}

static void thunk_lockRoom(int32_t roomId) {
    g_service->lockRoom(roomId);
}

static void thunk_unlockRoom(int32_t roomId) {
    g_service->unlockRoom(roomId);
}

static void thunk_setRoomMetadata(int32_t roomId, const uint8_t* metadata, int32_t metadataLen) {
    std::vector<uint8_t> v(metadata, metadata + metadataLen);
    g_service->setRoomMetadata(roomId, v);
}

static void thunk_setRoomLabel(int32_t roomId, const char* label) {
    g_service->setRoomLabel(roomId, std::string(label));
}

static int32_t thunk_isPlayerConnectedInRoom(int32_t roomId, int32_t playerId) {
    return g_service->isPlayerConnectedInRoom(roomId, playerId) ? 1 : 0;
}

static void thunk_disconnectPlayer(int32_t playerId) {
    g_service->disconnectPlayer(playerId);
}

// ---- Match control (global strand only) ----

static void thunk_cancelMatch(int32_t playerId) {
    g_service->cancelMatch(playerId);
}

static int32_t thunk_getMatchQueueSize(void) {
    return g_service->getMatchQueueSize();
}

// ---- Leaderboard (global strand only) ----

static void thunk_createLeaderboard(const char* name, int32_t maxSize,
                                     const char* sortOrder, const char* resetSchedule) {
    g_service->createLeaderboard(std::string(name), maxSize,
                                  std::string(sortOrder ? sortOrder : "desc"),
                                  std::string(resetSchedule ? resetSchedule : ""));
}

static void thunk_deleteLeaderboard(const char* name) {
    g_service->deleteLeaderboard(std::string(name));
}

static void thunk_incrementScore(const char* name, int32_t playerId, int64_t delta,
                                  const uint8_t* metadata, int32_t metadataLen) {
    std::vector<uint8_t> v(metadata, metadata + metadataLen);
    g_service->incrementScore(std::string(name), playerId, delta, v);
}

static void thunk_updateScore(const char* name, int32_t playerId, int64_t score,
                               const uint8_t* metadata, int32_t metadataLen) {
    std::vector<uint8_t> v(metadata, metadata + metadataLen);
    g_service->updateScore(std::string(name), playerId, score, v);
}

static int32_t thunk_getScore(const char* name, int32_t playerId, int64_t* outScore) {
    int64_t val = 0;
    bool ok = g_service->getScore(std::string(name), playerId, val);
    if (ok && outScore) *outScore = val;
    return ok ? 1 : 0;
}

static int32_t thunk_getRank(const char* name, int32_t playerId) {
    return g_service->getRank(std::string(name), playerId);
}

// Helper: encode a vector of (playerId, score) pairs into a GalaxyBuffer.
// Layout: interleaved int32_t playerId + int64_t score per pair.
static GalaxyBuffer encode_pairs_buffer(const std::vector<std::pair<int, int64_t>>& pairs) {
    GalaxyBuffer b;
    if (pairs.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    // Each pair: 4 bytes playerId + 8 bytes score = 12 bytes
    size_t pair_size = sizeof(int32_t) + sizeof(int64_t);
    size_t total = pairs.size() * pair_size;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);
    uint8_t* ptr = b.data;
    for (const auto& p : pairs) {
        int32_t pid = p.first;
        int64_t score = p.second;
        std::memcpy(ptr, &pid, sizeof(int32_t));
        ptr += sizeof(int32_t);
        std::memcpy(ptr, &score, sizeof(int64_t));
        ptr += sizeof(int64_t);
    }
    return b;
}

static GalaxyBuffer thunk_getTopPlayers(const char* name, int32_t count) {
    auto pairs = g_service->getTopPlayers(std::string(name), count);
    return encode_pairs_buffer(pairs);
}

static GalaxyBuffer thunk_getSurroundingPlayers(const char* name, int32_t playerId, int32_t count) {
    auto pairs = g_service->getSurroundingPlayers(std::string(name), playerId, count);
    return encode_pairs_buffer(pairs);
}

static GalaxyBuffer thunk_getLeaderboardPage(const char* name, int32_t offset, int32_t count) {
    auto pairs = g_service->getLeaderboardPage(std::string(name), offset, count);
    return encode_pairs_buffer(pairs);
}

static GalaxyBuffer thunk_getScoresBatch(const char* name,
                                          const int32_t* playerIds, int32_t playerCount) {
    std::vector<int> pids(playerIds, playerIds + playerCount);
    auto scores = g_service->getScoresBatch(std::string(name), pids);
    GalaxyBuffer b;
    if (scores.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    size_t total = scores.size() * sizeof(int64_t);
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);
    std::memcpy(b.data, scores.data(), total);
    return b;
}

static GalaxyBuffer thunk_getRanksBatch(const char* name,
                                         const int32_t* playerIds, int32_t playerCount) {
    std::vector<int> pids(playerIds, playerIds + playerCount);
    auto ranks = g_service->getRanksBatch(std::string(name), pids);
    GalaxyBuffer b;
    if (ranks.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    size_t total = ranks.size() * sizeof(int32_t);
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);
    std::memcpy(b.data, ranks.data(), total);
    return b;
}

static int32_t thunk_getLeaderboardSize(const char* name) {
    return g_service->getLeaderboardSize(std::string(name));
}

static GalaxyBuffer thunk_listLeaderboards(void) {
    auto names = g_service->listLeaderboards();
    GalaxyBuffer b;
    if (names.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    // Concatenate null-terminated strings
    size_t total = 0;
    for (const auto& n : names) {
        total += n.size() + 1;  // include null terminator
    }
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);
    uint8_t* ptr = b.data;
    for (const auto& n : names) {
        std::memcpy(ptr, n.c_str(), n.size() + 1);
        ptr += n.size() + 1;
    }
    return b;
}

static void thunk_removePlayerFromLeaderboard(const char* name, int32_t playerId) {
    g_service->removePlayerFromLeaderboard(std::string(name), playerId);
}

static void thunk_clearLeaderboard(const char* name) {
    g_service->clearLeaderboard(std::string(name));
}

static void thunk_saveLeaderboardSnapshot(void) {
    g_service->saveLeaderboardSnapshot();
}

// ---- Room info queries (global strand or room strand) ----

static GalaxyBuffer thunk_getRoomPlayers(int32_t roomId) {
    auto players = g_service->getRoomPlayers(roomId);
    GalaxyBuffer b;
    if (players.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    size_t total = players.size() * sizeof(int32_t);
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);
    std::memcpy(b.data, players.data(), total);
    return b;
}

static int32_t thunk_getRoomOwner(int32_t roomId) {
    return g_service->getRoomOwner(roomId);
}

static int32_t thunk_getRoomPlayerCount(int32_t roomId) {
    return g_service->getRoomPlayerCount(roomId);
}

static GalaxyBuffer thunk_getRoomMetadata(int32_t roomId) {
    auto meta = g_service->getRoomMetadata(roomId);
    return dup_buffer(meta);
}

static char* thunk_getRoomLabel(int32_t roomId) {
    auto label = g_service->getRoomLabel(roomId);
    return dup_string_to_c(label);
}

static GalaxyBuffer thunk_getRoomList(const char* label, int32_t minSize,
                                       int32_t maxSize, int32_t limit) {
    auto rooms = g_service->getRoomList(std::string(label ? label : ""),
                                         minSize, maxSize, limit);
    GalaxyBuffer b;
    if (rooms.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    // Struct-array layout (see galaxy_plugin.h):
    //   [ int32_t count ][ count GalaxyRoomSummary ][ string backing ]
    const size_t count = rooms.size();
    size_t struct_size = sizeof(GalaxyRoomSummary) * count;

    // Calculate total string storage needed
    size_t str_total = 0;
    for (const auto& r : rooms) {
        str_total += r.category.size() + 1;
        str_total += r.label.size() + 1;
    }

    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxyRoomSummary*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& r = rooms[i];
        auto& g = structs[i];
        g.roomId = r.roomId;
        g.currentPlayers = r.currentPlayers;
        g.maxPlayers = r.maxPlayers;
        g.state = r.state;
        g.encrypted = r.encrypted ? 1 : 0;
        g.locked = r.locked ? 1 : 0;

        std::memcpy(str_ptr, r.category.c_str(), r.category.size() + 1);
        g.category = reinterpret_cast<const char*>(str_ptr);
        str_ptr += r.category.size() + 1;

        std::memcpy(str_ptr, r.label.c_str(), r.label.size() + 1);
        g.label = reinterpret_cast<const char*>(str_ptr);
        str_ptr += r.label.size() + 1;
    }
    return b;
}

// ---- Player info queries (global strand only) ----

static int32_t thunk_getPlayerRoomId(int32_t playerId) {
    return g_service->getPlayerRoomId(playerId);
}

static char* thunk_getPlayerIp(int32_t playerId) {
    auto ip = g_service->getPlayerIp(playerId);
    return dup_string_to_c(ip);
}

static int32_t thunk_isPlayerOnline(int32_t playerId) {
    return g_service->isPlayerOnline(playerId) ? 1 : 0;
}

static int64_t thunk_getServerTime(void) {
    return g_service->getServerTime();
}

// ---- Player data management ----

static void thunk_markDirty(int32_t playerId) {
    g_service->markDirty(playerId);
}

static void thunk_savePlayerData(int32_t playerId) {
    g_service->savePlayerData(playerId);
}

static void thunk_batchSavePlayers(const int32_t* playerIds, int32_t playerCount) {
    std::vector<int> pids(playerIds, playerIds + playerCount);
    g_service->batchSavePlayers(pids);
}

// ---- Player profile (global strand only) ----

static void thunk_updateProfile(int32_t playerId, const char* displayName,
                                 const char* avatarUrl, const char* language,
                                 const char* metadata) {
    g_service->updateProfile(playerId,
                              std::string(displayName ? displayName : ""),
                              std::string(avatarUrl ? avatarUrl : ""),
                              std::string(language ? language : ""),
                              std::string(metadata ? metadata : ""));
}

// getPlayerProfile returns a GalaxyPlayerProfile with string pointers into
// file-scope owned strings. The caller must not cache or free them.
static GalaxyPlayerProfile thunk_getPlayerProfile(int32_t playerId) {
    auto profile = g_service->getPlayerProfile(playerId);
    GalaxyPlayerProfile g{};  // value-init: NULL pointers if g_owned is NULL
    g.playerId = profile.playerId;
    // Store strings so they outlive the return
    if (g_owned) {
        g_owned->profile_displayName = std::move(profile.displayName);
        g_owned->profile_avatarUrl = std::move(profile.avatarUrl);
        g_owned->profile_language = std::move(profile.language);
        g_owned->profile_metadata = std::move(profile.metadata);
        g.displayName = g_owned->profile_displayName.c_str();
        g.avatarUrl = g_owned->profile_avatarUrl.c_str();
        g.language = g_owned->profile_language.c_str();
        g.metadata = g_owned->profile_metadata.c_str();
    }
    return g;
}

// ---- Currency wallet (global strand only) ----

static char* thunk_getWallet(int32_t playerId) {
    auto wallet = g_service->getWallet(playerId);
    return dup_string_to_c(wallet);
}

static int32_t thunk_updateWallet(int32_t playerId, const char* currency,
                                   int64_t amount, const char* op) {
    return g_service->updateWallet(playerId, std::string(currency),
                                    amount, std::string(op)) ? 1 : 0;
}

static int32_t thunk_batchUpdateWallet(const int32_t* playerIds, int32_t playerCount,
                                        const char* currency, int64_t amount,
                                        const char* op) {
    std::vector<int> pids(playerIds, playerIds + playerCount);
    return g_service->batchUpdateWallet(pids, std::string(currency),
                                         amount, std::string(op)) ? 1 : 0;
}

static int32_t thunk_purchaseItem(int32_t playerId, const char* itemId, int64_t price,
                                   const char* currency, int64_t expectedVersion) {
    return g_service->purchaseItem(playerId, std::string(itemId), price,
                                    std::string(currency), expectedVersion);
}

// ---- Session management (global strand only) ----

// Helper: serialize a vector<SessionInfo> into a GalaxyBuffer.
// Layout (struct-array buffer, see galaxy_plugin.h):
//   [ int32_t count ][ count GalaxySessionInfo ][ string backing storage ]
static GalaxyBuffer serialize_sessions(const std::vector<SessionInfo>& sessions) {
    GalaxyBuffer b;
    if (sessions.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    const size_t count = sessions.size();
    size_t struct_size = sizeof(GalaxySessionInfo) * count;
    size_t str_total = 0;
    for (const auto& s : sessions) {
        str_total += s.tokenHash.size() + 1;
        str_total += s.clientIp.size() + 1;
    }
    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    // Write count prefix
    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxySessionInfo*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& s = sessions[i];
        auto& g = structs[i];
        g.createdAt = s.createdAt;
        g.lastActiveAt = s.lastActiveAt;

        std::memcpy(str_ptr, s.tokenHash.c_str(), s.tokenHash.size() + 1);
        g.tokenHash = reinterpret_cast<const char*>(str_ptr);
        str_ptr += s.tokenHash.size() + 1;

        std::memcpy(str_ptr, s.clientIp.c_str(), s.clientIp.size() + 1);
        g.clientIp = reinterpret_cast<const char*>(str_ptr);
        str_ptr += s.clientIp.size() + 1;
    }
    return b;
}

static GalaxyBuffer thunk_getActiveSessions(int32_t playerId) {
    auto sessions = g_service->getActiveSessions(playerId);
    return serialize_sessions(sessions);
}

static int32_t thunk_revokeSession(int32_t playerId, const char* tokenHash) {
    return g_service->revokeSession(playerId, std::string(tokenHash)) ? 1 : 0;
}

// ---- Notification system ----

static void thunk_sendNotification(int32_t playerId, int32_t code,
                                    const char* content, int32_t persistentFlag) {
    g_service->sendNotification(playerId, code, std::string(content),
                                 persistentFlag != 0);
}

static void thunk_sendNotificationBatch(const int32_t* playerIds, int32_t playerCount,
                                          int32_t code, const char* content,
                                          int32_t persistentFlag) {
    std::vector<int> pids(playerIds, playerIds + playerCount);
    g_service->sendNotificationBatch(pids, code, std::string(content),
                                      persistentFlag != 0);
}

// Helper: serialize a vector<Notification> into a GalaxyBuffer (struct-array
// layout: [ int32_t count ][ count GalaxyNotification ][ string backing ]).
static GalaxyBuffer serialize_notifications(const std::vector<Notification>& notifs) {
    GalaxyBuffer b;
    if (notifs.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    const size_t count = notifs.size();
    size_t struct_size = sizeof(GalaxyNotification) * count;
    size_t str_total = 0;
    for (const auto& n : notifs) {
        str_total += n.content.size() + 1;
    }
    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxyNotification*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& n = notifs[i];
        auto& g = structs[i];
        g.id = n.id;
        g.code = n.code;
        g.senderId = n.senderId;
        g.createdAt = n.createdAt;
        g.readFlag = n.read ? 1 : 0;

        std::memcpy(str_ptr, n.content.c_str(), n.content.size() + 1);
        g.content = reinterpret_cast<const char*>(str_ptr);
        str_ptr += n.content.size() + 1;
    }
    return b;
}

static GalaxyBuffer thunk_getNotifications(int32_t playerId, int64_t cursor, int32_t limit) {
    auto notifs = g_service->getNotifications(playerId, cursor, limit);
    return serialize_notifications(notifs);
}

static void thunk_markNotificationsRead(int32_t playerId,
                                          const int64_t* notificationIds,
                                          int32_t notificationCount) {
    std::vector<int64_t> ids(notificationIds, notificationIds + notificationCount);
    g_service->markNotificationsRead(playerId, ids);
}

static void thunk_deleteNotifications(int32_t playerId, int64_t beforeTime) {
    g_service->deleteNotifications(playerId, beforeTime);
}

// ---- Chat channels ----

static void thunk_joinChannel(const char* channelId) {
    g_service->joinChannel(std::string(channelId));
}

static void thunk_leaveChannel(const char* channelId) {
    g_service->leaveChannel(std::string(channelId));
}

static void thunk_sendChannelMessage(const char* channelId, const char* message) {
    g_service->sendChannelMessage(std::string(channelId), std::string(message));
}

// Helper: serialize a vector<ChatMessage> into a GalaxyBuffer (struct-array
// layout: [ int32_t count ][ count GalaxyChatMessage ][ string backing ]).
static GalaxyBuffer serialize_chat_messages(const std::vector<ChatMessage>& msgs) {
    GalaxyBuffer b;
    if (msgs.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    const size_t count = msgs.size();
    size_t struct_size = sizeof(GalaxyChatMessage) * count;
    size_t str_total = 0;
    for (const auto& m : msgs) {
        str_total += m.channelId.size() + 1;
        str_total += m.message.size() + 1;
    }
    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxyChatMessage*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& m = msgs[i];
        auto& g = structs[i];
        g.id = m.id;
        g.senderId = m.senderId;
        g.timestamp = m.timestamp;

        std::memcpy(str_ptr, m.channelId.c_str(), m.channelId.size() + 1);
        g.channelId = reinterpret_cast<const char*>(str_ptr);
        str_ptr += m.channelId.size() + 1;

        std::memcpy(str_ptr, m.message.c_str(), m.message.size() + 1);
        g.message = reinterpret_cast<const char*>(str_ptr);
        str_ptr += m.message.size() + 1;
    }
    return b;
}

static GalaxyBuffer thunk_getChannelHistory(const char* channelId, int64_t beforeTime,
                                              int32_t count) {
    auto msgs = g_service->getChannelHistory(std::string(channelId), beforeTime, count);
    return serialize_chat_messages(msgs);
}

// ---- Tournament (global strand only) ----

static char* thunk_createTournament(const GalaxyTournamentConfig* config) {
    TournamentConfig c;
    c.name = config->name ? config->name : "";
    c.sortOrder = config->sortOrder ? config->sortOrder : "desc";
    c.startTime = config->startTime;
    c.duration = config->duration;
    c.maxAttempts = config->maxAttempts;
    c.joinRequired = config->joinRequired != 0;
    c.maxPlayers = config->maxPlayers;
    c.resetSchedule = config->resetSchedule ? config->resetSchedule : "";
    auto tid = g_service->createTournament(c);
    return dup_string_to_c(tid);
}

static void thunk_cancelTournament(const char* tournamentId) {
    g_service->cancelTournament(std::string(tournamentId));
}

static void thunk_joinTournament(const char* tournamentId) {
    g_service->joinTournament(std::string(tournamentId));
}

static void thunk_submitTournamentScore(const char* tournamentId, int32_t playerId,
                                          int64_t score,
                                          const uint8_t* metadata, int32_t metadataLen) {
    std::vector<uint8_t> v(metadata, metadata + metadataLen);
    g_service->submitTournamentScore(std::string(tournamentId), playerId, score, v);
}

// getTournamentInfo returns a GalaxyTournamentInfo with string pointers into
// file-scope owned strings. The caller must not cache or free them.
static GalaxyTournamentInfo thunk_getTournamentInfo(const char* tournamentId) {
    auto info = g_service->getTournamentInfo(std::string(tournamentId));
    GalaxyTournamentInfo g{};  // value-init: NULL pointers if g_owned is NULL
    if (g_owned) {
        g_owned->tour_tournamentId = std::move(info.tournamentId);
        g_owned->tour_name = std::move(info.name);
        g_owned->tour_sortOrder = std::move(info.sortOrder);
        g.tournamentId = g_owned->tour_tournamentId.c_str();
        g.name = g_owned->tour_name.c_str();
        g.sortOrder = g_owned->tour_sortOrder.c_str();
    }
    g.status = info.status;
    g.startTime = info.startTime;
    g.duration = info.duration;
    g.maxAttempts = info.maxAttempts;
    g.joinRequired = info.joinRequired ? 1 : 0;
    g.maxPlayers = info.maxPlayers;
    g.currentPlayers = info.currentPlayers;
    return g;
}

// Helper: serialize a vector<TournamentInfo> into a GalaxyBuffer (struct-array
// layout: [ int32_t count ][ count GalaxyTournamentInfo ][ string backing ]).
static GalaxyBuffer serialize_tournament_list(const std::vector<TournamentInfo>& tours) {
    GalaxyBuffer b;
    if (tours.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    const size_t count = tours.size();
    size_t struct_size = sizeof(GalaxyTournamentInfo) * count;
    size_t str_total = 0;
    for (const auto& t : tours) {
        str_total += t.tournamentId.size() + 1;
        str_total += t.name.size() + 1;
        str_total += t.sortOrder.size() + 1;
    }
    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxyTournamentInfo*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& t = tours[i];
        auto& g = structs[i];
        g.status = t.status;
        g.startTime = t.startTime;
        g.duration = t.duration;
        g.maxAttempts = t.maxAttempts;
        g.joinRequired = t.joinRequired ? 1 : 0;
        g.maxPlayers = t.maxPlayers;
        g.currentPlayers = t.currentPlayers;

        std::memcpy(str_ptr, t.tournamentId.c_str(), t.tournamentId.size() + 1);
        g.tournamentId = reinterpret_cast<const char*>(str_ptr);
        str_ptr += t.tournamentId.size() + 1;

        std::memcpy(str_ptr, t.name.c_str(), t.name.size() + 1);
        g.name = reinterpret_cast<const char*>(str_ptr);
        str_ptr += t.name.size() + 1;

        std::memcpy(str_ptr, t.sortOrder.c_str(), t.sortOrder.size() + 1);
        g.sortOrder = reinterpret_cast<const char*>(str_ptr);
        str_ptr += t.sortOrder.size() + 1;
    }
    return b;
}

static GalaxyBuffer thunk_getTournamentList(int32_t status) {
    auto tours = g_service->getTournamentList(status);
    return serialize_tournament_list(tours);
}

// ---- Storage engine (global strand only) ----

static int32_t thunk_writeStorageObject(const char* collection, const char* key,
                                          const uint8_t* value, int32_t valueLen,
                                          int32_t permission, int64_t expectedVersion) {
    std::vector<uint8_t> v(value, value + valueLen);
    return g_service->writeStorageObject(std::string(collection), std::string(key),
                                          v, permission, expectedVersion) ? 1 : 0;
}

static int32_t thunk_readStorageObject(const char* collection, int32_t ownerId,
                                         const char* key, GalaxyBuffer* outValue) {
    std::vector<uint8_t> out;
    bool ok = g_service->readStorageObject(std::string(collection), ownerId,
                                            std::string(key), out);
    if (ok && outValue) {
        *outValue = dup_buffer(out);
    }
    return ok ? 1 : 0;
}

// Helper: serialize a vector<StorageObject> into a GalaxyBuffer (struct-array
// layout: [ int32_t count ][ count GalaxyStorageObject ][ string/bytes backing ]).
static GalaxyBuffer serialize_storage_objects(const std::vector<StorageObject>& objects) {
    GalaxyBuffer b;
    if (objects.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    const size_t count = objects.size();
    size_t struct_size = sizeof(GalaxyStorageObject) * count;
    size_t str_total = 0;
    for (const auto& o : objects) {
        str_total += o.collection.size() + 1;
        str_total += o.key.size() + 1;
        str_total += o.value.size();
    }
    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxyStorageObject*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& o = objects[i];
        auto& g = structs[i];
        g.id = o.id;
        g.ownerId = o.ownerId;
        g.permission = o.permission;
        g.version = o.version;
        g.createdAt = o.createdAt;
        g.updatedAt = o.updatedAt;

        std::memcpy(str_ptr, o.collection.c_str(), o.collection.size() + 1);
        g.collection = reinterpret_cast<const char*>(str_ptr);
        str_ptr += o.collection.size() + 1;

        std::memcpy(str_ptr, o.key.c_str(), o.key.size() + 1);
        g.key = reinterpret_cast<const char*>(str_ptr);
        str_ptr += o.key.size() + 1;

        if (!o.value.empty()) {
            std::memcpy(str_ptr, o.value.data(), o.value.size());
            g.value = str_ptr;
            g.valueLen = static_cast<int32_t>(o.value.size());
            str_ptr += o.value.size();
        } else {
            g.value = nullptr;
            g.valueLen = 0;
        }
    }
    return b;
}

static GalaxyBuffer thunk_readStorageObjects(const char* collection, int32_t ownerId,
                                               const char* const* keys, int32_t keyCount) {
    std::vector<std::string> key_list;
    key_list.reserve(static_cast<size_t>(keyCount));
    for (int32_t i = 0; i < keyCount; ++i) {
        key_list.emplace_back(keys[i]);
    }
    auto objects = g_service->readStorageObjects(std::string(collection), ownerId, key_list);
    return serialize_storage_objects(objects);
}

static GalaxyBuffer thunk_listStorageObjects(const char* collection, int32_t ownerId,
                                               int32_t limit, int64_t cursor) {
    auto objects = g_service->listStorageObjects(std::string(collection), ownerId, limit, cursor);
    return serialize_storage_objects(objects);
}

static void thunk_deleteStorageObject(const char* collection, const char* key) {
    g_service->deleteStorageObject(std::string(collection), std::string(key));
}

static void thunk_deleteStorageObjects(const char* collection,
                                         const char* const* keys, int32_t keyCount) {
    std::vector<std::string> key_list;
    key_list.reserve(static_cast<size_t>(keyCount));
    for (int32_t i = 0; i < keyCount; ++i) {
        key_list.emplace_back(keys[i]);
    }
    g_service->deleteStorageObjects(std::string(collection), key_list);
}

// ---- Logging (any thread) ----

static void thunk_log(int32_t level, const char* message) {
    g_service->log(level, std::string(message));
}

static int32_t thunk_would_log(int32_t level) {
    return g_service->wouldLog(level) ? 1 : 0;
}

static int32_t thunk_parse_level(const char* name, int32_t* outLevel) {
    if (!name || !outLevel) return 0;
    int lvl = 0;
    if (!g_service->parseLevel(std::string(name), lvl)) return 0;
    *outLevel = static_cast<int32_t>(lvl);
    return 1;
}

// ---- HTTP request (async, any strand; callback posted to caller strand) ----
// The plugin supplies a C callback (GalaxyHttpCallback + void* userdata). We
// wrap it in a std::function<void(const HttpResponse&)> that builds a
// GalaxyHttpResponse (backed by local std::string storage) and invokes the C
// callback. The C→C++ marshaling direction never occurs (the framework only
// invokes std::function callbacks), so no reverse thunk is needed.

static void thunk_httpRequest(const GalaxyHttpRequest* req,
                                GalaxyHttpCallback callback, void* userdata) {
    if (!req) return;

    HttpRequest cpp_req;
    cpp_req.url = req->url ? req->url : "";
    cpp_req.method = req->method ? req->method : "GET";
    if (req->body && req->bodyLen > 0) {
        cpp_req.body.assign(req->body, req->body + req->bodyLen);
    }
    cpp_req.connectTimeoutMs = req->connectTimeoutMs;
    cpp_req.totalTimeoutMs = req->totalTimeoutMs;
    if (req->headers && req->headerCount > 0) {
        for (int32_t i = 0; i < req->headerCount; ++i) {
            cpp_req.headers.emplace_back(
                req->headers[i].name ? req->headers[i].name : "",
                req->headers[i].value ? req->headers[i].value : "");
        }
    }

    // If the plugin provided a C callback, wrap it in a C++ function that
    // builds a GalaxyHttpResponse and calls the C callback.
    std::function<void(const HttpResponse&)> cpp_callback;
    if (callback) {
        cpp_callback = [c_cb = callback, ud = userdata](const HttpResponse& r) {
            // Build C response struct
            // We need to allocate backing storage for strings and headers
            // that outlive this lambda call (the C callback reads them).
            std::string err_str = r.error;

            std::vector<std::string> header_names;
            std::vector<std::string> header_values;
            std::vector<GalaxyHttpHeader> c_headers;
            header_names.reserve(r.headers.size());
            header_values.reserve(r.headers.size());
            c_headers.reserve(r.headers.size());
            for (const auto& h : r.headers) {
                header_names.push_back(h.first);
                header_values.push_back(h.second);
                c_headers.push_back({header_names.back().c_str(),
                                      header_values.back().c_str()});
            }

            GalaxyHttpResponse c_resp;
            c_resp.statusCode = r.statusCode;
            c_resp.headers = c_headers.empty() ? nullptr : c_headers.data();
            c_resp.headerCount = static_cast<int32_t>(c_headers.size());
            c_resp.body = r.body.empty() ? nullptr : r.body.data();
            c_resp.bodyLen = static_cast<int32_t>(r.body.size());
            c_resp.error = err_str.c_str();

            c_cb(&c_resp, ud);
        };
    }

    g_service->httpRequest(cpp_req, std::move(cpp_callback));
}

// ---- Account management (global strand only) ----

static void thunk_deleteAccount(int32_t playerId) {
    g_service->deleteAccount(playerId);
}

static char* thunk_exportAccount(int32_t playerId) {
    auto data = g_service->exportAccount(playerId);
    return dup_string_to_c(data);
}

static int32_t thunk_changePassword(int32_t playerId, const char* oldPassword,
                                    const char* newPassword) {
    return g_service->changePassword(playerId,
                                     std::string(oldPassword ? oldPassword : ""),
                                     std::string(newPassword ? newPassword : ""));
}

// ---- Wallet ledger (global strand only, sync DB read) ----

// Helper: serialize a vector<LedgerEntry> into a GalaxyBuffer (struct-array
// layout: [ int32_t count ][ count GalaxyLedgerEntry ][ string backing ]).
static GalaxyBuffer serialize_ledger_entries(const std::vector<LedgerEntry>& entries) {
    GalaxyBuffer b;
    if (entries.empty()) {
        b.data = nullptr;
        b.length = 0;
        return b;
    }
    const size_t count = entries.size();
    size_t struct_size = sizeof(GalaxyLedgerEntry) * count;
    size_t str_total = 0;
    for (const auto& e : entries) {
        str_total += e.currency.size() + 1;
        str_total += e.metadata.size() + 1;
    }
    size_t total = sizeof(int32_t) + struct_size + str_total;
    b.data = static_cast<uint8_t*>(galaxy_malloc_impl(total));
    if (!b.data) { b.length = 0; return b; }
    b.length = static_cast<int32_t>(total);

    *reinterpret_cast<int32_t*>(b.data) = static_cast<int32_t>(count);
    auto* structs = reinterpret_cast<GalaxyLedgerEntry*>(b.data + sizeof(int32_t));
    uint8_t* str_ptr = b.data + sizeof(int32_t) + struct_size;

    for (size_t i = 0; i < count; ++i) {
        const auto& e = entries[i];
        auto& g = structs[i];
        g.id = e.id;
        g.playerId = e.playerId;
        g.amount = e.amount;
        g.timestamp = e.timestamp;

        std::memcpy(str_ptr, e.currency.c_str(), e.currency.size() + 1);
        g.currency = reinterpret_cast<const char*>(str_ptr);
        str_ptr += e.currency.size() + 1;

        std::memcpy(str_ptr, e.metadata.c_str(), e.metadata.size() + 1);
        g.metadata = reinterpret_cast<const char*>(str_ptr);
        str_ptr += e.metadata.size() + 1;
    }
    return b;
}

static GalaxyBuffer thunk_getWalletLedger(int32_t playerId, int32_t limit, int64_t cursor) {
    auto entries = g_service->getWalletLedger(playerId, limit, cursor);
    return serialize_ledger_entries(entries);
}

// ---- Room signal (global strand only) ----

static int32_t thunk_sendRoomSignal(int32_t roomId, const char* signalData) {
    return g_service->sendRoomSignal(roomId, std::string(signalData)) ? 1 : 0;
}

// ---- Utility functions (pure functions, any strand) ----

static char* thunk_generateUuid(void) {
    auto uuid = g_service->generateUuid();
    return dup_string_to_c(uuid);
}

static int64_t thunk_getNextCronTime(const char* cronExpr, int64_t fromTimestamp) {
    return g_service->getNextCronTime(std::string(cronExpr), fromTimestamp);
}

static char* thunk_base64Encode(const uint8_t* data, int32_t dataLen) {
    std::vector<uint8_t> v(data, data + dataLen);
    auto encoded = g_service->base64Encode(v);
    return dup_string_to_c(encoded);
}

static GalaxyBuffer thunk_base64Decode(const char* str) {
    auto decoded = g_service->base64Decode(std::string(str));
    return dup_buffer(decoded);
}

static char* thunk_sha256Hash(const char* input) {
    auto hash = g_service->sha256Hash(std::string(input));
    return dup_string_to_c(hash);
}

// ---- Reserved for future API-subset extension ----

static void* thunk_get_api(const char* /*name*/) {
    // Reserved (section 6.7 contract 6). Plugins MUST NOT call this.
    return nullptr;
}

// ---- Serialization helpers (section 4.3) ----
//
// decode_message returns an opaque handle to a framework-owned protobuf
// MessageLite (a shared_ptr kept alive by the registry). Handles are tracked
// in a thread-local registry so the framework can auto-release any handle the
// plugin forgot to destroy when the message-processing callback returns
// (section 4.3 auto-fallback). The BusinessHandler / onRpcRequest /
// onBeforeMessage / onAfterMessage wrappers install a DecodedHandleScope that
// clears the registry on exit.

static std::vector<std::shared_ptr<google::protobuf::MessageLite>>&
decoded_handle_registry() {
    thread_local std::vector<std::shared_ptr<google::protobuf::MessageLite>> reg;
    return reg;
}

// RAII guard: on destruction, releases all decoded handles still alive on
// this thread (section 4.3 auto-fallback). Installed at the entry of every
// message-processing callback that may invoke decode_message.
struct DecodedHandleScope {
    ~DecodedHandleScope() { decoded_handle_registry().clear(); }
};

static void* thunk_decode_message(int32_t msgId, const char* protoName,
                                   const uint8_t* data, int32_t dataLen) {
    if (!g_service) return nullptr;
    std::vector<uint8_t> v;
    if (data && dataLen > 0) {
        v.assign(data, data + dataLen);
    }
    // protoName is forwarded to IGalaxyService::decodeMessage for future
    // name-based lookup (currently unused — MessageFactory looks up by msgId).
    auto msg = g_service->decodeMessage(msgId,
        protoName ? std::string(protoName) : std::string{}, v);
    if (!msg) return nullptr;
    void* raw = msg.get();
    decoded_handle_registry().push_back(std::move(msg));
    return raw;
}

static int32_t thunk_encode_message(const char* /*protoName*/, void* handle,
                                      GalaxyBuffer* outBuf) {
    if (!handle || !outBuf || !g_service) return 0;
    google::protobuf::MessageLite* msg = nullptr;
    auto& reg = decoded_handle_registry();
    for (auto& sp : reg) {
        if (sp.get() == handle) { msg = sp.get(); break; }
    }
    if (!msg) return 0;  // unknown / already-destroyed handle
    auto bytes = g_service->encodeMessage(std::string{}, *msg);
    *outBuf = dup_buffer(bytes);
    return 1;
}

static void thunk_destroy_decoded_message(void* handle) {
    if (!handle) return;
    auto& reg = decoded_handle_registry();
    for (auto it = reg.begin(); it != reg.end(); ++it) {
        if (it->get() == handle) {
            reg.erase(it);
            return;
        }
    }
    // Not found: already destroyed or foreign handle. No-op (defensive).
}

// ---------------------------------------------------------------------------
// Mandatory hook names for validation
// ---------------------------------------------------------------------------
struct HookCheck {
    const char* name;
    const void* fn_ptr;
};

static void validate_mandatory_hooks(const GalaxyHooks* hooks) {
    if (!hooks) {
        throw std::runtime_error("galaxy_plugin_init returned NULL hooks");
    }
    // All hooks except onChatMessage, onBeforeMessage, onAfterMessage are mandatory
    HookCheck checks[] = {
        {"onVersionCheck",          reinterpret_cast<const void*>(hooks->onVersionCheck)},
        {"onPlayerRegistered",      reinterpret_cast<const void*>(hooks->onPlayerRegistered)},
        {"onDeviceAuth",            reinterpret_cast<const void*>(hooks->onDeviceAuth)},
        {"onCustomAuth",            reinterpret_cast<const void*>(hooks->onCustomAuth)},
        {"onPlayerLoaded",          reinterpret_cast<const void*>(hooks->onPlayerLoaded)},
        {"onPlayerSave",            reinterpret_cast<const void*>(hooks->onPlayerSave)},
        {"onBeforeRoomCreate",      reinterpret_cast<const void*>(hooks->onBeforeRoomCreate)},
        {"onRoomCreated",           reinterpret_cast<const void*>(hooks->onRoomCreated)},
        {"onRoomDestroyed",         reinterpret_cast<const void*>(hooks->onRoomDestroyed)},
        {"onBeforePlayerEnterRoom", reinterpret_cast<const void*>(hooks->onBeforePlayerEnterRoom)},
        {"onPlayerEnterRoom",       reinterpret_cast<const void*>(hooks->onPlayerEnterRoom)},
        {"onBeforePlayerLeaveRoom", reinterpret_cast<const void*>(hooks->onBeforePlayerLeaveRoom)},
        {"onPlayerLeaveRoom",       reinterpret_cast<const void*>(hooks->onPlayerLeaveRoom)},
        {"onPlayerKicked",          reinterpret_cast<const void*>(hooks->onPlayerKicked)},
        {"onRoomOwnerChanged",      reinterpret_cast<const void*>(hooks->onRoomOwnerChanged)},
        {"onPlayerReadyChanged",    reinterpret_cast<const void*>(hooks->onPlayerReadyChanged)},
        {"onBeforeGameStart",       reinterpret_cast<const void*>(hooks->onBeforeGameStart)},
        {"onGameStart",             reinterpret_cast<const void*>(hooks->onGameStart)},
        {"onGameEnd",               reinterpret_cast<const void*>(hooks->onGameEnd)},
        {"onPlayerDisconnected",    reinterpret_cast<const void*>(hooks->onPlayerDisconnected)},
        {"onPlayerReconnected",     reinterpret_cast<const void*>(hooks->onPlayerReconnected)},
        {"onTimer",                 reinterpret_cast<const void*>(hooks->onTimer)},
        {"onCronJob",               reinterpret_cast<const void*>(hooks->onCronJob)},
        {"onMatchEnqueued",         reinterpret_cast<const void*>(hooks->onMatchEnqueued)},
        {"onMatchRequest",          reinterpret_cast<const void*>(hooks->onMatchRequest)},
        {"onMatchCriteriaExpand",   reinterpret_cast<const void*>(hooks->onMatchCriteriaExpand)},
        {"onMatchCanceled",         reinterpret_cast<const void*>(hooks->onMatchCanceled)},
        {"onMatchSuccess",          reinterpret_cast<const void*>(hooks->onMatchSuccess)},
        {"onServerShutdown",        reinterpret_cast<const void*>(hooks->onServerShutdown)},
        {"onTournamentEnded",       reinterpret_cast<const void*>(hooks->onTournamentEnded)},
        {"onLeaderboardReset",      reinterpret_cast<const void*>(hooks->onLeaderboardReset)},
        {"onPurchaseItem",          reinterpret_cast<const void*>(hooks->onPurchaseItem)},
        {"onRoomSignal",            reinterpret_cast<const void*>(hooks->onRoomSignal)},
        {"onRpcRequest",            reinterpret_cast<const void*>(hooks->onRpcRequest)},
    };
    for (const auto& c : checks) {
        if (!c.fn_ptr) {
            throw std::runtime_error(
                std::string("mandatory plugin hook '") + c.name + "' is NULL");
        }
    }
}

// ---------------------------------------------------------------------------
// CppHost constructor / destructor
// ---------------------------------------------------------------------------

CppHost::CppHost(IGalaxyService& service, const std::string& plugin_path)
    : impl_(std::make_unique<Impl>(service)) {
    g_service = &service;
    g_owned = &impl_->owned;

    // GalaxyServiceImpl provides register_handler / register_rpc (these are
    // not on the IGalaxyService base interface). The service passed in is
    // always a GalaxyServiceImpl at bootstrap (section 6.1 / step 7).
    g_service_impl = dynamic_cast<GalaxyServiceImpl*>(&service);
    if (!g_service_impl) {
        throw std::runtime_error(
            "CppHost requires a GalaxyServiceImpl instance (got a different "
            "IGalaxyService implementation)");
    }

    // Handler vector for register_handler thunk (vector preserves duplicates)
    static std::vector<std::pair<uint16_t, GalaxyBusinessHandler>> handlers;
    handlers.clear();
    g_handlers = &handlers;

    // 1. Load plugin
    impl_->plugin_handle = core::platform::load_dynamic_library(plugin_path);
    if (!impl_->plugin_handle) {
        throw std::runtime_error(
            "failed to load plugin '" + plugin_path + "': " +
            core::platform::last_dynamic_library_error());
    }

    // 2. Resolve entry symbols
    impl_->init_fn = reinterpret_cast<GalaxyPluginInitFn>(
        core::platform::resolve_dynamic_symbol(impl_->plugin_handle, "galaxy_plugin_init"));
    impl_->shutdown_fn = reinterpret_cast<GalaxyPluginShutdownFn>(
        core::platform::resolve_dynamic_symbol(impl_->plugin_handle, "galaxy_plugin_shutdown"));
    if (!impl_->init_fn || !impl_->shutdown_fn) {
        throw std::runtime_error(
            "plugin '" + plugin_path +
            "' missing galaxy_plugin_init/galaxy_plugin_shutdown exports");
    }

    // 3. Build GalaxyAPI table
    GalaxyAPI& api = impl_->api;
    std::memset(&api, 0, sizeof(api));

    api.abiVersionMajor = GALAXY_ABI_VERSION_MAJOR;
    api.abiVersionMinor = GALAXY_ABI_VERSION_MINOR;
    api.galaxy_malloc = &galaxy_malloc_impl;
    api.galaxy_free = &galaxy_free_impl;
    api.register_handler = &thunk_register_handler;
    api.register_rpc = &thunk_register_rpc;

    // Basic communication
    api.sendMessage = &thunk_sendMessage;
    api.broadcastRoom = &thunk_broadcastRoom;
    api.broadcastRoomExclude = &thunk_broadcastRoomExclude;
    api.broadcastRoomList = &thunk_broadcastRoomList;
    api.broadcastGlobal = &thunk_broadcastGlobal;

    // Timers
    api.startTimer = &thunk_startTimer;
    api.cancelTimer = &thunk_cancelTimer;
    api.scheduleCronJob = &thunk_scheduleCronJob;
    api.cancelCronJob = &thunk_cancelCronJob;

    // Room control
    api.endGame = &thunk_endGame;
    api.startGame = &thunk_startGame;
    api.kickPlayerFromRoom = &thunk_kickPlayerFromRoom;
    api.dismissRoom = &thunk_dismissRoom;
    api.lockRoom = &thunk_lockRoom;
    api.unlockRoom = &thunk_unlockRoom;
    api.setRoomMetadata = &thunk_setRoomMetadata;
    api.setRoomLabel = &thunk_setRoomLabel;
    api.isPlayerConnectedInRoom = &thunk_isPlayerConnectedInRoom;
    api.disconnectPlayer = &thunk_disconnectPlayer;

    // Match control
    api.cancelMatch = &thunk_cancelMatch;
    api.getMatchQueueSize = &thunk_getMatchQueueSize;

    // Leaderboard
    api.createLeaderboard = &thunk_createLeaderboard;
    api.deleteLeaderboard = &thunk_deleteLeaderboard;
    api.incrementScore = &thunk_incrementScore;
    api.updateScore = &thunk_updateScore;
    api.getScore = &thunk_getScore;
    api.getRank = &thunk_getRank;
    api.getTopPlayers = &thunk_getTopPlayers;
    api.getSurroundingPlayers = &thunk_getSurroundingPlayers;
    api.getLeaderboardPage = &thunk_getLeaderboardPage;
    api.getScoresBatch = &thunk_getScoresBatch;
    api.getRanksBatch = &thunk_getRanksBatch;
    api.getLeaderboardSize = &thunk_getLeaderboardSize;
    api.listLeaderboards = &thunk_listLeaderboards;
    api.removePlayerFromLeaderboard = &thunk_removePlayerFromLeaderboard;
    api.clearLeaderboard = &thunk_clearLeaderboard;
    api.saveLeaderboardSnapshot = &thunk_saveLeaderboardSnapshot;

    // Room info queries
    api.getRoomPlayers = &thunk_getRoomPlayers;
    api.getRoomOwner = &thunk_getRoomOwner;
    api.getRoomPlayerCount = &thunk_getRoomPlayerCount;
    api.getRoomMetadata = &thunk_getRoomMetadata;
    api.getRoomLabel = &thunk_getRoomLabel;
    api.getRoomList = &thunk_getRoomList;

    // Player info queries
    api.getPlayerRoomId = &thunk_getPlayerRoomId;
    api.getPlayerIp = &thunk_getPlayerIp;
    api.isPlayerOnline = &thunk_isPlayerOnline;
    api.getServerTime = &thunk_getServerTime;

    // Player data management
    api.markDirty = &thunk_markDirty;
    api.savePlayerData = &thunk_savePlayerData;
    api.batchSavePlayers = &thunk_batchSavePlayers;

    // Player profile
    api.updateProfile = &thunk_updateProfile;
    api.getPlayerProfile = &thunk_getPlayerProfile;

    // Currency wallet
    api.getWallet = &thunk_getWallet;
    api.updateWallet = &thunk_updateWallet;
    api.batchUpdateWallet = &thunk_batchUpdateWallet;
    api.purchaseItem = &thunk_purchaseItem;

    // Session management
    api.getActiveSessions = &thunk_getActiveSessions;
    api.revokeSession = &thunk_revokeSession;

    // Notification system
    api.sendNotification = &thunk_sendNotification;
    api.sendNotificationBatch = &thunk_sendNotificationBatch;
    api.getNotifications = &thunk_getNotifications;
    api.markNotificationsRead = &thunk_markNotificationsRead;
    api.deleteNotifications = &thunk_deleteNotifications;

    // Chat channels
    api.joinChannel = &thunk_joinChannel;
    api.leaveChannel = &thunk_leaveChannel;
    api.sendChannelMessage = &thunk_sendChannelMessage;
    api.getChannelHistory = &thunk_getChannelHistory;

    // Tournament
    api.createTournament = &thunk_createTournament;
    api.cancelTournament = &thunk_cancelTournament;
    api.joinTournament = &thunk_joinTournament;
    api.submitTournamentScore = &thunk_submitTournamentScore;
    api.getTournamentInfo = &thunk_getTournamentInfo;
    api.getTournamentList = &thunk_getTournamentList;

    // Storage engine
    api.writeStorageObject = &thunk_writeStorageObject;
    api.readStorageObject = &thunk_readStorageObject;
    api.readStorageObjects = &thunk_readStorageObjects;
    api.listStorageObjects = &thunk_listStorageObjects;
    api.deleteStorageObject = &thunk_deleteStorageObject;
    api.deleteStorageObjects = &thunk_deleteStorageObjects;

    // Logging
    api.log = &thunk_log;
    api.would_log = &thunk_would_log;
    api.parse_level = &thunk_parse_level;

    // HTTP request
    api.httpRequest = &thunk_httpRequest;

    // Account management
    api.deleteAccount = &thunk_deleteAccount;
    api.exportAccount = &thunk_exportAccount;
    api.changePassword = &thunk_changePassword;

    // Wallet ledger
    api.getWalletLedger = &thunk_getWalletLedger;

    // Room signal
    api.sendRoomSignal = &thunk_sendRoomSignal;

    // Utility functions
    api.generateUuid = &thunk_generateUuid;
    api.getNextCronTime = &thunk_getNextCronTime;
    api.base64Encode = &thunk_base64Encode;
    api.base64Decode = &thunk_base64Decode;
    api.sha256Hash = &thunk_sha256Hash;

    // Reserved
    api.get_api = &thunk_get_api;

    // Serialization helpers (section 4.3)
    api.decode_message = &thunk_decode_message;
    api.encode_message = &thunk_encode_message;
    api.destroy_decoded_message = &thunk_destroy_decoded_message;

    // 4. Call galaxy_plugin_init
    impl_->hooks = impl_->init_fn(&api, GALAXY_ABI_VERSION_MAJOR,
                                    GALAXY_ABI_VERSION_MINOR);
    if (!impl_->hooks) {
        throw std::runtime_error("galaxy_plugin_init returned NULL hooks");
    }

    // 5. Validate mandatory hooks
    validate_mandatory_hooks(impl_->hooks);

    // 6. Register all plugin handlers with the service
    // The thunk_register_handler stored the C function pointers in g_handlers.
    // Now we wrap each one in a BusinessHandler lambda and register it.
    for (const auto& entry : *g_handlers) {
        const uint16_t msg_id = entry.first;
        const GalaxyBusinessHandler handler_fn = entry.second;
        BusinessHandler cpp_handler = [handler_fn](const RuntimeContext& ctx, int playerId,
                                                     const std::vector<uint8_t>& data)
                                                     -> std::vector<uint8_t> {
            // Section 4.3: any decode_message handle the plugin allocates and
            // forgets to destroy is auto-released when this callback returns.
            DecodedHandleScope handle_scope;
            auto g_ctx = make_galaxy_ctx(ctx);
            GalaxyBuffer buf = handler_fn(&g_ctx, playerId,
                                           data.empty() ? nullptr : data.data(),
                                           static_cast<int32_t>(data.size()));
            std::vector<uint8_t> result;
            if (buf.data) {
                if (buf.length > 0) {
                    result.assign(buf.data, buf.data + buf.length);
                }
                galaxy_free_impl(buf.data);  // free even on length==0 (BUG-2 fix)
            }
            return result;
        };
        g_service_impl->register_handler(msg_id, std::move(cpp_handler));
    }

    // Clear the temporary handler vector — no more registrations expected
    g_handlers->clear();

    LOG_INFO("host") << "plugin loaded successfully from '" << plugin_path << "'";
}

CppHost::~CppHost() {
    if (impl_->shutdown_fn) {
        impl_->shutdown_fn();
    }
    if (impl_->plugin_handle) {
        core::platform::unload_dynamic_library(impl_->plugin_handle);
    }
    g_service = nullptr;
    g_service_impl = nullptr;
    g_owned = nullptr;
    g_handlers = nullptr;
}

// ---------------------------------------------------------------------------
// IGameLogicHost hook implementations
// Each hook builds a GalaxyRuntimeContext, calls the corresponding plugin
// function pointer, and marshals the return value.
// ---------------------------------------------------------------------------

bool CppHost::onVersionCheck(const RuntimeContext& ctx, const std::string& clientVersion) {
    auto g = make_galaxy_ctx(ctx);
    return impl_->hooks->onVersionCheck(&g, clientVersion.c_str()) != 0;
}

void CppHost::onPlayerRegistered(const RuntimeContext& ctx, int playerId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerRegistered(&g, playerId);
}

void CppHost::onDeviceAuth(const RuntimeContext& ctx, const std::string& deviceId,
                            int playerId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onDeviceAuth(&g, deviceId.c_str(), playerId);
}

void CppHost::onCustomAuth(const RuntimeContext& ctx, const std::string& customId,
                            int playerId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onCustomAuth(&g, customId.c_str(), playerId);
}

void CppHost::onPlayerLoaded(const RuntimeContext& ctx, int playerId,
                              const std::vector<uint8_t>& data) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerLoaded(&g, playerId,
                                   data.empty() ? nullptr : data.data(),
                                   static_cast<int32_t>(data.size()));
}

std::vector<uint8_t> CppHost::onPlayerSave(const RuntimeContext& ctx, int playerId) {
    auto g = make_galaxy_ctx(ctx);
    GalaxyBuffer buf = impl_->hooks->onPlayerSave(&g, playerId);
    std::vector<uint8_t> result;
    if (buf.data) {
        if (buf.length > 0) {
            result.assign(buf.data, buf.data + buf.length);
        }
        galaxy_free_impl(buf.data);  // free even on length==0 (BUG-2 fix)
    }
    return result;
}

bool CppHost::onBeforeRoomCreate(const RuntimeContext& ctx, int creatorId,
                                  const std::string& category, int maxPlayers,
                                  bool encrypted,
                                  const std::vector<uint8_t>& metadata,
                                  const std::string& label) {
    auto g = make_galaxy_ctx(ctx);
    return impl_->hooks->onBeforeRoomCreate(&g, creatorId, category.c_str(),
                                              maxPlayers,
                                              encrypted ? 1 : 0,
                                              metadata.empty() ? nullptr : metadata.data(),
                                              static_cast<int32_t>(metadata.size()),
                                              label.c_str()) != 0;
}

void CppHost::onRoomCreated(const RuntimeContext& ctx, int roomId,
                              const std::string& category, int maxPlayers,
                              const std::vector<uint8_t>& metadata,
                              const std::string& label) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onRoomCreated(&g, roomId, category.c_str(), maxPlayers,
                                  metadata.empty() ? nullptr : metadata.data(),
                                  static_cast<int32_t>(metadata.size()),
                                  label.c_str());
}

void CppHost::onRoomDestroyed(const RuntimeContext& ctx, int roomId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onRoomDestroyed(&g, roomId);
}

bool CppHost::onBeforePlayerEnterRoom(const RuntimeContext& ctx, int roomId,
                                       int playerId) {
    auto g = make_galaxy_ctx(ctx);
    return impl_->hooks->onBeforePlayerEnterRoom(&g, roomId, playerId) != 0;
}

void CppHost::onPlayerEnterRoom(const RuntimeContext& ctx, int roomId,
                                 int playerId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerEnterRoom(&g, roomId, playerId);
}

bool CppHost::onBeforePlayerLeaveRoom(const RuntimeContext& ctx, int roomId,
                                       int playerId, bool kicked) {
    auto g = make_galaxy_ctx(ctx);
    return impl_->hooks->onBeforePlayerLeaveRoom(&g, roomId, playerId,
                                                   kicked ? 1 : 0) != 0;
}

void CppHost::onPlayerLeaveRoom(const RuntimeContext& ctx, int roomId,
                                 int playerId, bool kicked) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerLeaveRoom(&g, roomId, playerId, kicked ? 1 : 0);
}

void CppHost::onPlayerKicked(const RuntimeContext& ctx, int roomId, int playerId,
                              int kickerId, int reason) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerKicked(&g, roomId, playerId, kickerId, reason);
}

void CppHost::onRoomOwnerChanged(const RuntimeContext& ctx, int roomId,
                                  int newOwnerId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onRoomOwnerChanged(&g, roomId, newOwnerId);
}

void CppHost::onPlayerReadyChanged(const RuntimeContext& ctx, int roomId,
                                    int playerId, bool isReady) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerReadyChanged(&g, roomId, playerId, isReady ? 1 : 0);
}

bool CppHost::onBeforeGameStart(const RuntimeContext& ctx, int roomId,
                                 const std::vector<int>& playerIds) {
    auto g = make_galaxy_ctx(ctx);
    return impl_->hooks->onBeforeGameStart(&g, roomId,
                                             playerIds.empty() ? nullptr : playerIds.data(),
                                             static_cast<int32_t>(playerIds.size())) != 0;
}

void CppHost::onGameStart(const RuntimeContext& ctx, int roomId,
                            const std::vector<int>& playerIds) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onGameStart(&g, roomId,
                                playerIds.empty() ? nullptr : playerIds.data(),
                                static_cast<int32_t>(playerIds.size()));
}

void CppHost::onGameEnd(const RuntimeContext& ctx, int roomId,
                          const std::vector<uint8_t>& resultData) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onGameEnd(&g, roomId,
                              resultData.empty() ? nullptr : resultData.data(),
                              static_cast<int32_t>(resultData.size()));
}

void CppHost::onPlayerDisconnected(const RuntimeContext& ctx, int playerId,
                                    int roomId, bool intentional) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerDisconnected(&g, playerId, roomId, intentional ? 1 : 0);
}

void CppHost::onPlayerReconnected(const RuntimeContext& ctx, int playerId,
                                   int roomId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onPlayerReconnected(&g, playerId, roomId);
}

void CppHost::onTimer(const RuntimeContext& ctx, uint64_t timerId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onTimer(&g, timerId);
}

void CppHost::onCronJob(const RuntimeContext& ctx, uint64_t jobId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onCronJob(&g, jobId);
}

void CppHost::onMatchEnqueued(const RuntimeContext& ctx, int playerId,
                               int requiredPlayers,
                               const std::vector<uint8_t>& userMatchData,
                               const std::string& matchCriteria) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onMatchEnqueued(&g, playerId, requiredPlayers,
                                    userMatchData.empty() ? nullptr : userMatchData.data(),
                                    static_cast<int32_t>(userMatchData.size()),
                                    matchCriteria.c_str());
}

std::vector<int> CppHost::onMatchRequest(const RuntimeContext& ctx,
                                          const std::vector<MatchEntrySummary>& entries,
                                          int requiredPlayers) {
    auto g = make_galaxy_ctx(ctx);

    // Build a heap array of GalaxyMatchEntry. Each entry's userMatchData
    // and matchCriteria must remain valid for the duration of the call.
    // We use galaxy_malloc for the array itself so we can free it after.
    auto entry_count = static_cast<int32_t>(entries.size());
    auto* c_entries = static_cast<GalaxyMatchEntry*>(
        entry_count > 0 ? galaxy_malloc_impl(sizeof(GalaxyMatchEntry) * entry_count)
                        : nullptr);
    // OOM guard (item 50): if allocation failed, return an empty result so the
    // matchmaker treats this round as "no match" rather than dereferencing null.
    if (entry_count > 0 && !c_entries) {
        return {};
    }

    for (int32_t i = 0; i < entry_count; ++i) {
        const auto& e = entries[static_cast<size_t>(i)];
        c_entries[i].playerId = e.playerId;
        c_entries[i].requiredPlayers = e.requiredPlayers;
        c_entries[i].enterTime = e.enterTime;
        c_entries[i].userMatchData = e.userMatchData.empty() ? nullptr : e.userMatchData.data();
        c_entries[i].userMatchDataLen = static_cast<int32_t>(e.userMatchData.size());
        c_entries[i].matchCriteria = e.matchCriteria.c_str();
    }

    GalaxyBuffer buf = impl_->hooks->onMatchRequest(&g, c_entries, entry_count,
                                                      requiredPlayers);

    // Free the entries array
    if (c_entries) {
        galaxy_free_impl(c_entries);
    }

    // Convert GalaxyBuffer of int32_t values to std::vector<int>
    std::vector<int> result;
    if (buf.data) {
        if (buf.length > 0) {
            auto count = static_cast<size_t>(buf.length) / sizeof(int32_t);
            auto* int_ptr = reinterpret_cast<const int32_t*>(buf.data);
            result.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                result.push_back(static_cast<int>(int_ptr[i]));
            }
        }
        galaxy_free_impl(buf.data);  // free even on length==0 (BUG-2 fix)
    }
    return result;
}

std::string CppHost::onMatchCriteriaExpand(const RuntimeContext& ctx,
                                             const std::string& currentCriteria,
                                             int round) {
    auto g = make_galaxy_ctx(ctx);
    char* result = impl_->hooks->onMatchCriteriaExpand(&g, currentCriteria.c_str(),
                                                         round);
    std::string s;
    if (result) {
        s = result;
        galaxy_free_impl(result);
    }
    return s;
}

void CppHost::onMatchCanceled(const RuntimeContext& ctx, int playerId, int reason) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onMatchCanceled(&g, playerId, reason);
}

void CppHost::onMatchSuccess(const RuntimeContext& ctx,
                              const std::vector<int>& playerIds) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onMatchSuccess(&g,
                                   playerIds.empty() ? nullptr : playerIds.data(),
                                   static_cast<int32_t>(playerIds.size()));
}

void CppHost::onServerShutdown(const RuntimeContext& ctx) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onServerShutdown(&g);
}

std::string CppHost::onChatMessage(const RuntimeContext& ctx, int playerId,
                                    const std::string& channelId,
                                    const std::string& message) {
    // Optional hook: default is pass-through
    if (!impl_->hooks->onChatMessage) {
        return message;
    }
    auto g = make_galaxy_ctx(ctx);
    char* result = impl_->hooks->onChatMessage(&g, playerId,
                                                 channelId.c_str(),
                                                 message.c_str());
    std::string s;
    if (result) {
        s = result;
        galaxy_free_impl(result);
    }
    return s;
}

void CppHost::onTournamentEnded(const RuntimeContext& ctx,
                                 const std::string& tournamentId) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onTournamentEnded(&g, tournamentId.c_str());
}

void CppHost::onLeaderboardReset(const RuntimeContext& ctx,
                                  const std::string& name) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onLeaderboardReset(&g, name.c_str());
}

bool CppHost::onPurchaseItem(const RuntimeContext& ctx, int playerId,
                              const std::string& itemId, int64_t price,
                              const std::string& currency) {
    auto g = make_galaxy_ctx(ctx);
    return impl_->hooks->onPurchaseItem(&g, playerId, itemId.c_str(),
                                          price, currency.c_str()) != 0;
}

void CppHost::onRoomSignal(const RuntimeContext& ctx, int roomId,
                            const std::string& signalData) {
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onRoomSignal(&g, roomId, signalData.c_str());
}

std::vector<uint8_t> CppHost::onRpcRequest(const RuntimeContext& ctx, int playerId,
                                             const std::string& rpcId,
                                             const std::vector<uint8_t>& payload) {
    // Section 4.3: auto-release any decode_message handle the plugin leaks.
    DecodedHandleScope handle_scope;
    auto g = make_galaxy_ctx(ctx);
    GalaxyBuffer buf = impl_->hooks->onRpcRequest(&g, playerId, rpcId.c_str(),
                                                    payload.empty() ? nullptr : payload.data(),
                                                    static_cast<int32_t>(payload.size()));
    std::vector<uint8_t> result;
    if (buf.data) {
        if (buf.length > 0) {
            result.assign(buf.data, buf.data + buf.length);
        }
        galaxy_free_impl(buf.data);  // free even on length==0 (BUG-2 fix)
    }
    return result;
}

std::vector<uint8_t> CppHost::onBeforeMessage(const RuntimeContext& ctx, int playerId,
                                               int msgId,
                                               const std::vector<uint8_t>& data) {
    // Optional hook: default is pass-through
    if (!impl_->hooks->onBeforeMessage) {
        return data;
    }
    // Section 4.3: auto-release any decode_message handle the plugin leaks.
    DecodedHandleScope handle_scope;
    auto g = make_galaxy_ctx(ctx);
    GalaxyBuffer buf = impl_->hooks->onBeforeMessage(&g, playerId, msgId,
                                                       data.empty() ? nullptr : data.data(),
                                                       static_cast<int32_t>(data.size()));
    std::vector<uint8_t> result;
    if (buf.data) {
        if (buf.length > 0) {
            result.assign(buf.data, buf.data + buf.length);
        }
        galaxy_free_impl(buf.data);  // free even on length==0 (BUG-2 fix)
    }
    // If the plugin returned NULL data, it means "intercept" (error code 3).
    // Return empty vector to signal interception.
    return result;
}

void CppHost::onAfterMessage(const RuntimeContext& ctx, int playerId, int msgId,
                              const std::vector<uint8_t>& requestData,
                              const std::vector<uint8_t>& responseData) {
    // Optional hook: default is no-op
    if (!impl_->hooks->onAfterMessage) {
        return;
    }
    // Section 4.3: auto-release any decode_message handle the plugin leaks.
    DecodedHandleScope handle_scope;
    auto g = make_galaxy_ctx(ctx);
    impl_->hooks->onAfterMessage(&g, playerId, msgId,
                                   requestData.empty() ? nullptr : requestData.data(),
                                   static_cast<int32_t>(requestData.size()),
                                   responseData.empty() ? nullptr : responseData.data(),
                                   static_cast<int32_t>(responseData.size()));
}

}  // namespace galaxy
