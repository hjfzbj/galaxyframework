// host/cpp_host/cpp_host.hpp
//
// C++ plugin host (sections 6.4 / 6.7 of server_design.md).
//
// CppHost implements IGameLogicHost by delegating every hook to a
// dynamically-loaded C plugin (.so / .dll). The plugin exports
// `galaxy_plugin_init` (returns a GalaxyHooks table of C function pointers)
// and `galaxy_plugin_shutdown` (cleanup). At load time CppHost:
//   1. Builds a GalaxyAPI function table that wraps the IGalaxyService
//      methods into C-ABI thunks (each thunk marshals C types to/from C++
//      std::string / std::vector and calls the corresponding service method).
//   2. Calls galaxy_plugin_init, passing the GalaxyAPI table. The plugin
//      registers business handlers via api->register_handler and returns
//      its GalaxyHooks table.
//   3. CppHost validates that every mandatory hook is non-NULL.
//   4. Each IGameLogicHost virtual method on CppHost forwards to the
//      corresponding hook function pointer, marshaling C++ types to the C
//      structs in galaxy_plugin.h.
//
// Memory ownership (section 6.7 contract 2): hooks that return GalaxyBuffer
// or char* allocate via galaxy_malloc (backed by galaxy_malloc_impl); CppHost
// copies the data into a C++ container and frees the plugin-allocated memory
// via galaxy_free_impl immediately after copying. This keeps ownership
// transfer short-lived and prevents the plugin's allocator from leaking
// across the boundary.
//
// Threading (section 6.1 / 6.2): CppHost adds no synchronisation of its own.
// It trusts the caller to invoke each hook on the strand documented in
// IGameLogicHost.h. The GalaxyAPI thunks similarly assume the plugin calls
// each API on the correct strand (the strand contracts are documented in
// galaxy_plugin.h). The plugin is responsible for its own thread safety
// when it caches data across hooks.
//
// Lifetime: CppHost is constructed once at bootstrap (step 7) and destroyed
// at shutdown. The IGalaxyService reference passed to the constructor must
// outlive CppHost. The plugin shared library is unloaded in the destructor
// after galaxy_plugin_shutdown is called.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "galaxy/IGameLogicHost.h"
#include "galaxy/IGalaxyService.h"

// Forward declarations from galaxy_plugin.h (avoid pulling the C header into
// this public header; the implementation includes it).
extern "C" {
struct GalaxyAPI;
struct GalaxyHooks;
}

namespace galaxy {

// CppHost: the C plugin host implementation of IGameLogicHost.
class CppHost : public IGameLogicHost {
public:
    // Construct the host. `service` must outlive CppHost (section 6.1: the
    // framework holds a single IGalaxyService for the entire server lifetime).
    // `plugin_path` is the filesystem path to the plugin shared library.
    // Construction loads the plugin, builds the GalaxyAPI table, calls
    // galaxy_plugin_init, and validates the returned hooks. On any failure
    // it throws std::runtime_error with a descriptive message; the bootstrap
    // layer treats this as a fatal startup error.
    explicit CppHost(IGalaxyService& service, const std::string& plugin_path);

    // Calls galaxy_plugin_shutdown and unloads the plugin.
    ~CppHost() override;

    CppHost(const CppHost&) = delete;
    CppHost& operator=(const CppHost&) = delete;
    CppHost(CppHost&&) = delete;
    CppHost& operator=(CppHost&&) = delete;

    // ---- IGameLogicHost hooks ----
    // Every hook forwards to the corresponding plugin function pointer,
    // marshaling C++ types to the C structs. See IGameLogicHost.h for the
    // per-hook strand contract and semantics.
    bool onVersionCheck(const RuntimeContext& ctx,
                        const std::string& clientVersion) override;
    void onPlayerRegistered(const RuntimeContext& ctx, int playerId) override;
    void onDeviceAuth(const RuntimeContext& ctx, const std::string& deviceId,
                      int playerId) override;
    void onCustomAuth(const RuntimeContext& ctx, const std::string& customId,
                      int playerId) override;
    void onPlayerLoaded(const RuntimeContext& ctx, int playerId,
                        const std::vector<uint8_t>& data) override;
    std::vector<uint8_t> onPlayerSave(const RuntimeContext& ctx,
                                      int playerId) override;

    bool onBeforeRoomCreate(const RuntimeContext& ctx, int creatorId,
                            const std::string& category, int maxPlayers,
                            bool encrypted,
                            const std::vector<uint8_t>& metadata,
                            const std::string& label) override;
    void onRoomCreated(const RuntimeContext& ctx, int roomId,
                       const std::string& category, int maxPlayers,
                       const std::vector<uint8_t>& metadata,
                       const std::string& label) override;
    void onRoomDestroyed(const RuntimeContext& ctx, int roomId) override;
    bool onBeforePlayerEnterRoom(const RuntimeContext& ctx, int roomId,
                                 int playerId) override;
    void onPlayerEnterRoom(const RuntimeContext& ctx, int roomId,
                           int playerId) override;
    bool onBeforePlayerLeaveRoom(const RuntimeContext& ctx, int roomId,
                                 int playerId, bool kicked) override;
    void onPlayerLeaveRoom(const RuntimeContext& ctx, int roomId,
                           int playerId, bool kicked) override;
    void onPlayerKicked(const RuntimeContext& ctx, int roomId, int playerId,
                        int kickerId, int reason) override;
    void onRoomOwnerChanged(const RuntimeContext& ctx, int roomId,
                            int newOwnerId) override;

    void onPlayerReadyChanged(const RuntimeContext& ctx, int roomId,
                              int playerId, bool isReady) override;

    bool onBeforeGameStart(const RuntimeContext& ctx, int roomId,
                           const std::vector<int>& playerIds) override;
    void onGameStart(const RuntimeContext& ctx, int roomId,
                     const std::vector<int>& playerIds) override;
    void onGameEnd(const RuntimeContext& ctx, int roomId,
                   const std::vector<uint8_t>& resultData) override;

    void onPlayerDisconnected(const RuntimeContext& ctx, int playerId,
                              int roomId, bool intentional) override;
    void onPlayerReconnected(const RuntimeContext& ctx, int playerId,
                             int roomId) override;

    void onTimer(const RuntimeContext& ctx, uint64_t timerId) override;
    void onCronJob(const RuntimeContext& ctx, uint64_t jobId) override;

    void onMatchEnqueued(const RuntimeContext& ctx, int playerId,
                         int requiredPlayers,
                         const std::vector<uint8_t>& userMatchData,
                         const std::string& matchCriteria) override;
    std::vector<int> onMatchRequest(
        const RuntimeContext& ctx,
        const std::vector<MatchEntrySummary>& entries,
        int requiredPlayers) override;
    std::string onMatchCriteriaExpand(const RuntimeContext& ctx,
                                      const std::string& currentCriteria,
                                      int round) override;
    void onMatchCanceled(const RuntimeContext& ctx, int playerId,
                         int reason) override;
    void onMatchSuccess(const RuntimeContext& ctx,
                        const std::vector<int>& playerIds) override;

    void onServerShutdown(const RuntimeContext& ctx) override;

    // Optional chat filter (default: pass-through if plugin hook is NULL).
    std::string onChatMessage(const RuntimeContext& ctx, int playerId,
                              const std::string& channelId,
                              const std::string& message) override;

    void onTournamentEnded(const RuntimeContext& ctx,
                           const std::string& tournamentId) override;
    void onLeaderboardReset(const RuntimeContext& ctx,
                            const std::string& name) override;
    bool onPurchaseItem(const RuntimeContext& ctx, int playerId,
                        const std::string& itemId, int64_t price,
                        const std::string& currency) override;
    void onRoomSignal(const RuntimeContext& ctx, int roomId,
                      const std::string& signalData) override;
    std::vector<uint8_t> onRpcRequest(const RuntimeContext& ctx, int playerId,
                                      const std::string& rpcId,
                                      const std::vector<uint8_t>& payload) override;

    // Optional before/after hooks (default: pass-through / no-op when the
    // plugin leaves them NULL).
    std::vector<uint8_t> onBeforeMessage(const RuntimeContext& ctx,
                                         int playerId, int msgId,
                                         const std::vector<uint8_t>& data) override;
    void onAfterMessage(const RuntimeContext& ctx, int playerId, int msgId,
                        const std::vector<uint8_t>& requestData,
                        const std::vector<uint8_t>& responseData) override;

private:
    // PIMPL-style internals: the plugin handle, the GalaxyAPI table, the
    // hooks table, and the owned strings that back the C structs. Kept in
    // the .cpp to avoid leaking galaxy_plugin.h into this header.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace galaxy
