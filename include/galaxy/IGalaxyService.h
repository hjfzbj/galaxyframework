// galaxy/IGalaxyService.h
//
// Framework service interface (section 6.1 of server_design.md).
//
// The framework exposes this interface to the game logic host. Every method
// documents the strand it is allowed to run on (section 6.1 strand rules):
//   * "global strand only"   — may ONLY be called when executing on the
//                              global strand (the strand bound to io_context
//                              thread 0, section 3.1).
//   * "global or room strand" — may be called on the global strand OR on the
//                              strand of the room identified by roomId.
//   * "any strand"           — pure function or thread-safe; no strand
//                              constraint.
//   * "any thread"           — thread-safe, may be called from any thread
//                              (e.g. log).
//
// void API behaviour (section 6.1): all void-returning APIs silently ignore
// invalid targets (non-existent room/player/tournament, bad params) and log
// a WARNING. They never throw, never disconnect, never return an error code.
// Operations needing success/failure semantics use non-void returns.
//
// Player-id convention (section 6.5): APIs that omit playerId (joinChannel,
// leaveChannel, sendChannelMessage, joinTournament, writeStorageObject,
// deleteStorageObject) implicitly use RuntimeContext.playerId. These APIs are
// only valid in a player request context; calling them from a timer/cron
// context (playerId==0) is an error (logged WARNING, no-op).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "galaxy/types.h"

// Forward declaration of protobuf MessageLite to avoid forcing every consumer
// of this interface to pull in the protobuf headers. Implementations that call
// decodeMessage/encodeMessage must include <google/protobuf/message_lite.h>.
namespace google::protobuf {
class MessageLite;
}

namespace galaxy {

class IGalaxyService {
public:
    virtual ~IGalaxyService() = default;

    // ---- Basic communication ----
    // sendMessage/broadcastGlobal: global strand only.
    // broadcastRoom: global strand or the corresponding room strand.
    virtual void sendMessage(int playerId, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastRoom(int roomId, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastRoom(int roomId, int excludePlayerId, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastRoom(int roomId, const std::vector<int>& playerIds, const std::vector<uint8_t>& data) = 0;
    virtual void broadcastGlobal(const std::vector<uint8_t>& data) = 0;

    // ---- Timers ----
    // startTimer: roomId valid -> room strand; roomId=-1 -> global strand.
    //             Returns timerId; 0 = failure (limit exceeded or bad roomId).
    // cancelTimer: must be called on the timer's owning strand. Invalid
    //             timerId is silently ignored.
    // scheduleCronJob/cancelCronJob: global strand only.
    virtual uint64_t startTimer(int roomId, int ms, bool repeat) = 0;
    virtual void cancelTimer(uint64_t timerId) = 0;
    virtual uint64_t scheduleCronJob(const std::string& cronExpr) = 0;
    virtual void cancelCronJob(uint64_t jobId) = 0;

    // ---- Room control ----
    // endGame/kickPlayerFromRoom/dismissRoom/lockRoom/unlockRoom/
    // setRoomMetadata/setRoomLabel: global strand or the corresponding room
    // strand.
    // disconnectPlayer: global strand only.
    // isPlayerConnectedInRoom: returns false if room does not exist or player
    //                          is not in the room.
    virtual void endGame(int roomId, const std::vector<uint8_t>& resultData) = 0;
    // startGame: owner-initiated game start (section 2.2: PREPARING -> PLAYING
    // when room is full and all ready). Returns err_code (0=Success,
    // 2006=NotInRoom, 2007=NotOwner, 2009=GameInProgress, 2015=NotReadyToStart).
    // May be called on global strand or the corresponding room strand.
    virtual int startGame(int playerId) = 0;
    virtual void kickPlayerFromRoom(int roomId, int playerId, int reason) = 0;
    virtual void dismissRoom(int roomId, int reason) = 0;
    virtual void lockRoom(int roomId) = 0;
    virtual void unlockRoom(int roomId) = 0;
    virtual void setRoomMetadata(int roomId, const std::vector<uint8_t>& metadata) = 0;
    virtual void setRoomLabel(int roomId, const std::string& label) = 0;
    virtual bool isPlayerConnectedInRoom(int roomId, int playerId) = 0;
    virtual void disconnectPlayer(int playerId) = 0;

    // ---- Match control (global strand only) ----
    virtual void cancelMatch(int playerId) = 0;
    virtual int getMatchQueueSize() = 0;

    // ---- Leaderboard engine API (global strand only) ----
    virtual void createLeaderboard(const std::string& name, int maxSize,
                                   const std::string& sortOrder = "desc",
                                   const std::string& resetSchedule = "") = 0;
    virtual void deleteLeaderboard(const std::string& name) = 0;
    virtual void incrementScore(const std::string& name, int playerId, int64_t delta,
                                const std::vector<uint8_t>& metadata = {}) = 0;
    virtual void updateScore(const std::string& name, int playerId, int64_t score,
                             const std::vector<uint8_t>& metadata = {}) = 0;
    virtual bool getScore(const std::string& name, int playerId, int64_t& outScore) = 0;
    virtual int  getRank(const std::string& name, int playerId) = 0;
    virtual std::vector<std::pair<int, int64_t>> getTopPlayers(const std::string& name, int count) = 0;
    virtual std::vector<std::pair<int, int64_t>> getSurroundingPlayers(const std::string& name, int playerId, int count) = 0;
    virtual std::vector<std::pair<int, int64_t>> getLeaderboardPage(const std::string& name, int offset, int count) = 0;
    virtual std::vector<int64_t> getScoresBatch(const std::string& name, const std::vector<int>& playerIds) = 0;
    virtual std::vector<int> getRanksBatch(const std::string& name, const std::vector<int>& playerIds) = 0;
    virtual int  getLeaderboardSize(const std::string& name) = 0;  // -1 = not found
    virtual std::vector<std::string> listLeaderboards() = 0;
    virtual void removePlayerFromLeaderboard(const std::string& name, int playerId) = 0;
    virtual void clearLeaderboard(const std::string& name) = 0;
    virtual void saveLeaderboardSnapshot() = 0;

    // ---- Room info queries (global strand or corresponding room strand) ----
    // On the global strand these return a consistency snapshot.
    virtual std::vector<int> getRoomPlayers(int roomId) = 0;       // empty if room absent
    virtual int getRoomOwner(int roomId) = 0;                      // -1 if room absent
    virtual int getRoomPlayerCount(int roomId) = 0;                // 0 if room absent/empty
    virtual std::vector<uint8_t> getRoomMetadata(int roomId) = 0;  // empty if room absent
    virtual std::string getRoomLabel(int roomId) = 0;              // empty if room absent
    virtual std::vector<RoomSummary> getRoomList(const std::string& label,
                                                  int minSize, int maxSize, int limit) = 0;  // global strand only

    // ---- Player info queries (global strand only) ----
    virtual int getPlayerRoomId(int playerId) = 0;    // -1 if not in a room
    virtual std::string getPlayerIp(int playerId) = 0;
    virtual bool isPlayerOnline(int playerId) = 0;
    virtual int64_t getServerTime() = 0;              // ms, system clock, display only

    // ---- Serialization (pure functions, any strand) ----
    virtual std::shared_ptr<google::protobuf::MessageLite> decodeMessage(int msgId, const std::string& protoName, const std::vector<uint8_t>& data) = 0;
    virtual std::vector<uint8_t> encodeMessage(const std::string& protoName, const google::protobuf::MessageLite& msg) = 0;

    // ---- Player data management (global strand or room strand) ----
    virtual void markDirty(int playerId) = 0;
    virtual void savePlayerData(int playerId) = 0;
    virtual void batchSavePlayers(const std::vector<int>& playerIds) = 0;

    // ---- Player profile (global strand only) ----
    // Online players read from memory; offline players read DB synchronously.
    virtual void updateProfile(int playerId, const std::string& displayName,
                               const std::string& avatarUrl, const std::string& language,
                               const std::string& metadata = "") = 0;
    virtual PlayerProfile getPlayerProfile(int playerId) = 0;

    // ---- Currency wallet (global strand only) ----
    // Online players read from memory; offline players read DB synchronously.
    virtual std::string getWallet(int playerId) = 0;
    // Returns false if insufficient balance (error 4001) or bad params.
    virtual bool updateWallet(int playerId, const std::string& currency,
                              int64_t amount, const std::string& op) = 0;
    // All succeed -> true; any player insufficient -> false (auto-rollback).
    virtual bool batchUpdateWallet(const std::vector<int>& playerIds,
                                   const std::string& currency, int64_t amount,
                                   const std::string& op) = 0;
    // Returns: 0 success, 4001 insufficient, 5002 version conflict,
    //          4003 hook rejected.
    virtual int purchaseItem(int playerId, const std::string& itemId, int64_t price,
                             const std::string& currency, int64_t expectedVersion = -1) = 0;

    // ---- Session management (global strand only) ----
    virtual std::vector<SessionInfo> getActiveSessions(int playerId) = 0;
    virtual bool revokeSession(int playerId, const std::string& tokenHash) = 0;  // false = session absent

    // ---- Notification system ----
    // sendNotification*: global strand or room strand.
    // getNotifications/markNotificationsRead/deleteNotifications: global strand only.
    virtual void sendNotification(int playerId, int code, const std::string& content, bool persistent) = 0;
    virtual void sendNotificationBatch(const std::vector<int>& playerIds, int code, const std::string& content, bool persistent) = 0;
    virtual std::vector<Notification> getNotifications(int playerId, int64_t cursor, int limit) = 0;
    virtual void markNotificationsRead(int playerId, const std::vector<int64_t>& notificationIds) = 0;
    virtual void deleteNotifications(int playerId, int64_t beforeTime) = 0;  // exclusive notification-id cursor (<=0 deletes all)

    // ---- Chat channels ----
    // joinChannel/leaveChannel/sendChannelMessage: global strand or room strand.
    // getChannelHistory: global strand only.
    virtual void joinChannel(const std::string& channelId) = 0;
    virtual void leaveChannel(const std::string& channelId) = 0;
    virtual void sendChannelMessage(const std::string& channelId, const std::string& message) = 0;
    virtual std::vector<ChatMessage> getChannelHistory(const std::string& channelId, int64_t beforeTime, int count) = 0;  // beforeTime = exclusive message-id cursor (<=0 = most recent)

    // ---- Tournament (global strand only) ----
    virtual std::string createTournament(const TournamentConfig& config) = 0;  // returns tournamentId (UUID v4)
    virtual void cancelTournament(const std::string& tournamentId) = 0;
    virtual void joinTournament(const std::string& tournamentId) = 0;
    virtual void submitTournamentScore(const std::string& tournamentId, int playerId, int64_t score, const std::vector<uint8_t>& metadata) = 0;
    virtual TournamentInfo getTournamentInfo(const std::string& tournamentId) = 0;  // empty tournamentId field if not found
    virtual std::vector<TournamentInfo> getTournamentList(int status) = 0;  // 0-3 by status, -1 = all

    // ---- Storage engine (global strand only) ----
    // Both writes and reads are SYNC-BLOCKING: StorageEngine::writeStorageObject
    // uses db_io.post_sync_write() and blocks the calling strand until db_io
    // returns (or the 2000ms budget expires), because it must return a bool
    // result (version conflict / rejection). Writes are only "async" in the
    // sense that they execute on the db_io thread, not the caller's thread.
    // Reads use post_read() and are likewise sync-blocking.
    virtual bool writeStorageObject(const std::string& collection, const std::string& key,
                                    const std::vector<uint8_t>& value, int permission,
                                    int64_t expectedVersion = -1) = 0;  // false = version conflict (5002)
    virtual bool readStorageObject(const std::string& collection, int ownerId, const std::string& key,
                                   std::vector<uint8_t>& outValue) = 0;  // false = absent or permission denied
    virtual std::vector<StorageObject> readStorageObjects(const std::string& collection, int ownerId, const std::vector<std::string>& keys) = 0;
    virtual std::vector<StorageObject> listStorageObjects(const std::string& collection, int ownerId, int limit, int64_t cursor) = 0;
    virtual void deleteStorageObject(const std::string& collection, const std::string& key) = 0;
    virtual void deleteStorageObjects(const std::string& collection, const std::vector<std::string>& keys) = 0;

    // ---- Logging (any thread) ----
    virtual void log(int level, const std::string& message) = 0;
    // Section 7: pre-check whether a record at `level` would be emitted, so the
    // plugin can avoid expensive message string construction when filtered.
    // Any thread.
    virtual bool wouldLog(int level) = 0;
    // Section 7: parse a level name ("DEBUG".."FATAL") into the numeric level.
    // Returns false on unknown strings. Any thread.
    virtual bool parseLevel(const std::string& name, int& outLevel) = 0;

    // ---- HTTP request (async, any strand; callback posted to caller strand) ----
    virtual void httpRequest(const HttpRequest& req, std::function<void(const HttpResponse&)> callback) = 0;

    // ---- Account management (global strand only) ----
    // deleteAccount async-posts to db_io; exportAccount reads DB synchronously.
    virtual void deleteAccount(int playerId) = 0;
    virtual std::string exportAccount(int playerId) = 0;
    // changePassword: synchronous wrapper around the async AccountEngine
    // change_password. bcrypt verify+hash runs inline on the global strand
    // (acceptable for the test_plugin RPC path; section 2.1 has no client
    // message ID for changePassword). Returns 0 / 1002 / 1004 / 1010 / 1011.
    virtual int changePassword(int playerId, const std::string& oldPassword,
                               const std::string& newPassword) = 0;

    // ---- Wallet ledger (global strand only, sync DB read) ----
    virtual std::vector<LedgerEntry> getWalletLedger(int playerId, int limit, int64_t cursor) = 0;

    // ---- Room signal (global strand only) ----
    // Sends a custom signal to a room, triggering the onRoomSignal hook.
    virtual bool sendRoomSignal(int roomId, const std::string& signalData) = 0;

    // ---- Utility functions (pure functions, any strand) ----
    virtual std::string generateUuid() = 0;  // UUID v4 via OpenSSL RAND_bytes
    virtual int64_t getNextCronTime(const std::string& cronExpr, int64_t fromTimestamp) = 0;  // next cron fire time
    virtual std::string base64Encode(const std::vector<uint8_t>& data) = 0;
    virtual std::vector<uint8_t> base64Decode(const std::string& str) = 0;
    virtual std::string sha256Hash(const std::string& input) = 0;
};

}  // namespace galaxy
