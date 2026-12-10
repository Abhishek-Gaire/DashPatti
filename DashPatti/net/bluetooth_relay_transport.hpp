// net/bluetooth_relay_transport.hpp — #35 seam, built on the #36 interface.
//
// Raylib/Android has no Bluetooth of its own: a Java helper opens RFCOMM and
// calls back into C++ with raw bytes over JNI. This adapter turns those bytes
// into framed JSON messages (and vice versa) using the shared wire codec, so
// GameRoom sees exactly the same events as on TCP or loopback.
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "transport.hpp"
#include "wire.hpp"

namespace dash {

class BluetoothRelayTransport : public Transport {
public:
    // Return false to signal a broken link; the JNI side can drop the peer.
    using ByteSink = std::function<bool(PeerId, const std::string&)>;

    explicit BluetoothRelayTransport(ByteSink sink,
                                     std::function<PeerId()> allocate = nullptr)
        : sink_(std::move(sink)), allocate_(std::move(allocate)) {}

    PeerId connect() {
        PeerId id;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            id = allocate_ ? allocate_() : next_++;
            buffers_[id].clear();
        }
        notify({TransportEventKind::Connected, id, ""});
        return id;
    }

    // Feed bytes received from the Java/RFCOMM helper. Partial frames are
    // buffered until the rest arrives.
    void receive(PeerId peer, const std::string& bytes) {
        std::vector<std::string> frames;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = buffers_.find(peer);
            if (it == buffers_.end()) return;
            it->second += bytes;
            if (decodeFrames(it->second, frames) == FrameStatus::Error)
                buffers_.erase(it);
        }
        for (const auto& frame : frames)
            notify({TransportEventKind::Message, peer, frame});
    }

    bool send(PeerId peer, const std::string& msg) override {
        return sink_(peer, encodeFrame(msg));
    }

    void broadcast(const std::string& msg) override {
        std::vector<PeerId> peers;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& kv : buffers_) peers.push_back(kv.first);
        }
        for (PeerId peer : peers) send(peer, msg);
    }

    void close(PeerId peer) override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (buffers_.erase(peer) == 0) return;
        }
        notify({TransportEventKind::Disconnected, peer, ""});
    }

    // #41/#35: RFCOMM's read loop reports a broken link directly; an idle
    // conversation must not be timed out by GameRoom's wire heartbeat.
    bool heartbeatEnabled() const override { return false; }

private:
    ByteSink sink_;
    std::function<PeerId()> allocate_;
    mutable std::mutex mutex_;
    PeerId next_ = 2000000;  // distinct from loopback/server IDs by default
    std::map<PeerId, std::string> buffers_;
};

}  // namespace dash
