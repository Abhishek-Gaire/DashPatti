// net/client_transport.hpp — native client networking (#29) on the #36 seam.
//
// Client side of the length-prefixed-JSON TCP protocol. A dedicated network
// thread owns the socket; it connects in the background, parses frames and
// pushes TransportEvents into a thread-safe queue. The render/app loop calls
// drainEvents() once per frame and send() to talk to the host. No game logic,
// no seats, no privacy decisions — those still live on the server in GameRoom.
//
// This is intentionally *not* a Transport subclass: a client has exactly one
// peer (the host), so peer ids / broadcast / setHandler callbacks don't apply.
// Both sides share the same wire codec in transport.hpp (encodeFrame /
// decodeFrames), which is what #29 actually requires.
#pragma once

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "socket_compat.hpp"
#include "transport.hpp"
#include "wire.hpp"

namespace dash {

// The client's only peer is the host.
constexpr PeerId kHostPeer = 0;

class ClientTransport {
public:
    ClientTransport(std::string host, int port);
    ~ClientTransport();

    ClientTransport(const ClientTransport&) = delete;
    ClientTransport& operator=(const ClientTransport&) = delete;

    // Spawn the network thread. It performs a bounded non-blocking connect and
    // then services the socket until stop(). Returns false if already started.
    bool start();

    // Stop the network thread and close the socket. Idempotent; joins the
    // thread so no callback/queue access can outlive the object.
    void stop();

    bool connected() const { return connected_.load(); }

    // App -> host: queue a framed JSON message. Rejects oversized payloads
    // that the 1 MiB wire cap would drop anyway.
    bool send(const std::string& msg);

    // Network thread -> app: take every event received since the last call.
    // Cheap and non-blocking; designed to be called once per render frame.
    std::vector<TransportEvent> drainEvents();

private:
    static constexpr int kConnectTimeoutMs = 2000;
    static constexpr int kPollTimeoutMs = 100;
    static constexpr int kHeartbeatMs = 5000;  // #41: app-level ping interval
    static constexpr int kStaleMs = 20000;     // #41: drop a silent host

    void run();
    sock::handle openSocket();               // sock::invalid on failure
    bool recvAvailable(sock::handle fd, std::string& inBuf);
    void flushOut(sock::handle fd);
    bool decodeInto(std::string& inBuf);  // false on protocol error
    void queueEvent(TransportEvent event);
    void queueHeartbeat();  // #41: framed {"type":"ping"} on the network thread

    std::string host_;
    int port_;

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<sock::handle> fd_{sock::invalid};
    std::thread thread_;

    mutable std::mutex outMutex_;
    std::string outBuf_;

    mutable std::mutex eventMutex_;
    std::deque<TransportEvent> events_;
};

}  // namespace dash
