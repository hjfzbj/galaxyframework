// service/galaxy_service.hpp
//
// GalaxyServiceImpl: the framework service aggregation layer (section 6.1 of
// server_design.md). Implements IGalaxyService by delegating to the individual
// business engines (account, room, match, leaderboard, tournament, chat,
// notification, storage, http) plus the core utilities (crypto, cron,
// timer scheduler, message factory).
//
// Threading model (section 6.1 / 3.1):
//   * Every engine method runs on the global strand. GalaxyServiceImpl does NOT
//     re-post onto the strand itself; it assumes the caller is already on the
//     documented strand (the same convention every engine follows). The strand
//     contract is enforced by the caller (the message router / hook dispatcher,
//     wired in step 7). This matches the engine headers: "the caller is
//     responsible for posting onto the strand; the engine performs no internal
//     locking".
//   * Pure-function utilities (crypto_utils, cron_parser, MessageFactory
//     serialization) and HttpClient are the only components callable from any
//     strand; GalaxyServiceImpl calls them directly.
//
// RuntimeContext bridge (section 6.5 / problem 15): several IGalaxyService APIs
// omit the playerId parameter (joinChannel, leaveChannel, sendChannelMessage,
// joinTournament, writeStorageObject, deleteStorageObject) and implicitly use
// the caller identity. The caller identity now lives in the thread-local
// core::detail::CallerStrandInfo (player_id / session_id), installed by an
// RAII CallerStrandScope at the dispatch_business_message entry point and
// restored to 0 on exit; it never persists across dispatches. current_context_
// is kept for the RuntimeContext bridge (roomId / executionMode / serverTime)
// and is updated by setCurrentContext on the global strand. When no identity
// is installed (timer/cron/console/system calls), playerId==0 and the
// implicit-playerId APIs log a WARNING and no-op (section 6.5).
//
// GDPR aggregation (section 2.1 / deferred item 37): exportAccount and
// deleteAccount aggregate leaderboard records across all boards. AccountEngine
// already aggregates wallet ledger, storage objects, chat messages and
// notifications (the DB-resident entities); leaderboard scores live in memory
// (LeaderboardEngine) and are merged here in the JSON export and removed here
// on delete. This is the cross-engine aggregation boundary (account has no
// leaderboard dependency by design — section 2.1 layering).
//
// Storage playerId extraction (section 6.5 / deferred item 25): the
// writeStorageObject/readStorageObject/deleteStorageObject/etc. IGalaxyService
// methods do not take a caller playerId. GalaxyServiceImpl extracts it from
// the current RuntimeContext and passes it to StorageEngine's caller_player_id
// parameter (used for permission checks).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <boost/asio/steady_timer.hpp>

#include "galaxy/IGalaxyService.h"
#include "galaxy/types.h"

namespace galaxy::core::net {
class SessionManager;
class Session;
struct Frame;
}
namespace galaxy::core::concurrency {
class TimerScheduler;
}
namespace galaxy::core::net {
class MessageFactory;
}
namespace galaxy {
class IGameLogicHost;
}

namespace galaxy::core::account { class AccountEngine; }
namespace galaxy::room    { class RoomEngine; }
namespace galaxy::match   { class MatchEngine; }
namespace galaxy::leaderboard { class LeaderboardEngine; }
namespace galaxy::tournament  { class TournamentEngine; }
namespace galaxy::chat        { class ChatEngine; }
namespace galaxy::notification{ class NotificationEngine; }
namespace galaxy::core::storage { class StorageEngine; }
namespace galaxy::core::db { class DbIoThread; }
namespace galaxy::http { class HttpClient; }

namespace galaxy {

// Business message handler signature (section 6.3). Registered via
// register_handler for message IDs in the game-logic range 0x1000-0xFFFF.
// The handler receives the RuntimeContext (first param, per §6.5 convention),
// the caller playerId (also available as ctx.playerId, duplicated for
// convenience and consistency with IGameLogicHost hooks), and the raw message
// payload. Returns the response payload; an empty return means "no response"
// (the framework sends nothing back to the client). Non-empty returns are
// framed with the original request msg_id and sent to the client.
using BusinessHandler = std::function<std::vector<uint8_t>(
    const RuntimeContext& ctx, int playerId,
    const std::vector<uint8_t>& data)>;

// GalaxyServiceImpl (section 6.1). Constructed once at bootstrap (step 7) with
// references to every engine; outlives all of them. Non-copyable, non-movable
// (held by reference from the bootstrap).
class GalaxyServiceImpl : public IGalaxyService {
public:
    // Dependency bundle. Every reference must outlive the GalaxyServiceImpl
    // instance (section 6.1: "the framework holds a single IGalaxyService for
    // the entire server lifetime").
    struct Dependencies {
        galaxy::core::account::AccountEngine&        account;
        galaxy::room::RoomEngine&              room;
        galaxy::match::MatchEngine&            match;
        galaxy::leaderboard::LeaderboardEngine& leaderboard;
        galaxy::tournament::TournamentEngine&  tournament;
        galaxy::chat::ChatEngine&              chat;
        galaxy::notification::NotificationEngine& notification;
        galaxy::core::storage::StorageEngine&  storage;
        // HTTP client pointer (nullable). When server.http_enabled=false the
        // HttpClient is not constructed and this is nullptr; httpRequest calls
        // then return synchronously with error="http_disabled" on the caller's
        // strand (section 3.1). Owned by the bootstrap layer (ServerState::http).
        galaxy::http::HttpClient*              http = nullptr;
        galaxy::core::net::SessionManager&     session_manager;
        galaxy::core::concurrency::TimerScheduler& timer_scheduler;
        galaxy::core::net::MessageFactory&     message_factory;
        // db_io reference + leaderboard snapshot path (section 2.3):
        // saveLeaderboardSnapshot() posts the snapshot to db_io for disk
        // write (temp-file + fsync + atomic rename).
        galaxy::core::db::DbIoThread&          db_io;
        std::string                            leaderboard_snapshot_path;
        // Periodic snapshot interval (section 2.3: "periodic async snapshot as a crash backstop").
        // The snapshot timer fires every snapshot_interval_sec to call
        // saveLeaderboardSnapshot() as a crash-recovery backstop.
        int                                    snapshot_interval_sec = 300;
    };

    explicit GalaxyServiceImpl(Dependencies deps);
    ~GalaxyServiceImpl() override;

    GalaxyServiceImpl(const GalaxyServiceImpl&) = delete;
    GalaxyServiceImpl& operator=(const GalaxyServiceImpl&) = delete;

    // ---- IGameLogicHost binding (section 6.2) ----
    // Sets the game-logic host whose hooks (onBeforeMessage / onAfterMessage /
    // onRpcRequest) are dispatched by dispatch_business_message. Must be called
    // before any business message arrives. The host must outlive the service.
    void set_host(IGameLogicHost* host);

    // ---- Message registration (section 6.3) ----
    // Register a business message handler for a game-logic msg_id (0x1000-
    // 0xFFFF only; section 6.3 / deferred item 22). Registrations outside this
    // range are fatal: the framework logs FATAL and terminates startup to
    // prevent business layer from occupying framework message IDs. Duplicate
    // registrations overwrite the previous handler and log a WARNING (section
    // 6.3: "a later-registered handler overwrites an earlier-registered one").
    void register_handler(uint16_t msg_id, BusinessHandler handler);

    // Register an RPC function by rpcId (section 6.3). The rpcId must be a
    // non-empty ASCII string of at most 64 bytes. Duplicate registrations
    // overwrite and log a WARNING. When a 0x0F00 message arrives, the
    // framework extracts the rpcId from the payload, validates it is
    // registered, and routes to IGameLogicHost::onRpcRequest.
    void register_rpc(const std::string& rpcId);

    // ---- Message dispatch (section 6.3) ----
    // Entry point for business messages (0x0010-0x0FFF framework business +
    // 0x1000-0xFFFF game logic + 0x0F00 RPC). Invoked on the global strand
    // (Session::forward_business posts here). Step 7 bootstrap wires this as
    // the SessionManager's BusinessMessageHandler. Dispatches:
    //   * 0x0F00: parse rpcId + payload, validate registered, call
    //             onRpcRequest, send response (max 1MB).
    //   * 0x1000-0xFFFF: Before hook (sync) -> handler -> send response ->
    //             After hook (async). Intercept (Before returns empty) sends
    //             error code 3.
    //   * 0x0010-0x0FFF: framework business routing (Step 7 account/room
    //             engine wiring; logged WARNING until wired).
    //   * Unregistered: discard + WARNING (section 6.3).
    // Returns true iff the message was legal and passed validation (problem 6:
    // activity / token sliding-window refresh only happens for valid
    // messages). Installs a CallerStrandScope with the session identity for
    // the duration of dispatch (problem 15), restored on return.
    bool dispatch_business_message(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame);

    // ---- RuntimeContext bridge (section 6.5) ----
    // Called by the hook dispatcher (step 7) on the global strand BEFORE
    // invoking any IGameLogicHost hook. Maintains current_context_ and the
    // strand-affinity fields of CallerStrandInfo; caller identity (playerId /
    // sessionId) is installed separately by callers via CallerStrandScope
    // (problem 15), not by this method.
    void setCurrentContext(const RuntimeContext& ctx);

    // ---- IGalaxyService ----
    // Basic communication
    void sendMessage(int playerId, const std::vector<uint8_t>& data) override;
    void broadcastRoom(int roomId, const std::vector<uint8_t>& data) override;
    void broadcastRoom(int roomId, int excludePlayerId, const std::vector<uint8_t>& data) override;
    void broadcastRoom(int roomId, const std::vector<int>& playerIds, const std::vector<uint8_t>& data) override;
    void broadcastGlobal(const std::vector<uint8_t>& data) override;
    // Timers
    uint64_t startTimer(int roomId, int ms, bool repeat) override;
    void cancelTimer(uint64_t timerId) override;
    uint64_t scheduleCronJob(const std::string& cronExpr) override;
    void cancelCronJob(uint64_t jobId) override;
    // Room control
    void endGame(int roomId, const std::vector<uint8_t>& resultData) override;
    int startGame(int playerId) override;
    void kickPlayerFromRoom(int roomId, int playerId, int reason) override;
    void dismissRoom(int roomId, int reason) override;
    void lockRoom(int roomId) override;
    void unlockRoom(int roomId) override;
    void setRoomMetadata(int roomId, const std::vector<uint8_t>& metadata) override;
    void setRoomLabel(int roomId, const std::string& label) override;
    bool isPlayerConnectedInRoom(int roomId, int playerId) override;
    void disconnectPlayer(int playerId) override;
    // Match control
    void cancelMatch(int playerId) override;
    int getMatchQueueSize() override;
    // Leaderboard
    void createLeaderboard(const std::string& name, int maxSize,
                           const std::string& sortOrder = "desc",
                           const std::string& resetSchedule = "") override;
    void deleteLeaderboard(const std::string& name) override;
    void incrementScore(const std::string& name, int playerId, int64_t delta,
                        const std::vector<uint8_t>& metadata = {}) override;
    void updateScore(const std::string& name, int playerId, int64_t score,
                     const std::vector<uint8_t>& metadata = {}) override;
    bool getScore(const std::string& name, int playerId, int64_t& outScore) override;
    int  getRank(const std::string& name, int playerId) override;
    std::vector<std::pair<int, int64_t>> getTopPlayers(const std::string& name, int count) override;
    std::vector<std::pair<int, int64_t>> getSurroundingPlayers(const std::string& name, int playerId, int count) override;
    std::vector<std::pair<int, int64_t>> getLeaderboardPage(const std::string& name, int offset, int count) override;
    std::vector<int64_t> getScoresBatch(const std::string& name, const std::vector<int>& playerIds) override;
    std::vector<int> getRanksBatch(const std::string& name, const std::vector<int>& playerIds) override;
    int  getLeaderboardSize(const std::string& name) override;
    std::vector<std::string> listLeaderboards() override;
    void removePlayerFromLeaderboard(const std::string& name, int playerId) override;
    void clearLeaderboard(const std::string& name) override;
    void saveLeaderboardSnapshot() override;
    // Arm / cancel the periodic snapshot timer (section 2.3: "periodic async
    // snapshot as a crash backstop"). Must be called once on the global strand after
    // construction; stop on shutdown before the final snapshot.
    void start_snapshot_timer();
    void stop_snapshot_timer();
    // Room info queries
    std::vector<int> getRoomPlayers(int roomId) override;
    int getRoomOwner(int roomId) override;
    int getRoomPlayerCount(int roomId) override;
    std::vector<uint8_t> getRoomMetadata(int roomId) override;
    std::string getRoomLabel(int roomId) override;
    std::vector<RoomSummary> getRoomList(const std::string& label, int minSize, int maxSize, int limit) override;
    // Player info queries
    int getPlayerRoomId(int playerId) override;
    std::string getPlayerIp(int playerId) override;
    bool isPlayerOnline(int playerId) override;
    int64_t getServerTime() override;
    // Serialization
    std::shared_ptr<google::protobuf::MessageLite> decodeMessage(int msgId, const std::string& protoName, const std::vector<uint8_t>& data) override;
    std::vector<uint8_t> encodeMessage(const std::string& protoName, const google::protobuf::MessageLite& msg) override;
    // Player data management
    void markDirty(int playerId) override;
    void savePlayerData(int playerId) override;
    void batchSavePlayers(const std::vector<int>& playerIds) override;
    // Player profile
    void updateProfile(int playerId, const std::string& displayName, const std::string& avatarUrl,
                       const std::string& language, const std::string& metadata = "") override;
    PlayerProfile getPlayerProfile(int playerId) override;
    // Currency wallet
    std::string getWallet(int playerId) override;
    bool updateWallet(int playerId, const std::string& currency, int64_t amount, const std::string& op) override;
    bool batchUpdateWallet(const std::vector<int>& playerIds, const std::string& currency, int64_t amount, const std::string& op) override;
    int purchaseItem(int playerId, const std::string& itemId, int64_t price,
                     const std::string& currency, int64_t expectedVersion = -1) override;
    // Session management
    std::vector<SessionInfo> getActiveSessions(int playerId) override;
    bool revokeSession(int playerId, const std::string& tokenHash) override;
    // Notification system
    void sendNotification(int playerId, int code, const std::string& content, bool persistent) override;
    void sendNotificationBatch(const std::vector<int>& playerIds, int code, const std::string& content, bool persistent) override;
    std::vector<Notification> getNotifications(int playerId, int64_t cursor, int limit) override;
    void markNotificationsRead(int playerId, const std::vector<int64_t>& notificationIds) override;
    void deleteNotifications(int playerId, int64_t beforeTime) override;
    // Chat channels
    void joinChannel(const std::string& channelId) override;
    void leaveChannel(const std::string& channelId) override;
    void sendChannelMessage(const std::string& channelId, const std::string& message) override;
    std::vector<ChatMessage> getChannelHistory(const std::string& channelId, int64_t beforeTime, int count) override;
    // Tournament
    std::string createTournament(const TournamentConfig& config) override;
    void cancelTournament(const std::string& tournamentId) override;
    void joinTournament(const std::string& tournamentId) override;
    void submitTournamentScore(const std::string& tournamentId, int playerId, int64_t score, const std::vector<uint8_t>& metadata) override;
    TournamentInfo getTournamentInfo(const std::string& tournamentId) override;
    std::vector<TournamentInfo> getTournamentList(int status) override;
    // Storage engine
    bool writeStorageObject(const std::string& collection, const std::string& key,
                            const std::vector<uint8_t>& value, int permission,
                            int64_t expectedVersion = -1) override;
    bool readStorageObject(const std::string& collection, int ownerId, const std::string& key,
                           std::vector<uint8_t>& outValue) override;
    std::vector<StorageObject> readStorageObjects(const std::string& collection, int ownerId, const std::vector<std::string>& keys) override;
    std::vector<StorageObject> listStorageObjects(const std::string& collection, int ownerId, int limit, int64_t cursor) override;
    void deleteStorageObject(const std::string& collection, const std::string& key) override;
    void deleteStorageObjects(const std::string& collection, const std::vector<std::string>& keys) override;
    // Logging
    void log(int level, const std::string& message) override;
    bool wouldLog(int level) override;
    bool parseLevel(const std::string& name, int& outLevel) override;
    // HTTP request
    void httpRequest(const HttpRequest& req, std::function<void(const HttpResponse&)> callback) override;
    // Account management
    void deleteAccount(int playerId) override;
    std::string exportAccount(int playerId) override;
    int changePassword(int playerId, const std::string& oldPassword,
                       const std::string& newPassword) override;
    // Wallet ledger
    std::vector<LedgerEntry> getWalletLedger(int playerId, int limit, int64_t cursor) override;
    // Room signal
    bool sendRoomSignal(int roomId, const std::string& signalData) override;
    // Utility functions
    std::string generateUuid() override;
    int64_t getNextCronTime(const std::string& cronExpr, int64_t fromTimestamp) override;
    std::string base64Encode(const std::vector<uint8_t>& data) override;
    std::vector<uint8_t> base64Decode(const std::string& str) override;
    std::string sha256Hash(const std::string& input) override;

private:
    // Returns the current caller playerId (from RuntimeContext bridge) or 0
    // if no context is set. Used by implicit-playerId APIs.
    int currentCallerPlayerId() const;

    // Helper: send raw bytes to a single player's sessions (find sessions,
    // then Session::send on each). Global strand only.
    void deliverToPlayer(int playerId, const std::vector<uint8_t>& data);
    // Helper: send an already-built frame buffer shared across recipients
    // (problem 11: no per-player copy). Global strand only.
    void deliverBufferToPlayer(int playerId,
                               const std::shared_ptr<std::vector<uint8_t>>& buf);

    // Helper: GDPR leaderboard aggregation — collects the player's scores across
    // all boards into a JSON array string (for exportAccount) and removes the
    // player from every board (for deleteAccount). Global strand only.
    std::string exportLeaderboardRecords(int playerId);
    void deleteLeaderboardRecords(int playerId);

    // ---- Message dispatch helpers (section 6.3) ----
    // All run on the global strand (called from dispatch_business_message).

    // Build a RuntimeContext from the session's state (section 6.5).
    RuntimeContext buildContextFromSession(
        const galaxy::core::net::Session& session) const;

    // Dispatch a game-logic message (0x1000-0xFFFF): Before hook (sync) ->
    // handler -> send response -> After hook (async). Returns true (raw bytes
    // are always legal for game-logic range).
    bool dispatch_game_logic(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame,
        const RuntimeContext& ctx);

    // Dispatch an RPC request (0x0F00): parse rpcId + payload, validate
    // registered, call onRpcRequest, send response (max 1MB). Returns true
    // only after rpcId format + registration validation passes (problem 6:
    // touch_activity happens inside after validation).
    bool dispatch_rpc(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame,
        const RuntimeContext& ctx);

    // Dispatch a framework account message (0x0010-0x0015): parse the
    // protobuf request, call the appropriate AccountEngine method, and send
    // the protobuf response back to the client (section 2.1 / 6.3 / deferred
    // item 18). Runs on the global strand (Session::forward_business posts
    // here). The AccountEngine methods may complete asynchronously (bcrypt
    // on the compute pool); their callbacks build and send the response.
    // Returns true iff the protobuf request parsed successfully (problem 6).
    bool dispatch_account_message(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame);

    // Dispatch a framework room message (0x0020-0x002B): parse the protobuf
    // request, call the appropriate RoomEngine method, send the protobuf
    // response (section 2.2 / 6.3). Runs on the global strand. Returns true
    // iff the protobuf request parsed successfully (problem 6).
    bool dispatch_room_message(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame);

    // Dispatch a framework match message (0x0060-0x0063): parse the protobuf
    // request, call the appropriate MatchEngine method, send the protobuf
    // response (section 2.4 / 6.3). Runs on the global strand. Returns true
    // iff the protobuf request parsed successfully (problem 6).
    bool dispatch_match_message(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame);

    // Dispatch a framework chat message (0x0040-0x0046): parse the protobuf
    // request, call the appropriate ChatEngine method, send the protobuf
    // response (section 2.4 / 6.3). Runs on the global strand. ChatEngine
    // methods are synchronous (return err_code immediately); getChannelHistory
    // returns a vector of ChatMessage records. Returns true iff the protobuf
    // request parsed successfully (problem 6).
    bool dispatch_chat_message(
        std::shared_ptr<galaxy::core::net::Session> session,
        const galaxy::core::net::Frame& frame);

    // Build a galaxy frame from a payload and send it to the given session.
    // Uses build_frame_auto_compress (section 4.3 transparent compression).
    void sendFrameToSession(
        std::shared_ptr<galaxy::core::net::Session> session,
        uint16_t msg_id,
        const std::vector<uint8_t>& payload);

    // Send an intercept error response (Before hook returned empty vector).
    // The response uses the original msg_id with a 4-byte big-endian error
    // code payload (err_code::MsgIntercepted = 3, section 6.3).
    void sendInterceptResponse(
        std::shared_ptr<galaxy::core::net::Session> session,
        uint16_t msg_id);

    Dependencies deps_;

    // RuntimeContext bridge (section 6.5). Set/read only on the global strand.
    RuntimeContext current_context_;

    // Game-logic host (section 6.2). Set via set_host before any business
    // message arrives. Non-owning; the host outlives the service.
    IGameLogicHost* host_ = nullptr;

    // HTTP callback lifetime token (section 3.1 / deferred item 26). Every
    // httpRequest callback is wrapped with a weak_ptr to this token; when the
    // service is destroyed the token is released and pending HTTP callbacks
    // observe an expired weak_ptr and drop silently (section 3.1: "the
    // weak_ptr check in the callback fails and the callback is safely
    // dropped"). This provides service-level
    // lifetime safety only; finer-grained caller-level safety (e.g. a room
    // destroyed while a request is in flight) remains the game logic's
    // responsibility — it must capture its own weak_ptr inside the callback
    // body (deferred item 14 / http_client.hpp comment).
    std::shared_ptr<void> http_lifetime_token_ = std::make_shared<int>();

    // Business handler registry (section 6.3): msg_id 0x1000-0xFFFF -> handler.
    // Accessed only on the global strand (register_handler is called during
    // startup before any message arrives; dispatch runs on the global strand).
    std::unordered_map<uint16_t, BusinessHandler> business_handlers_;

    // Registered RPC IDs (section 6.3). Used to validate incoming 0x0F00
    // requests. Accessed only on the global strand.
    std::unordered_set<std::string> rpc_ids_;

    // Periodic snapshot timer (section 2.3: "periodic async snapshot as a crash backstop").
    // Bound to the global strand so the callback runs on-strand before
    // calling saveLeaderboardSnapshot() (which serializes leaderboard state
    // protected by the global strand).
    void on_snapshot_timer(const boost::system::error_code& ec);
    boost::asio::steady_timer snapshot_timer_;
    bool snapshot_timer_running_ = false;

    // ---- Cron job tracking (section 6.2) ----
    // A cron job is a self-rescheduling chain of one-shot timers. The jobId
    // returned to the caller is the first arm's timer id; subsequent re-arms
    // create new timer ids. To make cancelCronJob work after the first fire,
    // we track the *current* arm's timer id and a cancelled flag per job.
    // The cancelled flag is checked in the re-arm lambda to stop the chain.
    // Access to cron_jobs_ is protected by cron_mutex_ (cancelCronJob may be
    // called from the global strand while the timer callback runs on
    // io_context[0]).
    struct CronState {
        std::atomic<bool> cancelled{false};
        std::atomic<std::uint64_t> current_arm_id{0};
        // ★对外稳定 jobId（= scheduleCronJob 首次返回的 arm id）。onCronJob
        //   必须回传它，否则重挂后 id 会变，插件端按返回值比对会在第二次
        //   触发起全部失配（2026-11-23 修复）。
        std::atomic<std::uint64_t> job_id{0};
    };
    std::mutex cron_mutex_;
    std::unordered_map<std::uint64_t, std::shared_ptr<CronState>> cron_jobs_;
};

}  // namespace galaxy
