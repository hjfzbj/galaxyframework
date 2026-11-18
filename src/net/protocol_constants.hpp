// net/protocol_constants.hpp
//
// Message ID and error code partitions (section 4.6 of server_design.md).
//
// Message ID ranges:
//   0x0000-0x000F  Framework reserved (heartbeat, version check, logout, ...)
//   0x0010-0x0FFF  Framework common business (login, register, RPC, ...)
//   0x1000-0xFFFF  Game logic custom
//
// Error code ranges:
//   0             Success
//   1-999         Framework common
//   1000-1999     Account system
//   2000-2999     Room system
//   3000-3999     Match system
//   4000-4999     Currency / wallet
//   5000-5999     Storage engine
//   6000-9999     Framework reserved (6000-6099 chat, 6100-6199 tournament)
//   10000+        Game logic custom
//
// Protocol management (section 4.6): framework built-in messages
// (0x0000-0x0FFF) are framework core assets; business messages (0x1000-0xFFFF)
// are allocated by the business layer. The message registration validator
// (step 6) rejects registrations outside 0x1000-0xFFFF.
#pragma once

#include <cstdint>

#include "galaxy_export.h"

namespace galaxy::core::net {

// ---- Message ID constants (section 4.6) ----

namespace msg_id {

// Framework reserved (0x0000-0x000F).
constexpr uint16_t Heartbeat     = 0x0001;  // idle keepalive (section 4.5)
constexpr uint16_t VersionCheck  = 0x0002;  // first message after connect (section 4.7)
constexpr uint16_t Logout        = 0x0004;  // client-initiated disconnect

// Framework common business (0x0010-0x0FFF).
constexpr uint16_t Login           = 0x0010;
constexpr uint16_t Register        = 0x0011;
constexpr uint16_t Reconnect       = 0x0012;
constexpr uint16_t RefreshToken    = 0x0013;
constexpr uint16_t DeviceAuth      = 0x0014;
constexpr uint16_t CustomAuth      = 0x0015;
// Change password (section 2.1): requires an already-bound session; the
// player is taken from the session, so no identifier is carried on the wire.
constexpr uint16_t ChangePassword  = 0x0016;
constexpr uint16_t CreateRoom      = 0x0020;
constexpr uint16_t CreateRoomResp  = 0x0021;
constexpr uint16_t JoinRoom        = 0x0022;
constexpr uint16_t JoinRoomResp    = 0x0023;
constexpr uint16_t QuickJoin       = 0x0024;
constexpr uint16_t QuickJoinResp   = 0x0025;
constexpr uint16_t LeaveRoom       = 0x0026;
constexpr uint16_t LeaveRoomResp   = 0x0027;
constexpr uint16_t SetReady        = 0x0028;
constexpr uint16_t SetReadyResp    = 0x0029;
constexpr uint16_t RoomList        = 0x002A;
constexpr uint16_t RoomListResp    = 0x002B;
// Chat (section 2.4, 0x0040-0x004F).
constexpr uint16_t JoinChannel          = 0x0040;
constexpr uint16_t JoinChannelResp      = 0x0041;
constexpr uint16_t LeaveChannel         = 0x0042;
constexpr uint16_t LeaveChannelResp     = 0x0043;
constexpr uint16_t SendChannelMessage   = 0x0044;
constexpr uint16_t SendChannelMessageResp = 0x0045;
constexpr uint16_t GetChannelHistory    = 0x0046;
constexpr uint16_t GetChannelHistoryResp = 0x0047;
constexpr uint16_t ChatMessagePush      = 0x0048;
// Match (section 2.5, 0x0060-0x006F).
constexpr uint16_t MatchEnqueue     = 0x0060;
constexpr uint16_t MatchEnqueueResp = 0x0061;
constexpr uint16_t MatchCancel      = 0x0062;
constexpr uint16_t MatchCancelResp  = 0x0063;
// Notification (section 2.7, 0x0080-0x008F).
constexpr uint16_t GetNotifications      = 0x0080;
constexpr uint16_t GetNotificationsResp  = 0x0081;
constexpr uint16_t MarkNotificationsRead = 0x0082;
constexpr uint16_t MarkNotificationsReadResp = 0x0083;
constexpr uint16_t DeleteNotifications   = 0x0084;
constexpr uint16_t DeleteNotificationsResp = 0x0085;
constexpr uint16_t NotificationPush      = 0x0086;
// Tournament (section 2.8, 0x00A0-0x00AF).
constexpr uint16_t CreateTournament       = 0x00A0;
constexpr uint16_t CreateTournamentResp   = 0x00A1;
constexpr uint16_t CancelTournament       = 0x00A2;
constexpr uint16_t CancelTournamentResp   = 0x00A3;
constexpr uint16_t JoinTournament         = 0x00A4;
constexpr uint16_t JoinTournamentResp     = 0x00A5;
constexpr uint16_t SubmitTournamentScore  = 0x00A6;
constexpr uint16_t SubmitTournamentScoreResp = 0x00A7;
constexpr uint16_t GetTournamentInfo      = 0x00A8;
constexpr uint16_t GetTournamentInfoResp  = 0x00A9;
constexpr uint16_t GetTournamentList      = 0x00AA;
constexpr uint16_t GetTournamentListResp  = 0x00AB;
constexpr uint16_t RpcRequest      = 0x0F00;  // RPC unified entry (section 4.6)

// Range bounds for validation.
constexpr uint16_t FrameworkReservedStart = 0x0000;
constexpr uint16_t FrameworkReservedEnd   = 0x000F;
constexpr uint16_t FrameworkBusinessStart = 0x0010;
constexpr uint16_t FrameworkBusinessEnd   = 0x0FFF;
constexpr uint16_t GameLogicStart         = 0x1000;
constexpr uint16_t GameLogicEnd           = 0xFFFF;

// Check whether a message ID is in the game-logic-custom range (0x1000-0xFFFF).
// Used by the registration validator (step 6) to reject framework-range IDs.
constexpr bool is_game_logic_msg(uint16_t id) {
    return id >= GameLogicStart && id <= GameLogicEnd;
}

// Check whether a message ID is framework-reserved (handled by the network
// layer itself, not dispatched to business handlers).
constexpr bool is_framework_reserved(uint16_t id) {
    return id >= FrameworkReservedStart && id <= FrameworkReservedEnd;
}

}  // namespace msg_id

// ---- Error code constants (section 4.6) ----

namespace err_code {

// Success.
constexpr int Success = 0;

// Framework common (1-999).
constexpr int MsgIntercepted = 3;  // message blocked by Before hook (section 6.3)
constexpr int VersionRejected = 4;  // client version check failed (section 4.7)

// Account system (1000-1999) - section 2.1.
constexpr int EmailFormatInvalid   = 1001;
constexpr int PasswordTooWeak     = 1002;
constexpr int EmailAlreadyExists  = 1003;
constexpr int InvalidCredentials  = 1004;
constexpr int AccountLocked       = 1005;
constexpr int AccountBanned       = 1006;
constexpr int TokenInvalid        = 1007;
constexpr int TokenExpired        = 1008;
constexpr int DeviceIdInvalid     = 1009;
constexpr int ServerBusy          = 1010;  // compute pool queue full
constexpr int OldPasswordWrong    = 1011;
constexpr int ReconnectFailed     = 1012;  // room dissolved or state changed

// Room system (2000-2999) - section 2.2.
constexpr int RoomNotFound        = 2001;
constexpr int RoomFull            = 2002;
constexpr int RoomLocked          = 2003;
constexpr int WrongPassword       = 2004;
constexpr int AlreadyInRoom       = 2005;
constexpr int NotInRoom           = 2006;
constexpr int NotOwner            = 2007;
constexpr int NotInPreparePhase   = 2008;
constexpr int GameInProgress      = 2009;
constexpr int RoomDissolved       = 2010;
constexpr int PlayerKicked        = 2011;
constexpr int MetadataTooLarge    = 2012;
constexpr int LabelTooLong        = 2013;
constexpr int PasswordTooLong     = 2014;  // encrypted-room password > 32 bytes
constexpr int NotReadyToStart     = 2015;  // room not full or not all ready
constexpr int CannotKickSelf      = 2016;  // owner attempted to kick self

// Match system (3000-3999) - section 2.5.
constexpr int CriteriaTooLong     = 3001;  // match_criteria > 256 bytes
constexpr int MatchDataTooLarge   = 3002;  // user_match_data > 1KB
constexpr int AlreadyInQueue      = 3003;  // player already in match pool

// Chat system (6000-6099, framework reserved sub-range) - section 2.4.
// Moved from 3101-3104: section 4.6 allocates 3000-3999 to match system only;
// chat is a distinct framework subsystem and uses the 6000-9999 reserved range.
constexpr int MessageTooLong      = 6001;  // message > 4096 bytes
constexpr int Cooldown            = 6002;  // world-channel cooldown active
constexpr int ChannelNotFound     = 6003;  // channel does not exist
constexpr int DmLimitExceeded     = 6004;  // per-player DM channel cap reached

// Tournament system (6100-6199, framework reserved sub-range) - section 2.8.
// Moved from 3201-3204: section 4.6 allocates 3000-3999 to match system only.
constexpr int TournamentNotFound  = 6101;
constexpr int TournamentNotActive = 6102;  // submit to non-ACTIVE tournament
constexpr int TournamentFull      = 6103;  // maxPlayers reached
constexpr int AttemptLimitReached = 6104;  // maxAttempts reached
constexpr int TournamentNotJoined = 6105;  // submit without joining (joinRequired)

// Currency / wallet (4000-4999).
constexpr int InsufficientBalance = 4001;
constexpr int HookRejectPurchase  = 4003;

// Storage engine (5000-5999).
constexpr int VersionConflict = 5002;

// Framework reserved (6000-9999).

// Game logic custom (10000+).

}  // namespace err_code

}  // namespace galaxy::core::net
