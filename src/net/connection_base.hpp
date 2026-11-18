// net/connection_base.hpp
//
// Abstract transport-agnostic connection base class (section 4.1 of
// server_design.md).
//
// The framework supports both TCP binary frame protocol and WebSocket
// protocol. Upper layers (session management, room broadcast, message
// routing) hold only std::shared_ptr<ConnectionBase> and are completely
// unaware of the underlying transport (section 4.1).
//
// Thread model (section 4.1):
//  * All connection I/O (create, read, write, destroy) runs on the owning
//    IO thread's strand. No cross-thread direct access to the socket.
//  * Connection destruction order: close socket -> cancel pending async
//    ops -> unbind session -> release memory. Pending async tasks must be
//    cleaned up before the destructor runs.
//  * Post-disconnect business logic (leave room, save data, invalidate
//    token) is posted to the business strand, NOT executed on the IO
//    thread.
//
// The connection delivers parsed Frame structs to the upper layer via the
// frame callback. Frame parsing (length-prefix validation, state machine)
// happens entirely on the IO thread (section 4.2: no business logic during
// parsing).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "frame.hpp"
#include "galaxy_export.h"

namespace galaxy::core::net {

// Abstract base class for all connection types (section 4.1).
//
// Upper layers hold std::shared_ptr<ConnectionBase>. The concrete transport
// (TcpConnection, WsConnection) is decided at accept time and never visible
// above this interface.
//
// Note: enable_shared_from_this is intentionally NOT on ConnectionBase. Each
// concrete connection (TcpConnection, WsConnection) inherits
// enable_shared_from_this<Itself> so that shared_from_this() returns the
// derived type, letting internal async callbacks access private members.
class GALAXY_API ConnectionBase {
public:
    // Callback invoked when a complete, validated frame has been parsed.
    // Executed on the IO strand. The Frame reference is valid only for the
    // duration of the callback.
    using FrameCallback = std::function<void(const Frame&)>;

    // Callback invoked when the connection has been closed (either by the
    // remote peer, a transport error, or an explicit close() call). Executed
    // on the IO strand. Post-disconnect cleanup must be posted to the
    // business strand by the callback implementation (section 4.1).
    using DisconnectCallback = std::function<void()>;

    virtual ~ConnectionBase() = default;

    // Non-copyable, non-movable: connections own async state tied to a
    // specific socket/strand and must not be copied or moved.
    ConnectionBase(const ConnectionBase&) = delete;
    ConnectionBase& operator=(const ConnectionBase&) = delete;
    ConnectionBase(ConnectionBase&&) = delete;
    ConnectionBase& operator=(ConnectionBase&&) = delete;

    // Start async I/O. Must be called exactly once after construction and
    // after set_callbacks(), on the IO thread. Begins the read loop.
    virtual void start() = 0;

    // Send a complete galaxy frame (including the 4-byte length prefix) as
    // raw bytes. Thread-safe: internally posts to the IO strand. The shared_ptr
    // enables zero-copy broadcast: the same buffer can be sent to multiple
    // connections without copying (section 4.2: broadcast buffer lifetime).
    // After this call returns, the caller must not modify the buffer contents;
    // the framework holds it until the async write completes.
    virtual void send(std::shared_ptr<std::vector<uint8_t>> data) = 0;

    // Initiate connection close. Thread-safe: posts to the IO strand.
    // Destruction order (section 4.1): close socket -> cancel pending async
    // ops -> notify disconnect callback -> release memory.
    virtual void close() = 0;

    // Transport info for logging and RuntimeContext (section 6.5).
    // These may be called from any thread; they return a snapshot taken at
    // connection establishment time.
    virtual std::string remote_address() const = 0;
    virtual uint16_t remote_port() const = 0;

    // Returns true if the connection is still open. May be called from any
    // thread; the result is a point-in-time snapshot.
    virtual bool is_open() const = 0;

    // Transport type identifier (section 2.6: "各协议在线数" requires per-
    // protocol session counts). Returns true for WebSocket connections,
    // false for raw TCP/TLS connections. Used by SessionManager to maintain
    // per-protocol counters for the `stats` console command.
    virtual bool is_websocket() const noexcept = 0;

    // Set the frame and disconnect callbacks. Must be called before start().
    // The callbacks are invoked on the IO strand.
    void set_callbacks(FrameCallback on_frame, DisconnectCallback on_disconnect) {
        on_frame_ = std::move(on_frame);
        on_disconnect_ = std::move(on_disconnect);
    }

protected:
    ConnectionBase() = default;

    FrameCallback on_frame_;
    DisconnectCallback on_disconnect_;
};

}  // namespace galaxy::core::net
