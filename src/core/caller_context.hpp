// core/caller_context.hpp
//
// Thread-local caller-strand tracking (section 6.1 of server_design.md).
//
// IGalaxyService methods that do not receive a RuntimeContext parameter
// (httpRequest, startTimer, joinChannel, etc.) need to know which strand the
// caller is running on to honour strand-affinity contracts. For example,
// httpRequest "回调投递回调用方 strand" (section 6.1): the callback must be
// posted back to the caller's strand, which may be the global strand or a
// room strand.
//
// GalaxyServiceImpl::current_context_ is a plain member set only on the global
// strand (section 6.5 bridge); it does not reflect room-strand callers. This
// header provides a thread_local bridge that is set by:
//   * GalaxyServiceImpl::setCurrentContext  — global strand (on_room_strand=false)
//   * RoomEngine::dispatch_on_*             — room strand  (on_room_strand=true)
//   * GalaxyServiceImpl::dispatch_business_message — installs player_id /
//     session_id for the duration of the dispatch (problem 15, restored on
//     return; timers/cron explicitly install the system identity 0)
// so that IGalaxyService methods invoked from within a hook can determine the
// caller's strand and identity.
//
// The thread_local is strand-safe because Boost.Asio strands execute on a
// single thread at a time (section 3.1: "同房间串行执行" / "串行执行").
#pragma once

namespace galaxy::core::detail {

// Snapshot of the current caller's strand affinity and identity.
struct CallerStrandInfo {
    // The room whose strand the caller is on. 0 when on the global strand
    // or when the hook is not room-scoped (e.g. onBeforeRoomCreate which
    // runs on the global strand before the room exists).
    int room_id = 0;
    // true = caller is on a room strand; false = caller is on the global
    // strand.
    bool on_room_strand = false;
    // Caller identity (problem 15 / section 6.1): 0 = system context (no
    // player). Set by the RAII scope at the message-dispatch entry point and
    // restored to 0 on exit; never persists across dispatch calls.
    int player_id = 0;
    int session_id = 0;
};

// Access the thread-local caller-strand info. Each thread (and thus each
// strand, since strands are single-threaded) has its own copy.
inline CallerStrandInfo& caller_strand_info() {
    thread_local CallerStrandInfo info;
    return info;
}

// RAII scope that sets the caller-strand info on construction and restores
// the previous value on destruction. Used by RoomEngine::dispatch_on_* to
// mark the room-strand context before invoking a host hook, and by
// GalaxyServiceImpl::dispatch_business_message (problem 15) to set the caller
// identity for the duration of message dispatch only.
class CallerStrandScope {
public:
    CallerStrandScope(int room_id, bool on_room_strand, int player_id = 0,
                      int session_id = 0) {
        prev_ = caller_strand_info();
        CallerStrandInfo& cur = caller_strand_info();
        cur.room_id = room_id;
        cur.on_room_strand = on_room_strand;
        cur.player_id = player_id;
        cur.session_id = session_id;
    }
    ~CallerStrandScope() {
        caller_strand_info() = prev_;
    }
    CallerStrandScope(const CallerStrandScope&) = delete;
    CallerStrandScope& operator=(const CallerStrandScope&) = delete;

private:
    CallerStrandInfo prev_;
};

}  // namespace galaxy::core::detail
