// net/transport.hpp — transport seam between the wire and the game host.
//
// A Transport only moves framed JSON text messages (see wire.cpp for the
// codec) and reports peer lifecycle. It knows nothing about game rules,
// seats or hand privacy — that lives in GameRoom. Adapted from 10 Mahra's
// transport seam, with std::string payloads instead of nlohmann::json.
#pragma once

#include <functional>
#include <string>

namespace dash {

using PeerId = int;
constexpr PeerId kInvalidPeer = -1;

enum class TransportEventKind { Connected, Message, Disconnected };

struct TransportEvent {
    TransportEventKind kind = TransportEventKind::Message;
    PeerId peer = kInvalidPeer;
    std::string text;  // JSON payload when kind == Message
};

class Transport {
public:
    using Handler = std::function<void(const TransportEvent&)>;

    virtual ~Transport() = default;

    // The host registers one handler. Implementations call it for
    // connect / message / disconnect; it may be invoked from another thread,
    // so the host enqueues events and processes them serially.
    void setHandler(Handler handler) { handler_ = std::move(handler); }

    virtual bool send(PeerId peer, const std::string& msg) = 0;
    virtual void broadcast(const std::string& msg) = 0;
    virtual void close(PeerId peer) = 0;

    // In-process loopback peers never send wire heartbeats, so the host
    // must not time them out. Real transports keep the default.
    virtual bool heartbeatEnabled() const { return true; }

protected:
    void notify(TransportEvent event) const {
        if (handler_) handler_(event);
    }

private:
    Handler handler_;
};

}  // namespace dash
