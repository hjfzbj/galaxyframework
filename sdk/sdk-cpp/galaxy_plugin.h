/**
 * @file galaxy_plugin.h
 * @brief GalaxyFramework C plugin SDK (sections 6.4 / 6.7 of server_design.md).
 *
 * Pure C ABI header. Game developers implement a dynamically-loaded plugin
 * (.so / .dll) that exports `galaxy_plugin_init` and `galaxy_plugin_shutdown`.
 * At load time the framework calls `galaxy_plugin_init`, passing a
 * `const GalaxyAPI*` function table (section 6.7 contract 3: the pointer is
 * valid for the plugin's entire lifetime). The plugin registers business
 * message handlers via `api->register_handler` and returns a `GalaxyHooks`
 * table of hook callbacks that the framework invokes at the corresponding
 * events.
 *
 * ABI contracts (section 6.7):
 *   1. 8-byte natural alignment via #pragma pack(push, 8); all hook and API
 *      function pointers use GALAXY_CDECL; enums are fixed 32-bit int.
 *   2. Cross-boundary dynamic memory uses galaxy_malloc / galaxy_free.
 *      Memory returned from hooks transfers ownership to the framework.
 *   3. The GalaxyAPI pointer is valid for the plugin's entire lifetime.
 *   4. ABI compatibility: within the same major version, structs and hooks
 *      may only be appended at the end.
 *   5. Plugins may only #include this header (no other framework headers).
 *   6. `get_api` is reserved for future API-subset extension to preserve ABI.
 *
 * Pointer validity (section 6.4): all strings and binary pointers passed
 * INTO hooks are valid ONLY for the duration of the hook call. The plugin
 * MUST NOT cache such pointers beyond the call; if it needs the data later
 * it must copy it. Strings are UTF-8 encoded (section 6.4).
 *
 * Threading (section 6.1 / 6.2): every hook documents the strand it runs on.
 * The plugin MUST respect these strand contracts (e.g. a hook documented as
 * "global strand only" must not touch room-internal state, and must not call
 * APIs restricted to a different strand).
 */
#ifndef GALAXY_PLUGIN_H
#define GALAXY_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

/// ABI alignment (section 6.7 contract 1). All structs in this header are
/// 8-byte aligned. Function pointers use GALAXY_CDECL.
#pragma pack(push, 8)

/** @brief Calling-convention macro applied to all hook and API function
 *         pointers (section 6.7 contract 1). Expands to __cdecl on Windows
 *         and to nothing elsewhere. */
#if defined(_WIN32)
    #define GALAXY_CDECL __cdecl
#else
    #define GALAXY_CDECL
#endif

/** @brief Symbol export annotation for the plugin entry points.
 *
 * Plugins are built as MODULE libraries; with the recommended hidden
 * visibility preset only symbols marked GALAXY_PLUGIN_EXPORT are visible to
 * the host's dlopen/GetProcAddress. Applying this to galaxy_plugin_init /
 * galaxy_plugin_shutdown guarantees the host can resolve them regardless of
 * the plugin's default visibility setting.
 */
#if defined(_WIN32)
    #define GALAXY_PLUGIN_EXPORT __declspec(dllexport)
#else
    #define GALAXY_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/// ABI version (section 6.7 contract 4). The major version gates plugin ABI
/// compatibility; within a major version structs/hooks may only be appended.
/// Bumped only on incompatible changes. The plugin is responsible for
/// checking compatibility against these values in galaxy_plugin_init.
/** @brief Major ABI version. Incremented on incompatible changes. */
#define GALAXY_ABI_VERSION_MAJOR 0
/** @brief Minor ABI version. Incremented for append-only extensions. */
#define GALAXY_ABI_VERSION_MINOR 3

/** @brief Log severity level (section 7: 0=DEBUG, 1=INFO, 2=WARN, 3=ERROR,
 *         4=FATAL). Fixed 32-bit int (section 6.7 contract 1). */
typedef int32_t GalaxyLogLevel;
/* Section 6.7 contract 1: "enums are fixed 32-bit int".
 *
 * The underlying type is pinned explicitly in C++ (C++11 fixed underlying
 * type). C has no equivalent syntax before C23, and this header must stay
 * compilable by a plain C compiler (examples/test_plugin/bad_plugin*.c are C
 * translation units), so the C side keeps the classic unscoped enum.
 *
 * ABI impact: none. The enum is anonymous, so no struct field or function
 * parameter is ever declared with its type — the constants are only ever
 * converted to GalaxyLogLevel (int32_t) or int. All values are 0..4, so the
 * signed/unsigned difference between the C and C++ branches is immaterial. */
#ifdef __cplusplus
enum : int32_t {
#else
enum {
#endif
    GALAXY_LOG_DEBUG = 0, /**< Debug-level messages. */
    GALAXY_LOG_INFO  = 1, /**< Informational messages. */
    GALAXY_LOG_WARN  = 2, /**< Warning conditions. */
    GALAXY_LOG_ERROR = 3, /**< Error conditions. */
    GALAXY_LOG_FATAL = 4, /**< Fatal errors. */
};

/**
 * @brief Execution context passed to every hook (section 6.5).
 *
 * Mirrors the C++ RuntimeContext. All strings are UTF-8, non-null-terminated
 * fields carry an explicit length; null-terminated convenience fields exist
 * for fields that are always short (clientIp, executionMode, serverVersion).
 */
typedef struct GalaxyRuntimeContext {
    int32_t  playerId;            ///< 0 for server-internal calls
    int32_t  sessionId;           ///< 0 for non-connection context
    const char* clientIp;         ///< null-terminated UTF-8, valid during call
    int32_t  clientPort;
    const char* executionMode;    ///< null-terminated: "rpc","before","after",
                                  ///< "match","matchmaker","leaderboard_reset",
                                  ///< "tournament_end","timer","cron"
    int32_t  roomId;              ///< 0 if not in a room
    int64_t  serverTime;          ///< ms since epoch (system clock)
    const char* serverVersion;    ///< null-terminated UTF-8
} GalaxyRuntimeContext;

/**
 * @brief Match pool entry summary (section 6.2 auxiliary struct).
 *
 * Mirrors the C++ MatchEntrySummary. userMatchData may be NULL when
 * userMatchDataLen == 0.
 */
typedef struct GalaxyMatchEntry {
    int32_t  playerId;
    int32_t  requiredPlayers;
    int64_t  enterTime;
    const uint8_t* userMatchData;
    int32_t  userMatchDataLen;
    const char* matchCriteria;    ///< null-terminated UTF-8, may be empty
} GalaxyMatchEntry;

/**
 * @brief Room summary (section 2.2). Returned by getRoomList.
 */
typedef struct GalaxyRoomSummary {
    int32_t  roomId;
    const char* category;         ///< null-terminated UTF-8
    int32_t  currentPlayers;
    int32_t  maxPlayers;
    int32_t  state;               ///< 0=PREPARING, 1=PLAYING
    int32_t  encrypted;           ///< 0=false, 1=true
    int32_t  locked;              ///< 0=false, 1=true
    const char* label;            ///< null-terminated UTF-8
} GalaxyRoomSummary;

/**
 * @brief Player profile (section 2.1). Returned by getPlayerProfile.
 */
typedef struct GalaxyPlayerProfile {
    int32_t  playerId;
    const char* displayName;
    const char* avatarUrl;
    const char* language;
    const char* metadata;
} GalaxyPlayerProfile;

/**
 * @brief Notification record (section 2.7).
 */
typedef struct GalaxyNotification {
    int64_t id;
    int32_t code;
    const char* content;
    int32_t senderId;
    int64_t createdAt;
    int32_t readFlag;             ///< 0=false, 1=true
} GalaxyNotification;

/**
 * @brief Session info (section 2.1).
 */
typedef struct GalaxySessionInfo {
    const char* tokenHash;
    int64_t createdAt;
    int64_t lastActiveAt;
    const char* clientIp;
} GalaxySessionInfo;

/**
 * @brief Chat message record (section 2.4).
 */
typedef struct GalaxyChatMessage {
    int64_t id;
    const char* channelId;
    int32_t senderId;
    const char* message;
    int64_t timestamp;
} GalaxyChatMessage;

/**
 * @brief Tournament config (section 2.8). Used by createTournament.
 */
typedef struct GalaxyTournamentConfig {
    const char* name;
    const char* sortOrder;        ///< "asc" or "desc"
    int64_t startTime;            ///< Unix seconds, 0 = immediate
    int32_t duration;             ///< seconds
    int32_t maxAttempts;          ///< 0 = unlimited
    int32_t joinRequired;         ///< 0=false, 1=true
    int32_t maxPlayers;           ///< 0 = unlimited
    const char* resetSchedule;    ///< cron expression, may be empty
} GalaxyTournamentConfig;

/**
 * @brief Tournament info (section 2.8). Returned by getTournamentInfo.
 */
typedef struct GalaxyTournamentInfo {
    const char* tournamentId;
    const char* name;
    int32_t status;               ///< 0=SCHEDULED,1=ACTIVE,2=ENDED,3=CANCELED
    const char* sortOrder;
    int64_t startTime;
    int32_t duration;
    int32_t maxAttempts;
    int32_t joinRequired;
    int32_t maxPlayers;
    int32_t currentPlayers;
} GalaxyTournamentInfo;

/**
 * @brief Storage object record (section 5).
 */
typedef struct GalaxyStorageObject {
    int64_t id;
    const char* collection;
    const char* key;
    int32_t ownerId;
    const uint8_t* value;
    int32_t valueLen;
    int32_t permission;
    int64_t version;
    int64_t createdAt;
    int64_t updatedAt;
} GalaxyStorageObject;

/** @brief HTTP header name/value pair (section 3.1). */
typedef struct GalaxyHttpHeader {
    const char* name;
    const char* value;
} GalaxyHttpHeader;

/**
 * @brief HTTP request descriptor (section 3.1).
 *
 * headers is an array of GalaxyHttpHeader (count = headerCount).
 */
typedef struct GalaxyHttpRequest {
    const char* url;
    const char* method;           ///< "GET","POST","PUT","DELETE"
    const GalaxyHttpHeader* headers;
    int32_t headerCount;
    const uint8_t* body;
    int32_t bodyLen;
    int32_t connectTimeoutMs;     ///< default 3000
    int32_t totalTimeoutMs;       ///< default 10000
} GalaxyHttpRequest;

/** @brief HTTP response descriptor (section 3.1). */
typedef struct GalaxyHttpResponse {
    int32_t statusCode;
    const GalaxyHttpHeader* headers;
    int32_t headerCount;
    const uint8_t* body;
    int32_t bodyLen;
    const char* error;            ///< non-empty = request failure
} GalaxyHttpResponse;

/**
 * @brief Ledger entry (section 2.1).
 */
typedef struct GalaxyLedgerEntry {
    int64_t id;
    int32_t playerId;
    const char* currency;
    int64_t amount;               ///< positive = increment, negative = decrement
    const char* metadata;         ///< JSON
    int64_t timestamp;
} GalaxyLedgerEntry;

/**
 * @brief Opaque buffer type returned by hooks that produce variable-length data.
 *
 * The plugin allocates via galaxy_malloc; the framework frees via galaxy_free
 * (section 6.7 contract 2). A NULL pointer means "no data" (e.g. no response,
 * no save payload).
 */
typedef struct GalaxyBuffer {
    uint8_t* data;                ///< NULL = empty
    int32_t  length;              ///< 0 when data is NULL
} GalaxyBuffer;

/// Variable-length struct-array buffer layout.
///
/// Several GalaxyAPI functions return a GalaxyBuffer that contains a variable
/// number of C structs (e.g. GalaxyRoomSummary, GalaxySessionInfo). Because
/// the structs carry string pointers into trailing backing storage, the
/// plugin cannot derive the entry count from `length` alone. Such buffers
/// therefore use the following layout:
///
///     [ int32_t count ][ count structs ][ string/bytes backing storage ]
///
/// `count` is the number of structs; the plugin reads it from the first 4
/// bytes, then indexes the struct array starting at offset 4. `length` is
/// the TOTAL byte count (including the 4-byte count prefix). When there are
/// no entries, data is NULL and length is 0 (no prefix is written).
///
/// Functions returning simple homogeneous arrays (int32_t / int64_t) and
/// self-delimiting strings (null-terminated, concatenated) do NOT use this
/// layout; they document their own encoding inline.

/// Hook table (section 6.2). The plugin fills this struct in
/// galaxy_plugin_init and returns it to the framework. Mandatory hooks
/// (marked in the spec with "= 0") MUST be non-NULL; the framework refuses
/// to start if any mandatory hook is NULL. Optional hooks (onChatMessage,
/// onBeforeMessage, onAfterMessage) may be NULL, in which case the framework
/// applies the default behaviour (pass-through / no-op).
///
/// Every hook receives `const GalaxyRuntimeContext* ctx` as its first
/// argument (section 6.5). ctx is valid only for the duration of the call.
///
/// Return-value ownership: hooks that return GalaxyBuffer or char* transfer
/// ownership of the pointed-to memory to the framework, which frees it via
/// galaxy_free. The plugin MUST allocate such memory with galaxy_malloc.

/**
 * @brief Lifecycle hook (section 6.2): version check during the handshake.
 *
 * onVersionCheck ctx comes from the handshake connection: playerId=0,
 * sessionId=0, clientIp/port are the peer.
 * @param ctx Runtime context (valid only during the call).
 * @param clientVersion Client-reported version string.
 * @return 1 to accept the connection, 0 to reject.
 */
typedef int32_t (GALAXY_CDECL *GalaxyOnVersionCheckFn)(
    const GalaxyRuntimeContext* ctx, const char* clientVersion);
/** @brief Lifecycle hook (section 6.2): a new account was registered.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Newly registered player id. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerRegisteredFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId);
/** @brief Lifecycle hook (section 6.2): device-based authentication.
 *  @param ctx Runtime context (valid only during the call).
 *  @param deviceId Device identifier.
 *  @param playerId Authenticated player id. */
typedef void (GALAXY_CDECL *GalaxyOnDeviceAuthFn)(
    const GalaxyRuntimeContext* ctx, const char* deviceId, int32_t playerId);
/** @brief Lifecycle hook (section 6.2): custom authentication.
 *  @param ctx Runtime context (valid only during the call).
 *  @param customId Custom identifier supplied by the client.
 *  @param playerId Authenticated player id. */
typedef void (GALAXY_CDECL *GalaxyOnCustomAuthFn)(
    const GalaxyRuntimeContext* ctx, const char* customId, int32_t playerId);
/** @brief Lifecycle hook (section 6.2): player data loaded.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Loaded player id.
 *  @param data Legacy save blob (may be NULL).
 *  @param dataLen Length of data in bytes. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerLoadedFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId,
    const uint8_t* data, int32_t dataLen);
/**
 * @brief Lifecycle hook (section 6.2): persist player save data.
 *
 * Returns a GalaxyBuffer (ownership transferred to framework). data==NULL
 * means "no save data".
 * @param ctx Runtime context (valid only during the call).
 * @param playerId Player id to save.
 * @return GalaxyBuffer allocated via galaxy_malloc; data==NULL means no save.
 */
typedef GalaxyBuffer (GALAXY_CDECL *GalaxyOnPlayerSaveFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId);

/// Room events (section 6.2).
/** @brief Room event hook (section 6.2): before room creation.
 *  @param ctx Runtime context (valid only during the call).
 *  @param creatorId Player creating the room.
 *  @param category Room category.
 *  @param maxPlayers Maximum player count.
 *  @param encrypted 1=encrypted, 0=plain.
 *  @param metadata Room metadata blob (may be NULL).
 *  @param metadataLen Length of metadata in bytes.
 *  @param label Room label string.
 *  @return Non-zero to allow creation, 0 to deny. */
typedef int32_t (GALAXY_CDECL *GalaxyOnBeforeRoomCreateFn)(
    const GalaxyRuntimeContext* ctx, int32_t creatorId, const char* category,
    int32_t maxPlayers, int32_t encrypted,
    const uint8_t* metadata, int32_t metadataLen, const char* label);
/** @brief Room event hook (section 6.2): room was created.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId New room id.
 *  @param category Room category.
 *  @param maxPlayers Maximum player count.
 *  @param metadata Room metadata blob (may be NULL).
 *  @param metadataLen Length of metadata in bytes.
 *  @param label Room label string. */
typedef void (GALAXY_CDECL *GalaxyOnRoomCreatedFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, const char* category,
    int32_t maxPlayers,
    const uint8_t* metadata, int32_t metadataLen, const char* label);
/** @brief Room event hook (section 6.2): room was destroyed.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Destroyed room id. */
typedef void (GALAXY_CDECL *GalaxyOnRoomDestroyedFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId);
/** @brief Room event hook (section 6.2): before a player enters a room.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerId Player id entering.
 *  @return Non-zero to allow entry, 0 to deny. */
typedef int32_t (GALAXY_CDECL *GalaxyOnBeforePlayerEnterRoomFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId);
/** @brief Room event hook (section 6.2): a player entered a room.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerId Player id that entered. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerEnterRoomFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId);
/**
 * @brief Room event hook (section 6.2): before a player leaves a room.
 *
 * kickedFlag: 1=evicted, 0=voluntary. Return 0 to block.
 * @param ctx Runtime context (valid only during the call).
 * @param roomId Room id.
 * @param playerId Player id leaving.
 * @param kickedFlag 1=evicted, 0=voluntary.
 * @return 0 to block the leave, non-zero to allow.
 */
typedef int32_t (GALAXY_CDECL *GalaxyOnBeforePlayerLeaveRoomFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId,
    int32_t kickedFlag);
/** @brief Room event hook (section 6.2): a player left a room.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerId Player id that left.
 *  @param kickedFlag 1=evicted, 0=voluntary. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerLeaveRoomFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId,
    int32_t kickedFlag);
/** @brief Room event hook (section 6.2): a player was kicked.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerId Player id that was kicked.
 *  @param kickerId Player id who issued the kick.
 *  @param reason Kick reason code. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerKickedFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId,
    int32_t kickerId, int32_t reason);
/** @brief Room event hook (section 6.2): room owner changed.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param newOwnerId New owner player id. */
typedef void (GALAXY_CDECL *GalaxyOnRoomOwnerChangedFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t newOwnerId);

/// Ready state (section 6.2).
/** @brief Ready state hook (section 6.2): a player's ready flag changed.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerId Player id.
 *  @param isReadyFlag 1=ready, 0=not ready. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerReadyChangedFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId, int32_t playerId,
    int32_t isReadyFlag);

/// Game events (section 6.2).
/** @brief Game event hook (section 6.2): before a game starts.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerIds Array of participant player ids.
 *  @param playerCount Number of participants.
 *  @return Non-zero to allow the game to start, 0 to deny. */
typedef int32_t (GALAXY_CDECL *GalaxyOnBeforeGameStartFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId,
    const int32_t* playerIds, int32_t playerCount);
/** @brief Game event hook (section 6.2): a game started.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param playerIds Array of participant player ids.
 *  @param playerCount Number of participants. */
typedef void (GALAXY_CDECL *GalaxyOnGameStartFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId,
    const int32_t* playerIds, int32_t playerCount);
/** @brief Game event hook (section 6.2): a game ended.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param resultData Game result blob (may be NULL).
 *  @param resultDataLen Length of resultData in bytes. */
typedef void (GALAXY_CDECL *GalaxyOnGameEndFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId,
    const uint8_t* resultData, int32_t resultDataLen);

/// Connection events (section 6.2).
/** @brief Connection event hook (section 6.2): a player disconnected.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Player id.
 *  @param roomId Room id (0 if not in a room).
 *  @param intentionalFlag 1=intentional, 0=unexpected. */
typedef void (GALAXY_CDECL *GalaxyOnPlayerDisconnectedFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, int32_t roomId,
    int32_t intentionalFlag);
/** @brief Connection event hook (section 6.2): a player reconnected.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Player id.
 *  @param roomId Room id (0 if not in a room). */
typedef void (GALAXY_CDECL *GalaxyOnPlayerReconnectedFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, int32_t roomId);

/// Timer callbacks (section 6.2).
/** @brief Timer callback hook (section 6.2): a timer fired.
 *  @param ctx Runtime context (valid only during the call).
 *  @param timerId Timer identifier. */
typedef void (GALAXY_CDECL *GalaxyOnTimerFn)(
    const GalaxyRuntimeContext* ctx, uint64_t timerId);
/** @brief Timer callback hook (section 6.2): a cron job fired.
 *  @param ctx Runtime context (valid only during the call).
 *  @param jobId Cron job identifier. */
typedef void (GALAXY_CDECL *GalaxyOnCronJobFn)(
    const GalaxyRuntimeContext* ctx, uint64_t jobId);

/// Match events (section 6.2).
/** @brief Match event hook (section 6.2): a player was enqueued for matching.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Player id.
 *  @param requiredPlayers Players needed for a match.
 *  @param userMatchData Caller-supplied match data blob (may be NULL).
 *  @param userMatchDataLen Length of userMatchData in bytes.
 *  @param matchCriteria Match criteria string. */
typedef void (GALAXY_CDECL *GalaxyOnMatchEnqueuedFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId,
    int32_t requiredPlayers,
    const uint8_t* userMatchData, int32_t userMatchDataLen,
    const char* matchCriteria);
/**
 * @brief Match event hook (section 6.2): produce a match from the queue.
 *
 * Returns a player-id list. The plugin allocates the int32_t array via
 * galaxy_malloc; the framework frees it. data==NULL or count==0 means "no
 * match this round".
 * @param ctx Runtime context (valid only during the call).
 * @param entries Current match queue entries.
 * @param entryCount Number of entries.
 * @param requiredPlayers Players needed for a match.
 * @return GalaxyBuffer of int32_t player ids; data==NULL or count==0 = no match.
 */
typedef GalaxyBuffer (GALAXY_CDECL *GalaxyOnMatchRequestFn)(
    const GalaxyRuntimeContext* ctx,
    const GalaxyMatchEntry* entries, int32_t entryCount,
    int32_t requiredPlayers);
/**
 * @brief Match event hook (section 6.2): expand match criteria.
 *
 * Returns a null-terminated UTF-8 string allocated via galaxy_malloc; the
 * framework frees it. NULL or empty string means "match all".
 * @param ctx Runtime context (valid only during the call).
 * @param currentCriteria Current criteria string.
 * @param round Matchmaking round number.
 * @return Expanded criteria string; NULL or empty means "match all".
 */
typedef char* (GALAXY_CDECL *GalaxyOnMatchCriteriaExpandFn)(
    const GalaxyRuntimeContext* ctx, const char* currentCriteria,
    int32_t round);
/** @brief Match event hook (section 6.2): a match was canceled.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Player id.
 *  @param reason Cancellation reason code. */
typedef void (GALAXY_CDECL *GalaxyOnMatchCanceledFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, int32_t reason);
/** @brief Match event hook (section 6.2): a match was formed.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerIds Array of matched player ids.
 *  @param playerCount Number of matched players. */
typedef void (GALAXY_CDECL *GalaxyOnMatchSuccessFn)(
    const GalaxyRuntimeContext* ctx,
    const int32_t* playerIds, int32_t playerCount);

/// Server shutdown (section 6.2).
/** @brief Server shutdown hook (section 6.2).
 *  @param ctx Runtime context (valid only during the call). */
typedef void (GALAXY_CDECL *GalaxyOnServerShutdownFn)(
    const GalaxyRuntimeContext* ctx);

/**
 * @brief Chat filter hook (section 6.2, optional).
 *
 * Returns a null-terminated UTF-8 string allocated via galaxy_malloc; the
 * framework frees it. Return NULL to drop the message (no broadcast /
 * persist).
 * @param ctx Runtime context (valid only during the call).
 * @param playerId Sender player id.
 * @param channelId Channel identifier.
 * @param message Original message text.
 * @return Filtered message string; NULL to drop the message.
 */
typedef char* (GALAXY_CDECL *GalaxyOnChatMessageFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId,
    const char* channelId, const char* message);

/// Tournament events (section 6.2).
/** @brief Tournament event hook (section 6.2): a tournament ended.
 *  @param ctx Runtime context (valid only during the call).
 *  @param tournamentId Tournament identifier. */
typedef void (GALAXY_CDECL *GalaxyOnTournamentEndedFn)(
    const GalaxyRuntimeContext* ctx, const char* tournamentId);

/// Leaderboard reset event (section 6.2).
/** @brief Leaderboard reset hook (section 6.2): a leaderboard was reset.
 *  @param ctx Runtime context (valid only during the call).
 *  @param name Leaderboard name. */
typedef void (GALAXY_CDECL *GalaxyOnLeaderboardResetFn)(
    const GalaxyRuntimeContext* ctx, const char* name);

/**
 * @brief Purchase event hook (section 6.2). Runs synchronously on the global strand.
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Purchasing player id.
 *  @param itemId Item identifier.
 *  @param price Price amount.
 *  @param currency Currency code.
 *  @return Non-zero to approve the purchase, 0 to deny.
 */
typedef int32_t (GALAXY_CDECL *GalaxyOnPurchaseItemFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, const char* itemId,
    int64_t price, const char* currency);

/** @brief Room signal hook (section 6.2). Runs on the room strand.
 *  @param ctx Runtime context (valid only during the call).
 *  @param roomId Room id.
 *  @param signalData Signal payload string. */
typedef void (GALAXY_CDECL *GalaxyOnRoomSignalFn)(
    const GalaxyRuntimeContext* ctx, int32_t roomId,
    const char* signalData);

/**
 * @brief RPC request hook (section 6.2 / 6.3).
 *
 * Returns a GalaxyBuffer (ownership transferred). data==NULL means "no
 * response".
 * @param ctx Runtime context (valid only during the call).
 * @param playerId Calling player id.
 * @param rpcId RPC endpoint identifier.
 * @param payload Request payload bytes (may be NULL).
 * @param payloadLen Length of payload in bytes.
 * @return GalaxyBuffer response; data==NULL means "no response".
 */
typedef GalaxyBuffer (GALAXY_CDECL *GalaxyOnRpcRequestFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, const char* rpcId,
    const uint8_t* payload, int32_t payloadLen);

/**
 * @brief Message before hook (section 6.3, optional).
 *
 * Returns a GalaxyBuffer (ownership transferred). data==NULL means intercept
 * (error code 3).
 * @param ctx Runtime context (valid only during the call).
 * @param playerId Sending player id.
 * @param msgId Message identifier.
 * @param data Request payload bytes (may be NULL).
 * @param dataLen Length of data in bytes.
 * @return GalaxyBuffer; data==NULL means intercept (error code 3).
 */
typedef GalaxyBuffer (GALAXY_CDECL *GalaxyOnBeforeMessageFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, int32_t msgId,
    const uint8_t* data, int32_t dataLen);
/** @brief Message after hook (section 6.3, optional).
 *  @param ctx Runtime context (valid only during the call).
 *  @param playerId Sending player id.
 *  @param msgId Message identifier.
 *  @param requestData Original request bytes (may be NULL).
 *  @param requestDataLen Length of requestData in bytes.
 *  @param responseData Response bytes produced (may be NULL).
 *  @param responseDataLen Length of responseData in bytes. */
typedef void (GALAXY_CDECL *GalaxyOnAfterMessageFn)(
    const GalaxyRuntimeContext* ctx, int32_t playerId, int32_t msgId,
    const uint8_t* requestData, int32_t requestDataLen,
    const uint8_t* responseData, int32_t responseDataLen);

/**
 * @brief Hook table (section 6.2).
 *
 * The plugin fills this struct in galaxy_plugin_init and returns it to the
 * framework. Fields marked [mandatory] MUST be non-NULL; fields marked
 * [optional] may be NULL (framework applies defaults).
 */
typedef struct GalaxyHooks {
    /// @name Lifecycle
    GalaxyOnVersionCheckFn          onVersionCheck;          ///< [mandatory]
    GalaxyOnPlayerRegisteredFn      onPlayerRegistered;      ///< [mandatory]
    GalaxyOnDeviceAuthFn            onDeviceAuth;            ///< [mandatory]
    GalaxyOnCustomAuthFn            onCustomAuth;            ///< [mandatory]
    GalaxyOnPlayerLoadedFn          onPlayerLoaded;          ///< [mandatory]
    GalaxyOnPlayerSaveFn            onPlayerSave;            ///< [mandatory]
    /// @name Room events
    GalaxyOnBeforeRoomCreateFn      onBeforeRoomCreate;      ///< [mandatory]
    GalaxyOnRoomCreatedFn           onRoomCreated;           ///< [mandatory]
    GalaxyOnRoomDestroyedFn         onRoomDestroyed;         ///< [mandatory]
    GalaxyOnBeforePlayerEnterRoomFn onBeforePlayerEnterRoom; ///< [mandatory]
    GalaxyOnPlayerEnterRoomFn       onPlayerEnterRoom;       ///< [mandatory]
    GalaxyOnBeforePlayerLeaveRoomFn onBeforePlayerLeaveRoom; ///< [mandatory]
    GalaxyOnPlayerLeaveRoomFn       onPlayerLeaveRoom;       ///< [mandatory]
    GalaxyOnPlayerKickedFn          onPlayerKicked;          ///< [mandatory]
    GalaxyOnRoomOwnerChangedFn      onRoomOwnerChanged;      ///< [mandatory]
    /// @name Ready state
    GalaxyOnPlayerReadyChangedFn    onPlayerReadyChanged;    ///< [mandatory]
    /// @name Game events
    GalaxyOnBeforeGameStartFn       onBeforeGameStart;       ///< [mandatory]
    GalaxyOnGameStartFn             onGameStart;             ///< [mandatory]
    GalaxyOnGameEndFn               onGameEnd;               ///< [mandatory]
    /// @name Connection events
    GalaxyOnPlayerDisconnectedFn    onPlayerDisconnected;    ///< [mandatory]
    GalaxyOnPlayerReconnectedFn     onPlayerReconnected;     ///< [mandatory]
    /// @name Timer callbacks
    GalaxyOnTimerFn                 onTimer;                 ///< [mandatory]
    GalaxyOnCronJobFn               onCronJob;               ///< [mandatory]
    /// @name Match events
    GalaxyOnMatchEnqueuedFn         onMatchEnqueued;         ///< [mandatory]
    GalaxyOnMatchRequestFn          onMatchRequest;          ///< [mandatory]
    GalaxyOnMatchCriteriaExpandFn   onMatchCriteriaExpand;   ///< [mandatory]
    GalaxyOnMatchCanceledFn         onMatchCanceled;         ///< [mandatory]
    GalaxyOnMatchSuccessFn          onMatchSuccess;          ///< [mandatory]
    /// @name Server shutdown
    GalaxyOnServerShutdownFn        onServerShutdown;        ///< [mandatory]
    /// @name Chat filter (optional; default pass-through)
    GalaxyOnChatMessageFn           onChatMessage;           ///< [optional]
    /// @name Tournament / leaderboard / purchase / signal / rpc
    GalaxyOnTournamentEndedFn       onTournamentEnded;       ///< [mandatory]
    GalaxyOnLeaderboardResetFn      onLeaderboardReset;      ///< [mandatory]
    GalaxyOnPurchaseItemFn          onPurchaseItem;          ///< [mandatory]
    GalaxyOnRoomSignalFn            onRoomSignal;            ///< [mandatory]
    GalaxyOnRpcRequestFn            onRpcRequest;            ///< [mandatory]
    /// @name Message before/after (optional; before default = pass-through,
    ///       after default = no-op)
    GalaxyOnBeforeMessageFn         onBeforeMessage;         ///< [optional]
    GalaxyOnAfterMessageFn          onAfterMessage;          ///< [optional]
} GalaxyHooks;

/// Forward declaration of the API table (full definition below).
typedef struct GalaxyAPI GalaxyAPI;

/**
 * @brief Business message handler signature (section 6.3).
 *
 * Registered via api->register_handler for msgId in 0x1000-0xFFFF. Returns a
 * GalaxyBuffer (ownership transferred to framework). data==NULL means "no
 * response". ctx is valid only during the call.
 * @param ctx Runtime context (valid only during the call).
 * @param playerId Calling player id.
 * @param data Request payload bytes (may be NULL).
 * @param dataLen Length of data in bytes.
 * @return GalaxyBuffer response; data==NULL means "no response".
 */
typedef GalaxyBuffer (GALAXY_CDECL *GalaxyBusinessHandler)(
    const GalaxyRuntimeContext* ctx, int32_t playerId,
    const uint8_t* data, int32_t dataLen);

/**
 * @brief HTTP request callback (section 3.1).
 *
 * Invoked asynchronously on the caller's strand. resp is valid only during
 * the call.
 * @param resp HTTP response (valid only during the call).
 * @param userdata Opaque pointer passed to httpRequest.
 */
typedef void (GALAXY_CDECL *GalaxyHttpCallback)(const GalaxyHttpResponse* resp,
                                                 void* userdata);

/**
 * @brief GalaxyAPI function table (section 6.1 / 6.3).
 *
 * Mirrors IGalaxyService. Every function pointer corresponds to one
 * IGalaxyService method. Strings and buffers passed IN are valid only for
 * the duration of the call.
 *
 * Return-value ownership: functions returning char* or GalaxyBuffer allocate
 * via galaxy_malloc; the plugin MUST free them via galaxy_free.
 *
 * Strand contracts (section 6.1) are documented per function. The plugin
 * MUST respect them; violating a strand contract is undefined behaviour.
 */
struct GalaxyAPI {
    /// @name ABI versioning (section 6.7 contract 4)
    int32_t abiVersionMajor;
    int32_t abiVersionMinor;

    /// @name Memory management (section 6.7 contract 2)
    /** @brief Allocate `size` bytes via the framework allocator. */
    void* (GALAXY_CDECL *galaxy_malloc)(size_t size);
    /** @brief Free memory previously allocated by galaxy_malloc. */
    void  (GALAXY_CDECL *galaxy_free)(void* ptr);

    /// @name Message registration (section 6.3)
    /**
     * @brief Register a business handler for msgId (0x1000-0xFFFF only).
     *
     * Out-of-range registration is fatal (framework terminates startup).
     * @param msgId Message id in 0x1000-0xFFFF.
     * @param handler Handler callback.
     */
    void (GALAXY_CDECL *register_handler)(uint16_t msgId, GalaxyBusinessHandler handler);
    /**
     * @brief Register an RPC function by rpcId (ASCII, max 64 bytes).
     * @param rpcId RPC endpoint identifier.
     */
    void (GALAXY_CDECL *register_rpc)(const char* rpcId);

    /// @name Basic communication (section 6.1)
    /**
     * @brief Send a message to a single player. Strand: global strand only.
     * @param playerId Target player id.
     * @param data Message bytes (may be NULL).
     * @param dataLen Length of data in bytes.
     */
    void (GALAXY_CDECL *sendMessage)(int32_t playerId, const uint8_t* data, int32_t dataLen);
    /**
     * @brief Broadcast a message to all players in a room.
     *
     * Strand: global strand or the corresponding room strand.
     * @param roomId Target room id.
     * @param data Message bytes (may be NULL).
     * @param dataLen Length of data in bytes.
     */
    void (GALAXY_CDECL *broadcastRoom)(int32_t roomId, const uint8_t* data, int32_t dataLen);
    /**
     * @brief Broadcast a message to all players in a room except one.
     *
     * Strand: global strand or the corresponding room strand.
     * @param roomId Target room id.
     * @param excludePlayerId Player id to exclude.
     * @param data Message bytes (may be NULL).
     * @param dataLen Length of data in bytes.
     */
    void (GALAXY_CDECL *broadcastRoomExclude)(int32_t roomId, int32_t excludePlayerId,
                                  const uint8_t* data, int32_t dataLen);
    /**
     * @brief Broadcast a message to a subset of players in a room.
     *
     * Strand: global strand or the corresponding room strand.
     * @param roomId Target room id.
     * @param playerIds Array of recipient player ids.
     * @param playerCount Number of recipients.
     * @param data Message bytes (may be NULL).
     * @param dataLen Length of data in bytes.
     */
    void (GALAXY_CDECL *broadcastRoomList)(int32_t roomId, const int32_t* playerIds,
                               int32_t playerCount,
                               const uint8_t* data, int32_t dataLen);
    /**
     * @brief Broadcast a message to all connected players. Strand: global strand only.
     * @param data Message bytes (may be NULL).
     * @param dataLen Length of data in bytes.
     */
    void (GALAXY_CDECL *broadcastGlobal)(const uint8_t* data, int32_t dataLen);

    /// @name Timers (section 6.1)
    /**
     * @brief Start a timer.
     *
     * startTimer: roomId valid -> room strand; roomId=-1 -> global strand.
     * Returns timerId; 0 = failure.
     * @param roomId Room id, or -1 for a global timer.
     * @param ms Interval in milliseconds.
     * @param repeatFlag Non-zero for a repeating timer.
     * @return Timer id; 0 = failure.
     */
    uint64_t (GALAXY_CDECL *startTimer)(int32_t roomId, int32_t ms, int32_t repeatFlag);
    /** @brief Cancel a previously started timer.
     *  @param timerId Timer id returned by startTimer. */
    void (GALAXY_CDECL *cancelTimer)(uint64_t timerId);
    /** @brief Schedule a cron job from a cron expression.
     *  @param cronExpr Standard 5-field cron expression.
     *  @return Job id; 0 = failure. */
    uint64_t (GALAXY_CDECL *scheduleCronJob)(const char* cronExpr);
    /** @brief Cancel a previously scheduled cron job.
     *  @param jobId Job id returned by scheduleCronJob. */
    void (GALAXY_CDECL *cancelCronJob)(uint64_t jobId);

    /// @name Room control (section 6.1)
    /** @brief End the game in a room.
     *  @param roomId Room id.
     *  @param resultData Game result blob (may be NULL).
     *  @param resultDataLen Length of resultData in bytes. */
    void (GALAXY_CDECL *endGame)(int32_t roomId, const uint8_t* resultData, int32_t resultDataLen);
    /** @brief Start the game in the caller's room (owner-only, PREPARING phase).
     *  @param playerId Owner player id initiating the start.
     *  @return err_code (0=Success, 2006=NotInRoom, 2007=NotOwner,
     *          2009=GameInProgress, 2015=NotReadyToStart). */
    int32_t (GALAXY_CDECL *startGame)(int32_t playerId);
    /** @brief Kick a player from a room.
     *  @param roomId Room id.
     *  @param playerId Player id to kick.
     *  @param reason Kick reason code. */
    void (GALAXY_CDECL *kickPlayerFromRoom)(int32_t roomId, int32_t playerId, int32_t reason);
    /** @brief Dismiss (destroy) a room.
     *  @param roomId Room id.
     *  @param reason Dismissal reason code. */
    void (GALAXY_CDECL *dismissRoom)(int32_t roomId, int32_t reason);
    /** @brief Lock a room (prevent new players from joining).
     *  @param roomId Room id. */
    void (GALAXY_CDECL *lockRoom)(int32_t roomId);
    /** @brief Unlock a room.
     *  @param roomId Room id. */
    void (GALAXY_CDECL *unlockRoom)(int32_t roomId);
    /** @brief Set a room's metadata blob.
     *  @param roomId Room id.
     *  @param metadata Metadata bytes (may be NULL).
     *  @param metadataLen Length of metadata in bytes. */
    void (GALAXY_CDECL *setRoomMetadata)(int32_t roomId, const uint8_t* metadata, int32_t metadataLen);
    /** @brief Set a room's label string.
     *  @param roomId Room id.
     *  @param label Null-terminated label string. */
    void (GALAXY_CDECL *setRoomLabel)(int32_t roomId, const char* label);
    /** @brief Test whether a player is connected in a room.
     *  @param roomId Room id.
     *  @param playerId Player id.
     *  @return Non-zero if connected, 0 otherwise. */
    int32_t (GALAXY_CDECL *isPlayerConnectedInRoom)(int32_t roomId, int32_t playerId);
    /** @brief Forcefully disconnect a player.
     *  @param playerId Player id. */
    void (GALAXY_CDECL *disconnectPlayer)(int32_t playerId);

    /// @name Match control (global strand only)
    /** @brief Cancel a pending match for a player. Strand: global strand only.
     *  @param playerId Player id. */
    void (GALAXY_CDECL *cancelMatch)(int32_t playerId);
    /** @brief Get the current match queue size. Strand: global strand only.
     *  @return Number of players currently queued. */
    int32_t (GALAXY_CDECL *getMatchQueueSize)(void);

    /// @name Leaderboard (global strand only)
    /**
     * @brief Create a leaderboard. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param maxSize Maximum number of entries.
     *  @param sortOrder "asc" or "desc".
     *  @param resetSchedule Cron expression for periodic resets (may be empty).
     */
    void (GALAXY_CDECL *createLeaderboard)(const char* name, int32_t maxSize,
                               const char* sortOrder, const char* resetSchedule);
    /** @brief Delete a leaderboard. Strand: global strand only.
     *  @param name Leaderboard name. */
    void (GALAXY_CDECL *deleteLeaderboard)(const char* name);
    /**
     * @brief Increment a player's score by a delta. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerId Player id.
     *  @param delta Score delta (may be negative).
     *  @param metadata Optional metadata blob (may be NULL).
     *  @param metadataLen Length of metadata in bytes.
     */
    void (GALAXY_CDECL *incrementScore)(const char* name, int32_t playerId, int64_t delta,
                            const uint8_t* metadata, int32_t metadataLen);
    /**
     * @brief Set a player's score to an absolute value. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerId Player id.
     *  @param score Absolute score.
     *  @param metadata Optional metadata blob (may be NULL).
     *  @param metadataLen Length of metadata in bytes.
     */
    void (GALAXY_CDECL *updateScore)(const char* name, int32_t playerId, int64_t score,
                         const uint8_t* metadata, int32_t metadataLen);
    /** @brief Get a player's score. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerId Player id.
     *  @param outScore Output score (written on success).
     *  @return Non-zero on success, 0 if not ranked. */
    int32_t (GALAXY_CDECL *getScore)(const char* name, int32_t playerId, int64_t* outScore);
    /** @brief Get a player's rank. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerId Player id.
     *  @return Rank (0-based), or -1 if not ranked. */
    int32_t (GALAXY_CDECL *getRank)(const char* name, int32_t playerId);
    /**
     * @brief Get the top players of a leaderboard. Strand: global strand only.
     *
     * Returns a GalaxyBuffer of interleaved (playerId, score) pairs; the
     * plugin frees it. length is byte count = pairCount * 12.
     * @param name Leaderboard name.
     * @param count Number of top entries to retrieve.
     * @return GalaxyBuffer of interleaved int32_t/int64_t pairs.
     */
    GalaxyBuffer (GALAXY_CDECL *getTopPlayers)(const char* name, int32_t count);
    /** @brief Get the players surrounding a given player. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerId Pivot player id.
     *  @param count Number of neighbours to retrieve.
     *  @return GalaxyBuffer of interleaved (playerId, score) pairs. */
    GalaxyBuffer (GALAXY_CDECL *getSurroundingPlayers)(const char* name, int32_t playerId, int32_t count);
    /** @brief Get a page of leaderboard entries. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param offset Zero-based offset.
     *  @param count Number of entries to retrieve.
     *  @return GalaxyBuffer of interleaved (playerId, score) pairs. */
    GalaxyBuffer (GALAXY_CDECL *getLeaderboardPage)(const char* name, int32_t offset, int32_t count);
    /** @brief Get scores for a batch of players. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerIds Array of player ids.
     *  @param playerCount Number of players.
     *  @return GalaxyBuffer of int64_t scores, one per input playerId, in the
     *          same order as the input array. A score of 0 means the player
     *          has no entry on this leaderboard. */
    GalaxyBuffer (GALAXY_CDECL *getScoresBatch)(const char* name,
                                    const int32_t* playerIds, int32_t playerCount);
    /** @brief Get ranks for a batch of players. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerIds Array of player ids.
     *  @param playerCount Number of players.
     *  @return GalaxyBuffer of int32_t ranks. */
    GalaxyBuffer (GALAXY_CDECL *getRanksBatch)(const char* name,
                                   const int32_t* playerIds, int32_t playerCount);
    /** @brief Get the number of entries in a leaderboard. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @return Entry count, or -1 = not found. */
    int32_t (GALAXY_CDECL *getLeaderboardSize)(const char* name);
    /**
     * @brief List all leaderboards. Strand: global strand only.
     *
     * Returns a GalaxyBuffer of null-terminated strings concatenated; the
     * plugin splits on '\0'. length is total byte count.
     * @return GalaxyBuffer of concatenated null-terminated leaderboard names.
     */
    GalaxyBuffer (GALAXY_CDECL *listLeaderboards)(void);
    /** @brief Remove a player from a leaderboard. Strand: global strand only.
     *  @param name Leaderboard name.
     *  @param playerId Player id. */
    void (GALAXY_CDECL *removePlayerFromLeaderboard)(const char* name, int32_t playerId);
    /** @brief Clear all entries from a leaderboard. Strand: global strand only.
     *  @param name Leaderboard name. */
    void (GALAXY_CDECL *clearLeaderboard)(const char* name);
    /** @brief Persist a snapshot of all leaderboards. Strand: global strand only. */
    void (GALAXY_CDECL *saveLeaderboardSnapshot)(void);

    /// @name Room info queries (global strand or room strand)
    /** @brief Get the player ids in a room. Strand: global or room strand.
     *  @param roomId Room id.
     *  @return GalaxyBuffer of int32_t player ids. */
    GalaxyBuffer (GALAXY_CDECL *getRoomPlayers)(int32_t roomId);
    /** @brief Get the owner of a room. Strand: global or room strand.
     *  @param roomId Room id.
     *  @return Owner player id, or -1 if absent. */
    int32_t (GALAXY_CDECL *getRoomOwner)(int32_t roomId);
    /** @brief Get the player count of a room. Strand: global or room strand.
     *  @param roomId Room id.
     *  @return Number of players in the room. */
    int32_t (GALAXY_CDECL *getRoomPlayerCount)(int32_t roomId);
    /** @brief Get a room's metadata blob. Strand: global or room strand.
     *  @param roomId Room id.
     *  @return GalaxyBuffer of metadata bytes. */
    GalaxyBuffer (GALAXY_CDECL *getRoomMetadata)(int32_t roomId);
    /** @brief Get a room's label string. Strand: global or room strand.
     *  @param roomId Room id.
     *  @return Null-terminated label allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *getRoomLabel)(int32_t roomId);
    /**
     * @brief List rooms matching filters. Strand: global or room strand.
     *
     * Returns a GalaxyBuffer of GalaxyRoomSummary (struct-array layout).
     * @param label Filter by label (may be NULL/empty for any).
     * @param minSize Minimum current player count.
     * @param maxSize Maximum current player count.
     * @param limit Maximum number of results.
     * @return GalaxyBuffer of GalaxyRoomSummary (struct-array layout).
     */
    GalaxyBuffer (GALAXY_CDECL *getRoomList)(const char* label, int32_t minSize,
                                 int32_t maxSize, int32_t limit);

    /// @name Player info queries (global strand only)
    /** @brief Get the room id a player is in. Strand: global strand only.
     *  @param playerId Player id.
     *  @return Room id, or -1 if not in a room. */
    int32_t (GALAXY_CDECL *getPlayerRoomId)(int32_t playerId);
    /** @brief Get a player's client IP. Strand: global strand only.
     *  @param playerId Player id.
     *  @return Null-terminated IP allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *getPlayerIp)(int32_t playerId);
    /** @brief Test whether a player is online. Strand: global strand only.
     *  @param playerId Player id.
     *  @return Non-zero if online, 0 otherwise. */
    int32_t (GALAXY_CDECL *isPlayerOnline)(int32_t playerId);
    /** @brief Get the current server time. Strand: global strand only.
     *  @return Milliseconds since epoch. */
    int64_t (GALAXY_CDECL *getServerTime)(void);

    /// @name Player data management (global strand or room strand)
    /** @brief Mark a player's data as dirty for later save. Strand: global or room strand.
     *  @param playerId Player id. */
    void (GALAXY_CDECL *markDirty)(int32_t playerId);
    /** @brief Persist a player's data immediately. Strand: global or room strand.
     *  @param playerId Player id. */
    void (GALAXY_CDECL *savePlayerData)(int32_t playerId);
    /** @brief Persist data for a batch of players. Strand: global or room strand.
     *  @param playerIds Array of player ids.
     *  @param playerCount Number of players. */
    void (GALAXY_CDECL *batchSavePlayers)(const int32_t* playerIds, int32_t playerCount);

    /// @name Player profile (global strand only)
    /**
     * @brief Update a player's profile fields. Strand: global strand only.
     *  @param playerId Player id.
     *  @param displayName Display name (may be NULL).
     *  @param avatarUrl Avatar URL (may be NULL).
     *  @param language Language code (may be NULL).
     *  @param metadata Profile metadata string (may be NULL).
     */
    void (GALAXY_CDECL *updateProfile)(int32_t playerId, const char* displayName,
                           const char* avatarUrl, const char* language,
                           const char* metadata);
    /**
     * @brief Get a player's profile. Strand: global strand only.
     *
     * String pointers in the returned struct are valid only until the next
     * call to getPlayerProfile. The plugin must copy them if it needs to
     * retain the data.
     * @param playerId Target player id.
     * @return GalaxyPlayerProfile with borrowed string pointers.
     */
    GalaxyPlayerProfile (GALAXY_CDECL *getPlayerProfile)(int32_t playerId);

    /// @name Currency wallet (global strand only)
    /** @brief Get a player's wallet balance (JSON). Strand: global strand only.
     *  @param playerId Player id.
     *  @return Null-terminated JSON allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *getWallet)(int32_t playerId);
    /**
     * @brief Update a player's wallet. Strand: global strand only.
     *  @param playerId Player id.
     *  @param currency Currency code.
     *  @param amount Amount to apply.
     *  @param op Operation: "inc" or "set".
     *  @return Non-zero on success, 0 on failure.
     */
    int32_t (GALAXY_CDECL *updateWallet)(int32_t playerId, const char* currency,
                             int64_t amount, const char* op);
    /**
     * @brief Update wallets for a batch of players. Strand: global strand only.
     *  @param playerIds Array of player ids.
     *  @param playerCount Number of players.
     *  @param currency Currency code.
     *  @param amount Amount to apply.
     *  @param op Operation: "inc" or "set".
     *  @return Non-zero on success, 0 on failure.
     */
    int32_t (GALAXY_CDECL *batchUpdateWallet)(const int32_t* playerIds, int32_t playerCount,
                                  const char* currency, int64_t amount,
                                  const char* op);
    /**
     * @brief Purchase an item for a player. Strand: global strand only.
     *  @param playerId Player id.
     *  @param itemId Item identifier.
     *  @param price Price amount.
     *  @param currency Currency code.
     *  @param expectedVersion Optimistic-concurrency version (-1 to skip).
     *  @return Error code: 0 = success, 4001 = insufficient balance,
     *          5002 = version conflict, 4003 = hook rejected.
     *          (Matches IGalaxyService::purchaseItem; NOT the bool convention
     *          used by updateWallet etc. — purchaseItem returns a detailed
     *          error code so the plugin can surface the precise failure
     *          reason to the client.)
     */
    int32_t (GALAXY_CDECL *purchaseItem)(int32_t playerId, const char* itemId, int64_t price,
                             const char* currency, int64_t expectedVersion);

    /// @name Session management (global strand only)
    /** @brief Get a player's active sessions. Strand: global strand only.
     *  @param playerId Player id.
     *  @return GalaxyBuffer of GalaxySessionInfo (struct-array layout). */
    GalaxyBuffer (GALAXY_CDECL *getActiveSessions)(int32_t playerId);
    /** @brief Revoke a player session. Strand: global strand only.
     *  @param playerId Player id.
     *  @param tokenHash Session token hash.
     *  @return Non-zero on success, 0 on failure. */
    int32_t (GALAXY_CDECL *revokeSession)(int32_t playerId, const char* tokenHash);

    /// @name Notification system
    /**
     * @brief Send a notification to a player.
     *  @param playerId Recipient player id.
     *  @param code Notification code.
     *  @param content Notification text.
     *  @param persistentFlag 1=persist, 0=ephemeral.
     */
    void (GALAXY_CDECL *sendNotification)(int32_t playerId, int32_t code,
                              const char* content, int32_t persistentFlag);
    /**
     * @brief Send a notification to a batch of players.
     *  @param playerIds Array of recipient player ids.
     *  @param playerCount Number of recipients.
     *  @param code Notification code.
     *  @param content Notification text.
     *  @param persistentFlag 1=persist, 0=ephemeral.
     */
    void (GALAXY_CDECL *sendNotificationBatch)(const int32_t* playerIds, int32_t playerCount,
                                   int32_t code, const char* content,
                                   int32_t persistentFlag);
    /**
     * @brief Get a player's notifications.
     *  @param playerId Player id.
     *  @param cursor Pagination cursor (0 = start).
     *  @param limit Maximum number of results.
     *  @return GalaxyBuffer of GalaxyNotification (struct-array layout).
     */
    GalaxyBuffer (GALAXY_CDECL *getNotifications)(int32_t playerId, int64_t cursor,
                                      int32_t limit);
    /**
     * @brief Mark notifications as read.
     *  @param playerId Player id.
     *  @param notificationIds Array of notification ids.
     *  @param notificationCount Number of ids.
     */
    void (GALAXY_CDECL *markNotificationsRead)(int32_t playerId,
                                   const int64_t* notificationIds,
                                   int32_t notificationCount);
    /** @brief Delete a player's notifications with id < beforeTime.
     *  @param playerId Player id.
     *  @param beforeTime Exclusive notification-id cursor (0/negative deletes all). */
    void (GALAXY_CDECL *deleteNotifications)(int32_t playerId, int64_t beforeTime);

    /// @name Chat channels
    /** @brief Join a chat channel.
     *  @param channelId Channel identifier. */
    void (GALAXY_CDECL *joinChannel)(const char* channelId);
    /** @brief Leave a chat channel.
     *  @param channelId Channel identifier. */
    void (GALAXY_CDECL *leaveChannel)(const char* channelId);
    /** @brief Send a message to a chat channel.
     *  @param channelId Channel identifier.
     *  @param message Message text. */
    void (GALAXY_CDECL *sendChannelMessage)(const char* channelId, const char* message);
    /**
     * @brief Get chat channel message history.
     *  @param channelId Channel identifier.
     *  @param beforeTime Exclusive message-id cursor (messages with id < this; 0/negative = most recent).
     *  @param count Maximum number of messages.
     *  @return GalaxyBuffer of GalaxyChatMessage (struct-array layout).
     */
    GalaxyBuffer (GALAXY_CDECL *getChannelHistory)(const char* channelId, int64_t beforeTime,
                                       int32_t count);

    /// @name Tournament (global strand only)
    /** @brief Create a tournament. Strand: global strand only.
     *  @param config Tournament configuration.
     *  @return Null-terminated tournament id allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *createTournament)(const GalaxyTournamentConfig* config);
    /** @brief Cancel a tournament. Strand: global strand only.
     *  @param tournamentId Tournament identifier. */
    void (GALAXY_CDECL *cancelTournament)(const char* tournamentId);
    /** @brief Join a tournament. Strand: global strand only.
     *  @param tournamentId Tournament identifier. */
    void (GALAXY_CDECL *joinTournament)(const char* tournamentId);
    /**
     * @brief Submit a tournament score for a player. Strand: global strand only.
     *  @param tournamentId Tournament identifier.
     *  @param playerId Player id.
     *  @param score Score to submit.
     *  @param metadata Optional metadata blob (may be NULL).
     *  @param metadataLen Length of metadata in bytes.
     */
    void (GALAXY_CDECL *submitTournamentScore)(const char* tournamentId, int32_t playerId,
                                   int64_t score,
                                   const uint8_t* metadata, int32_t metadataLen);
    /**
     * @brief Get tournament info by id. Strand: global strand only.
     *
     * String pointers in the returned struct are valid only until the next
     * call to getTournamentInfo. The plugin must copy them if it needs to
     * retain the data.
     * @param tournamentId Tournament identifier.
     * @return GalaxyTournamentInfo with borrowed string pointers.
     */
    GalaxyTournamentInfo (GALAXY_CDECL *getTournamentInfo)(const char* tournamentId);
    /** @brief List tournaments by status. Strand: global strand only.
     *  @param status Filter by status (0=SCHEDULED,1=ACTIVE,2=ENDED,3=CANCELED).
     *  @return GalaxyBuffer of GalaxyTournamentInfo (struct-array layout). */
    GalaxyBuffer (GALAXY_CDECL *getTournamentList)(int32_t status);

    /// @name Storage engine (global strand only)
    /**
     * @brief Write (upsert) a storage object. Strand: global strand only.
     *  @param collection Collection name.
     *  @param key Object key.
     *  @param value Value bytes (may be NULL).
     *  @param valueLen Length of value in bytes.
     *  @param permission Permission flags.
     *  @param expectedVersion Optimistic-concurrency version (-1 to skip).
     *  @return Non-zero on success, 0 on failure.
     */
    int32_t (GALAXY_CDECL *writeStorageObject)(const char* collection, const char* key,
                                   const uint8_t* value, int32_t valueLen,
                                   int32_t permission, int64_t expectedVersion);
    /**
     * @brief Read a single storage object. Strand: global strand only.
     *  @param collection Collection name.
     *  @param ownerId Owner player id.
     *  @param key Object key.
     *  @param outValue Output buffer (caller frees via galaxy_free).
     *  @return Non-zero on success, 0 on failure.
     */
    int32_t (GALAXY_CDECL *readStorageObject)(const char* collection, int32_t ownerId,
                                  const char* key, GalaxyBuffer* outValue);
    /**
     * @brief Read multiple storage objects by keys. Strand: global strand only.
     *
     * Returns GalaxyStorageObject (struct-array layout).
     *  @param collection Collection name.
     *  @param ownerId Owner player id.
     *  @param keys Array of object keys.
     *  @param keyCount Number of keys.
     *  @return GalaxyBuffer of GalaxyStorageObject (struct-array layout).
     */
    GalaxyBuffer (GALAXY_CDECL *readStorageObjects)(const char* collection, int32_t ownerId,
                                        const char* const* keys, int32_t keyCount);
    /**
     * @brief List storage objects in a collection. Strand: global strand only.
     *
     * Returns GalaxyStorageObject (struct-array layout).
     *  @param collection Collection name.
     *  @param ownerId Owner player id.
     *  @param limit Maximum number of results.
     *  @param cursor Pagination cursor (0 = start).
     *  @return GalaxyBuffer of GalaxyStorageObject (struct-array layout).
     */
    GalaxyBuffer (GALAXY_CDECL *listStorageObjects)(const char* collection, int32_t ownerId,
                                        int32_t limit, int64_t cursor);
    /** @brief Delete a single storage object. Strand: global strand only.
     *  @param collection Collection name.
     *  @param key Object key. */
    void (GALAXY_CDECL *deleteStorageObject)(const char* collection, const char* key);
    /** @brief Delete multiple storage objects by keys. Strand: global strand only.
     *  @param collection Collection name.
     *  @param keys Array of object keys.
     *  @param keyCount Number of keys. */
    void (GALAXY_CDECL *deleteStorageObjects)(const char* collection,
                                  const char* const* keys, int32_t keyCount);

    /// @name Logging (any thread)
    /** @brief Log a message. May be called from any thread.
     *  @param level GalaxyLogLevel severity.
     *  @param message Null-terminated message text. */
    void (GALAXY_CDECL *log)(int32_t level, const char* message);
    /** @brief Pre-check whether a record at `level` would be emitted (section 7).
     *
     *  Allows the plugin to skip expensive message construction when the level
     *  is filtered. Returns 1 if the record would be logged, 0 otherwise.
     *  May be called from any thread.
     *  @param level GalaxyLogLevel severity.
     *  @return 1 if a record at `level` would be emitted, 0 otherwise. */
    int32_t (GALAXY_CDECL *would_log)(int32_t level);
    /** @brief Parse a level name into the numeric level (section 7).
     *
     *  Parses "DEBUG".."FATAL" into the corresponding GalaxyLogLevel value
     *  (0..4). May be called from any thread.
     *  @param name Null-terminated level name ("DEBUG","INFO","WARN","ERROR","FATAL").
     *  @param outLevel Output: the parsed level on success.
     *  @return 1 on success, 0 on unknown name. */
    int32_t (GALAXY_CDECL *parse_level)(const char* name, int32_t* outLevel);

    /// @name HTTP request (async, any strand; callback posted to caller strand)
    /**
     * @brief Issue an asynchronous HTTP request.
     *
     * Async, any strand; callback posted to caller strand.
     *  @param req Request descriptor.
     *  @param callback Completion callback.
     *  @param userdata Opaque pointer passed to callback.
     */
    void (GALAXY_CDECL *httpRequest)(const GalaxyHttpRequest* req,
                         GalaxyHttpCallback callback, void* userdata);

    /// @name Account management (global strand only)
    /** @brief Delete a player's account. Strand: global strand only.
     *  @param playerId Player id. */
    void (GALAXY_CDECL *deleteAccount)(int32_t playerId);
    /** @brief Export a player's account data (JSON). Strand: global strand only.
     *  @param playerId Player id.
     *  @return Null-terminated JSON allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *exportAccount)(int32_t playerId);

    /// @name Wallet ledger (global strand only, sync DB read)
    /**
     * @brief Get a player's wallet ledger entries. Strand: global strand only, sync DB read.
     *
     * Returns GalaxyLedgerEntry (struct-array layout).
     *  @param playerId Player id.
     *  @param limit Maximum number of results.
     *  @param cursor Pagination cursor (0 = start).
     *  @return GalaxyBuffer of GalaxyLedgerEntry (struct-array layout).
     */
    GalaxyBuffer (GALAXY_CDECL *getWalletLedger)(int32_t playerId, int32_t limit, int64_t cursor);

    /// @name Room signal (global strand only)
    /** @brief Send a signal to a room. Strand: global strand only.
     *  @param roomId Room id.
     *  @param signalData Signal payload string.
     *  @return Non-zero on success, 0 on failure. */
    int32_t (GALAXY_CDECL *sendRoomSignal)(int32_t roomId, const char* signalData);

    /// @name Utility functions (pure functions, any strand)
    /** @brief Generate a new UUID string. Pure function, any strand.
     *  @return Null-terminated UUID allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *generateUuid)(void);
    /** @brief Compute the next cron firing time. Pure function, any strand.
     *  @param cronExpr Standard 5-field cron expression.
     *  @param fromTimestamp Reference timestamp (ms since epoch).
     *  @return Next firing time (ms since epoch). */
    int64_t (GALAXY_CDECL *getNextCronTime)(const char* cronExpr, int64_t fromTimestamp);
    /** @brief Base64-encode a byte buffer. Pure function, any strand.
     *  @param data Bytes to encode (may be NULL).
     *  @param dataLen Length of data in bytes.
     *  @return Null-terminated base64 string allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *base64Encode)(const uint8_t* data, int32_t dataLen);
    /** @brief Base64-decode a string. Pure function, any strand.
     *  @param str Null-terminated base64 string.
     *  @return GalaxyBuffer of decoded bytes. */
    GalaxyBuffer (GALAXY_CDECL *base64Decode)(const char* str);
    /** @brief Compute the SHA-256 hash of a string. Pure function, any strand.
     *  @param input Null-terminated input string.
     *  @return Null-terminated hex digest allocated via galaxy_malloc (plugin frees). */
    char* (GALAXY_CDECL *sha256Hash)(const char* input);

    /// @name Serialization helpers (section 4.3)
    /**
     * @brief Decode a protobuf message by message id. Pure function, any strand.
     *
     * Looks up the message type registered for `msgId` via the framework
     * MessageFactory (section 4.3) and parses `data` into a new message
     * object owned by the framework. Returns an opaque handle valid only
     * during the surrounding message-processing callback (section 4.3
     * lifecycle); the plugin MUST NOT cache the handle beyond the callback.
     *
     * The plugin SHOULD release the handle early via destroy_decoded_message.
     * Any handle not explicitly destroyed is auto-released by the framework
     * when the message-processing callback returns (section 4.3 fallback).
     *
     * @param msgId Message id whose type is registered with the factory.
     * @param protoName Unused for now (forward-compat; pass NULL or "").
     *        Matches IGalaxyService::decodeMessage signature so the SDK can
     *        forward a proto name once MessageFactory supports name-based
     *        lookup (currently lookup is by msgId only).
     * @param data Serialized protobuf bytes (may be NULL only when dataLen==0).
     * @param dataLen Length of data in bytes.
     * @return Opaque handle, or NULL on unknown msgId / parse failure.
     */
    void* (GALAXY_CDECL *decode_message)(int32_t msgId, const char* protoName,
                                const uint8_t* data, int32_t dataLen);
    /**
     * @brief Serialize a previously-decoded message back to bytes (section 4.3).
     *
     * `handle` must be a pointer returned by decode_message during the same
     * callback and not yet destroyed. The serialized bytes are written to
     * *outBuf as a GalaxyBuffer the plugin frees via galaxy_free.
     * @param protoName Unused for now (forward-compat; pass NULL or "").
     * @param handle Handle from decode_message.
     * @param outBuf Output: GalaxyBuffer of serialized bytes (plugin frees).
     * @return 1 on success, 0 on bad handle / encode failure.
     */
    int32_t (GALAXY_CDECL *encode_message)(const char* protoName, void* handle,
                               GalaxyBuffer* outBuf);
    /**
     * @brief Explicitly release a decoded-message handle (section 4.3).
     *
     * May be called with NULL (no-op). Calling with an already-destroyed or
     * foreign handle is a no-op. After this call the handle is invalid.
     * @param handle Handle from decode_message, or NULL.
     */
    void (GALAXY_CDECL *destroy_decoded_message)(void* handle);

    /// @name Reserved for future API-subset extension (section 6.7 contract 6)
    /**
     * @brief Reserved API-subset accessor.
     *
     * Plugins MUST NOT call this; it is reserved for the framework to expose
     * versioned API subsets without breaking ABI.
     * @param name API subset name.
     * @return Pointer to the requested API subset, or NULL.
     */
    void* (GALAXY_CDECL *get_api)(const char* name);

    /// @name Account management: change password (global strand only)
    /**
     * @brief Change a player's password. Strand: global strand only.
     *
     * Verifies the old password (bcrypt), updates the hash, then invalidates
     * ALL tokens and disconnects ALL connections for the player (section 2.1
     * security convergence). Synchronous: returns the error code directly.
     * The bcrypt work runs inline on the calling (global strand) thread, so
     * this blocks the strand for the bcrypt duration — acceptable for the
     * test_plugin RPC path (changePassword has no client message ID).
     *  @param playerId Player id.
     *  @param oldPassword Current password (null-terminated).
     *  @param newPassword New password (null-terminated).
     *  @return 0 = success, 1002 = new password too weak,
     *          1010 = server busy (db post rejected), 1011 = old password wrong,
     *          1004 = player not found.
     */
    int32_t (GALAXY_CDECL *changePassword)(int32_t playerId,
                                           const char* oldPassword,
                                           const char* newPassword);
};

/**
 * @brief Plugin entry points (section 6.4).
 *
 * The framework locates these symbols via dlsym / GetProcAddress after
 * loading the plugin shared library.
 *
 * galaxy_plugin_init: called once at startup after the GalaxyAPI table is
 * populated. The plugin receives `api` (valid for the plugin's lifetime,
 * section 6.7 contract 3) and returns a pointer to a GalaxyHooks struct
 * (which the plugin MUST allocate and keep alive until
 * galaxy_plugin_shutdown is called). Returning NULL or leaving a mandatory
 * hook NULL aborts startup with an error.
 *
 * abiVersionMajor/Minor are the ABI version the framework was compiled
 * against; the plugin may check compatibility here.
 */

/**
 * @brief Plugin init function pointer signature.
 *
 * Signature: const GalaxyHooks* galaxy_plugin_init(
 *     const GalaxyAPI* api,
 *     int32_t abiVersionMajor, int32_t abiVersionMinor);
 * @param api API function table (valid for the plugin's lifetime).
 * @param abiVersionMajor Framework ABI major version.
 * @param abiVersionMinor Framework ABI minor version.
 * @return Pointer to a GalaxyHooks struct, or NULL to abort startup.
 */
typedef const GalaxyHooks* (GALAXY_CDECL *GalaxyPluginInitFn)(
    const GalaxyAPI* api, int32_t abiVersionMajor, int32_t abiVersionMinor);

/**
 * @brief Plugin shutdown function pointer signature.
 *
 * Signature: void galaxy_plugin_shutdown(void);
 */
typedef void (GALAXY_CDECL *GalaxyPluginShutdownFn)(void);

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Plugins MUST export these two symbols (C linkage, no name mangling).
 *
 * The GALAXY_PLUGIN_EXPORT annotation ensures they remain visible under a
 * hidden default visibility preset (section 6.7 contract 1).
 */
GALAXY_PLUGIN_EXPORT GALAXY_CDECL const GalaxyHooks* galaxy_plugin_init(
    const GalaxyAPI* api, int32_t abiVersionMajor, int32_t abiVersionMinor);
/** @brief Plugin shutdown entry point (C linkage, exported). */
GALAXY_PLUGIN_EXPORT GALAXY_CDECL void galaxy_plugin_shutdown(void);

#ifdef __cplusplus
}  // extern "C"
#endif

#pragma pack(pop)

#endif  // GALAXY_PLUGIN_H
