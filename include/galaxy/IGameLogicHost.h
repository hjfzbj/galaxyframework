// galaxy/IGameLogicHost.h
//
// Game logic host interface (section 6.2 of server_design.md).
//
// The game developer implements this interface; the framework invokes the
// hooks at the corresponding events. All hooks execute on the strand
// documented in section 6.1/6.2 (global strand unless otherwise stated).
//
// RuntimeContext (section 6.5): every hook receives a RuntimeContext as its
// first argument. This mirrors the Nakama Runtime Context convention ("All
// registered functions across all runtimes receive a context as the first
// argument"). The business layer reads caller identity, session, room, and
// execution mode from ctx. ctx is valid only during the hook call; business
// code MUST NOT cache pointers to its fields beyond the call.
//
// Lifetime: the framework holds a single IGameLogicHost pointer for the
// entire server lifetime (set at bootstrap, step 7). The host MUST outlive
// the framework.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "galaxy/types.h"  // RuntimeContext, MatchEntrySummary and other auxiliary structs

namespace galaxy {

// Game logic host interface (section 6.2).
//
// Hooks marked "= 0" are mandatory; the game developer MUST implement them.
// Hooks with default implementations are optional (section 6.2: onChatMessage,
// onBeforeMessage, onAfterMessage have defaults).
class IGameLogicHost {
public:
    virtual ~IGameLogicHost() = default;

    // ---- Lifecycle (section 6.2) ----
    // onVersionCheck runs on the global strand during the two-phase handshake
    // (section 4.3). ctx comes from the handshake connection: playerId=0,
    // sessionId=0, clientIp/port are the connection peer. Returns true to
    // accept the connection, false to reject.
    virtual bool onVersionCheck(const RuntimeContext& ctx, const std::string& clientVersion) = 0;
    virtual void onPlayerRegistered(const RuntimeContext& ctx, int playerId) = 0;
    virtual void onDeviceAuth(const RuntimeContext& ctx, const std::string& deviceId, int playerId) = 0;
    virtual void onCustomAuth(const RuntimeContext& ctx, const std::string& customId, int playerId) = 0;
    virtual void onPlayerLoaded(const RuntimeContext& ctx, int playerId, const std::vector<uint8_t>& data) = 0;
    virtual std::vector<uint8_t> onPlayerSave(const RuntimeContext& ctx, int playerId) = 0;

    // ---- Room events (section 6.2) ----
    // before-hooks return bool (true = allow). They run on the room strand
    // (or global strand if the room does not exist yet for onBeforeRoomCreate).
    virtual bool onBeforeRoomCreate(const RuntimeContext& ctx, int creatorId, const std::string& category,
                                    int maxPlayers, bool encrypted,
                                    const std::vector<uint8_t>& metadata,
                                    const std::string& label) = 0;
    virtual void onRoomCreated(const RuntimeContext& ctx, int roomId, const std::string& category,
                               int maxPlayers,
                               const std::vector<uint8_t>& metadata,
                               const std::string& label) = 0;
    virtual void onRoomDestroyed(const RuntimeContext& ctx, int roomId) = 0;
    virtual bool onBeforePlayerEnterRoom(const RuntimeContext& ctx, int roomId, int playerId) = 0;
    virtual void onPlayerEnterRoom(const RuntimeContext& ctx, int roomId, int playerId) = 0;
    // kicked: true=evicted, false=voluntary leave. Return false to block.
    virtual bool onBeforePlayerLeaveRoom(const RuntimeContext& ctx, int roomId, int playerId, bool kicked) = 0;
    // kicked: true=evicted (onPlayerKicked follows), false=voluntary leave.
    // Room destruction does NOT trigger this hook, only onRoomDestroyed.
    virtual void onPlayerLeaveRoom(const RuntimeContext& ctx, int roomId, int playerId, bool kicked) = 0;
    // kickerId is taken from RuntimeContext.playerId (the caller of
    // kickPlayerFromRoom).
    virtual void onPlayerKicked(const RuntimeContext& ctx, int roomId, int playerId, int kickerId, int reason) = 0;
    virtual void onRoomOwnerChanged(const RuntimeContext& ctx, int roomId, int newOwnerId) = 0;

    // ---- Ready state (section 6.2) ----
    virtual void onPlayerReadyChanged(const RuntimeContext& ctx, int roomId, int playerId, bool isReady) = 0;

    // ---- Game events (section 6.2) ----
    virtual bool onBeforeGameStart(const RuntimeContext& ctx, int roomId, const std::vector<int>& playerIds) = 0;
    virtual void onGameStart(const RuntimeContext& ctx, int roomId, const std::vector<int>& playerIds) = 0;
    virtual void onGameEnd(const RuntimeContext& ctx, int roomId, const std::vector<uint8_t>& resultData) = 0;

    // ---- Connection events (section 6.2) ----
    // onPlayerDisconnected runs on the global strand. roomId is the player's
    // room at disconnect time (0 if not in any room). intentional: true=active
    // logout (0x0004) or single-end-login replacement, false=network drop
    // (TCP close / heartbeat timeout) or shutdown.
    virtual void onPlayerDisconnected(const RuntimeContext& ctx, int playerId, int roomId, bool intentional) = 0;
    // onPlayerReconnected runs on the ROOM strand (the strand of the player's
    // room), NOT the global strand, because reconnection restores the room
    // seat. This is an intentional exception to the "global strand unless
    // otherwise stated" default — the room context must be restored under the
    // room strand's isolation. roomId is always > 0 (reconnect only fires for
    // players who were in a room).
    virtual void onPlayerReconnected(const RuntimeContext& ctx, int playerId, int roomId) = 0;

    // ---- Timer callbacks (section 6.2) ----
    // ctx.executionMode="timer"/"cron". ctx.playerId is the player who created
    // the timer (recorded by the framework at startTimer time); roomId>0
    // indicates a room timer, ctx.roomId matches; server-internal timers have
    // playerId=0.
    virtual void onTimer(const RuntimeContext& ctx, uint64_t timerId) = 0;
    virtual void onCronJob(const RuntimeContext& ctx, uint64_t jobId) = 0;

    // ---- Match events (section 6.2) ----
    virtual void onMatchEnqueued(const RuntimeContext& ctx, int playerId, int requiredPlayers,
                                 const std::vector<uint8_t>& userMatchData,
                                 const std::string& matchCriteria) = 0;
    // Return a single matched player-id list (size >= requiredPlayers and
    // <= room maxPlayers). Return empty vector for "no match this round".
    // requiredPlayers is the framework-suggested minimum (the majority
    // requiredPlayers among pooled players).
    virtual std::vector<int> onMatchRequest(const RuntimeContext& ctx,
                                            const std::vector<MatchEntrySummary>& entries,
                                            int requiredPlayers) = 0;
    // Return the relaxed match criteria, or empty string for "match all".
    virtual std::string onMatchCriteriaExpand(const RuntimeContext& ctx, const std::string& currentCriteria, int round) = 0;
    // reason: 1=client cancel, 2=client disconnect, 3=timeout,
    //         4=room creation failed after match success.
    virtual void onMatchCanceled(const RuntimeContext& ctx, int playerId, int reason) = 0;
    virtual void onMatchSuccess(const RuntimeContext& ctx, const std::vector<int>& playerIds) = 0;

    // ---- Server shutdown (section 6.2) ----
    // ctx fields are all default/empty.
    virtual void onServerShutdown(const RuntimeContext& ctx) = 0;

    // ---- Chat filter (section 6.2, optional) ----
    // Default: pass through unchanged. Return empty string to drop the message
    // (do not broadcast or persist).
    virtual std::string onChatMessage(const RuntimeContext& /*ctx*/, int /*playerId*/,
                                      const std::string& /*channelId*/,
                                      const std::string& message) { return message; }

    // ---- Tournament events (section 6.2) ----
    virtual void onTournamentEnded(const RuntimeContext& ctx, const std::string& tournamentId) = 0;

    // ---- Leaderboard reset event (section 6.2) ----
    virtual void onLeaderboardReset(const RuntimeContext& ctx, const std::string& name) = 0;

    // ---- Purchase event (section 6.2) ----
    // Runs synchronously on the global strand. MUST NOT call any db_io API.
    virtual bool onPurchaseItem(const RuntimeContext& ctx, int playerId, const std::string& itemId,
                                int64_t price, const std::string& currency) = 0;

    // ---- Room signal (section 6.2) ----
    // Runs on the room strand. Used for inter-room or external-trigger logic.
    virtual void onRoomSignal(const RuntimeContext& ctx, int roomId, const std::string& signalData) = 0;

    // ---- RPC request (section 6.2) ----
    // Runs on the global strand. Client triggers via msgId 0x0F00 with a
    // payload containing rpcId string + custom binary data. Return empty
    // vector for "no response". ctx.executionMode="rpc" for client RPC,
    // "run_once" for internal server-to-server calls.
    virtual std::vector<uint8_t> onRpcRequest(const RuntimeContext& ctx, int playerId, const std::string& rpcId,
                                               const std::vector<uint8_t>& payload) = 0;

    // ---- Message before/after hooks (section 6.3, optional) ----
    // before: return modified data to allow; return empty vector to intercept
    //         (empty payload is impossible for valid messages, so empty =
    //         intercept). The framework responds with error code 3.
    //         Runs synchronously on the global strand BEFORE the handler.
    //         MUST NOT exceed 1ms; >5ms WARNING, >10ms ERROR logged.
    //         ctx.executionMode="before".
    virtual std::vector<uint8_t> onBeforeMessage(const RuntimeContext& /*ctx*/, int /*playerId*/, int /*msgId*/,
                                                  const std::vector<uint8_t>& data) {
        return data;
    }
    // after: called asynchronously AFTER the handler completes (response already
    //        sent to client). Cannot modify the response.
    //        ctx.executionMode="after".
    virtual void onAfterMessage(const RuntimeContext& /*ctx*/, int /*playerId*/, int /*msgId*/,
                                const std::vector<uint8_t>& /*requestData*/,
                                const std::vector<uint8_t>& /*responseData*/) {}
};

}  // namespace galaxy
