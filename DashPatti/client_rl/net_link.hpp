// client_rl/net_link.hpp — multiplayer links for the DashPatti client.
//
// Adapted from 10 Mahra's net_link.hpp: a HostLink runs the authoritative
// GameRoom on a worker thread behind the same wire protocol 10 Mahra uses
// on TCP/Bluetooth (length-prefixed JSON), so the host keeps running while
// the Activity is backgrounded. Join links are thin wrappers over the
// threaded ClientTransport (TCP) and the JNI Bluetooth relay (Android).
// The local seat's events are queued thread-safely and drained on the
// render thread by App (sound/stats side effects stay on that thread).
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "game_room.hpp"
#include "tcp_transport.hpp"
#include "client_transport.hpp"
#include "discovery.hpp"
#include "host_address.hpp"
#include "settings_store.hpp"
#include "wire.hpp"

#ifdef PLATFORM_ANDROID
#include "android_jni.hpp"
#include "bluetooth_bridge.hpp"
#include "bluetooth_relay_transport.hpp"
#endif

namespace dash {

struct LobbySnap {
    int seatCount = 4;
    int hostSeat = 0;
    std::vector<int> occupied;  // per seat: 1 = a player (host seat always 1)
    std::vector<int> wallets;   // per seat: reported wallet, -1 = unknown
    std::vector<std::string> names;  // per seat: display name, "" = none
    bool started = false;       // a match is running in the room
    int spectators = 0;         // connected seat -1 watchers (table full)
    std::string ip;
    int tcpPort = 8081;
    bool tcpFailed = false;
    bool btFailed = false;
};

class HostLink {
public:
    HostLink() = default;
    ~HostLink() { stop(); }
    HostLink(const HostLink&) = delete;
    HostLink& operator=(const HostLink&) = delete;

    // tableSize 2..4. useTcp opens a listener on tcpPort (0 = ephemeral);
    // useBt (Android) opens the RFCOMM server. Returns false if the worker
    // is already running or every requested transport failed to open.
    bool start(int tableSize, int stake, int aiPlayouts, float speed, bool verbose,
               int hostWallet, bool useTcp, int tcpPort, bool useBt,
               const std::string& hostName = "");
    void stop();
    bool running() const { return running_.load(); }

    // App -> room. Thread-safe (GameRoom::submit locks its queue).
    void submit(const Command& cmd) { room_.submit(cmd); }
    // Snapshot persistence (10 Mahra #15) for the hosted room.
    void setSnapshotPath(const std::string& path) { room_.setSnapshotPath(path); }
    // Host-seat events for the render thread, in arrival order.
    std::vector<Event> drainLocal();

    // Start (or restart) the match with the currently connected players;
    // empty seats are filled by AI at the given level.
    void startMatch(uint64_t seed, int aiLevel, int hostWallet);

    LobbySnap snapshot() const {
        std::lock_guard<std::mutex> lock(snapMutex_);
        return snap_;
    }
    // Per-seat display names only (cheap refresh for the gameplay plates).
    std::vector<std::string> names() const {
        std::lock_guard<std::mutex> lock(snapMutex_);
        return snap_.names;
    }
    const std::string& ip() const { return ip_; }

private:
    void pushIn(TransportEvent ev) {
        std::lock_guard<std::mutex> lock(inMutex_);
        inQueue_.push_back(std::move(ev));
    }
    void workerLoop();
    void handleTransport(const TransportEvent& ev);
    void assignSeat(PeerId peer);
    void freeSeat(PeerId peer);
    void sendToPeer(PeerId peer, const std::string& msg);
    void sendToSeat(int seat, const std::string& msg);
    void broadcastSeats();
    void doStartMatch(uint64_t seed, int aiLevel, int hostWallet);
    void publishSnap();

    GameRoom room_;
    std::unique_ptr<TcpTransport> tcp_;
#ifdef PLATFORM_ANDROID
    std::unique_ptr<BluetoothRelayTransport> relay_;
#endif
    std::unique_ptr<DiscoveryBroadcaster> discovery_;
    std::thread worker_;
    std::atomic<bool> running_{false};

    int seatCount_ = 4;
    int stake_ = 200;
    int aiPlayouts_ = 30;
    float speed_ = 1.0f;
    bool verbose_ = false;
    int tcpPort_ = 8081;
    std::string ip_;
    bool tcpFailed_ = false;
    bool btFailed_ = false;
    PeerId nextPeer_ = 1000;

    std::mutex inMutex_;
    std::deque<TransportEvent> inQueue_;

    // Worker-owned seat assignment state.
    std::map<PeerId, int> peerSeat_;  // seat -1 = spectator (no seatPeer_ entry)
    std::set<PeerId> spectators_;
    std::map<int, PeerId> seatPeer_;
    std::map<PeerId, std::chrono::steady_clock::time_point> lastSeen_;
    std::vector<int> occupied_;
    std::vector<int> wallets_;
    std::vector<std::string> names_;
    bool started_ = false;

    std::mutex localMutex_;
    std::deque<Event> localEvents_;

    mutable std::mutex snapMutex_;
    LobbySnap snap_;

    std::mutex startMutex_;
    bool wantStart_ = false;
    uint64_t startSeed_ = 0;
    int startAiLevel_ = 0;
    int startHostWallet_ = 0;
};

inline bool HostLink::start(int tableSize, int stake, int aiPlayouts, float speed,
                            bool verbose, int hostWallet, bool useTcp, int tcpPort,
                            bool useBt, const std::string& hostName) {
    stop();
    seatCount_ = std::max(2, std::min(4, tableSize));
    stake_ = stake;
    aiPlayouts_ = aiPlayouts;
    speed_ = speed;
    verbose_ = verbose;
    tcpPort_ = tcpPort;
    occupied_.assign(static_cast<size_t>(seatCount_), 0);
    occupied_[0] = 1;
    wallets_.assign(static_cast<size_t>(seatCount_), -1);
    wallets_[0] = hostWallet;
    names_.assign(static_cast<size_t>(seatCount_), std::string());
    names_[0] = sanitizePlayerName(hostName);
    started_ = false;
    tcpFailed_ = false;
    btFailed_ = false;
    nextPeer_ = 1000;

    ip_ = preferredHostAddress();
#ifdef PLATFORM_ANDROID
    {
        std::string wifi;
        if (android::wifiAddress(wifi)) ip_ = wifi;
    }
#endif

    if (useTcp) {
        tcp_ = std::make_unique<TcpTransport>(tcpPort_, [this] { return nextPeer_++; });
        tcp_->setHandler([this](const TransportEvent& ev) { pushIn(ev); });
        tcpFailed_ = !tcp_->start();
        if (!tcpFailed_) {
            if (tcpPort_ == 0) tcpPort_ = tcp_->boundPort();
            discovery_ = std::make_unique<DiscoveryBroadcaster>("DashPatti", tcpPort_);
            discovery_->start();
        }
    }

#ifdef PLATFORM_ANDROID
    if (useBt) {
        relay_ = std::make_unique<BluetoothRelayTransport>(
            [](PeerId peer, const std::string& bytes) {
                return android::bluetoothSend(btJavaId(peer), bytes);
            });
        relay_->setHandler([this](const TransportEvent& ev) { pushIn(ev); });
        activeBluetoothRelay() = relay_.get();
        btFailed_ = !(android::bluetoothAvailable() && android::bluetoothStartServer());
    }
#else
    (void)useBt;
#endif

    publishSnap();
    if (useTcp && tcpFailed_ && !running_.load()) {
        // Nothing else requested: still run the worker so the host screen
        // can show the failure (and local play is unaffected).
    }
    running_.store(true);
    worker_ = std::thread([this] { workerLoop(); });
    return true;
}

inline void HostLink::stop() {
    running_.store(false);
    if (worker_.joinable()) worker_.join();
#ifdef PLATFORM_ANDROID
    if (relay_ && activeBluetoothRelay() == relay_.get()) {
        activeBluetoothRelay() = nullptr;
        android::bluetoothStop();
    }
    relay_.reset();
#endif
    discovery_.reset();
    tcp_.reset();
    peerSeat_.clear();
    seatPeer_.clear();
    spectators_.clear();
    lastSeen_.clear();
    started_ = false;
    std::lock_guard<std::mutex> lock(startMutex_);
    wantStart_ = false;
}

inline std::vector<Event> HostLink::drainLocal() {
    std::vector<Event> out;
    std::lock_guard<std::mutex> lock(localMutex_);
    out.reserve(localEvents_.size());
    for (auto& ev : localEvents_) out.push_back(std::move(ev));
    localEvents_.clear();
    return out;
}

inline void HostLink::startMatch(uint64_t seed, int aiLevel, int hostWallet) {
    std::lock_guard<std::mutex> lock(startMutex_);
    startSeed_ = seed;
    startAiLevel_ = aiLevel;
    startHostWallet_ = hostWallet;
    wantStart_ = true;
}

inline void HostLink::publishSnap() {
    std::lock_guard<std::mutex> lock(snapMutex_);
    snap_.seatCount = seatCount_;
    snap_.hostSeat = 0;
    snap_.occupied = occupied_;
    snap_.wallets = wallets_;
    snap_.names = names_;
    snap_.started = started_;
    snap_.spectators = static_cast<int>(spectators_.size());
    snap_.ip = ip_;
    snap_.tcpPort = tcpPort_;
    snap_.tcpFailed = tcpFailed_;
    snap_.btFailed = btFailed_;
}

inline void HostLink::sendToPeer(PeerId peer, const std::string& msg) {
    if (tcp_ && peer < 2000000) {
        tcp_->send(peer, msg);
        return;
    }
#ifdef PLATFORM_ANDROID
    if (relay_) relay_->send(peer, msg);
#endif
}

inline void HostLink::sendToSeat(int seat, const std::string& msg) {
    const auto it = seatPeer_.find(seat);
    if (it != seatPeer_.end()) sendToPeer(it->second, msg);
}

inline void HostLink::broadcastSeats() {
    const std::string msg = seatsMessage(occupied_, seatCount_, started_, names_);
    for (const auto& kv : seatPeer_) sendToPeer(kv.second, msg);
    for (PeerId peer : spectators_) sendToPeer(peer, msg);
    publishSnap();
}

inline void HostLink::assignSeat(PeerId peer) {
    lastSeen_[peer] = std::chrono::steady_clock::now();
    for (int s = 1; s < seatCount_; ++s) {
        if (occupied_[static_cast<size_t>(s)] != 0) continue;
        occupied_[static_cast<size_t>(s)] = 1;
        peerSeat_[peer] = s;
        seatPeer_[s] = peer;
        sendToPeer(peer, welcomeMessage(s, seatCount_, stake_, 0, names_));
        if (started_) sendToPeer(peer, snapshotMessage(room_.session(), s));
        broadcastSeats();
        return;
    }
    // Table full: seat the peer as a spectator (10 Mahra #8).  It stays
    // connected, receives the seats broadcasts, a card-less catch-up
    // snapshot when the match is already running, and every public event
    // through the room's broadcast hook (see doStartMatch).  Its commands
    // are dropped in handleTransport.
    peerSeat_[peer] = -1;
    spectators_.insert(peer);
    sendToPeer(peer, welcomeMessage(-1, seatCount_, stake_, 0, names_));
    if (started_) sendToPeer(peer, snapshotMessage(room_.session(), -1));
    broadcastSeats();
}

inline void HostLink::freeSeat(PeerId peer) {
    lastSeen_.erase(peer);
    spectators_.erase(peer);
    const auto it = peerSeat_.find(peer);
    if (it == peerSeat_.end()) return;
    const int seat = it->second;
    peerSeat_.erase(it);
    if (seat >= 0) {
        seatPeer_.erase(seat);
        if (seat < static_cast<int>(occupied_.size()))
            occupied_[static_cast<size_t>(seat)] = 0;
        if (seat < static_cast<int>(names_.size()))
            names_[static_cast<size_t>(seat)].clear();
        if (started_) room_.setSeatHuman(seat, false);  // AI takes over the seat
    }
    broadcastSeats();
}

inline void HostLink::handleTransport(const TransportEvent& ev) {
    switch (ev.kind) {
        case TransportEventKind::Connected:
            assignSeat(ev.peer);
            return;
        case TransportEventKind::Disconnected:
            freeSeat(ev.peer);
            return;
        case TransportEventKind::Message:
            break;
    }
    lastSeen_[ev.peer] = std::chrono::steady_clock::now();
    const std::string type = messageType(ev.text);
    if (type == "ping") {
        sendToPeer(ev.peer, pongMessage());
        return;
    }
    const auto seatIt = peerSeat_.find(ev.peer);
    if (seatIt == peerSeat_.end()) return;
    const int seat = seatIt->second;
    // Spectators watch only: ping (above) is answered, everything else -
    // hello wallet/name and every command - is dropped here.
    if (seat < 0) return;
    if (type == "hello") {
        const json::Value root = json::parse(ev.text);
        const int coins = root.get("coins").asInt(-1);
        bool changed = false;
        if (coins >= 0 && seat >= 0 && seat < static_cast<int>(wallets_.size())) {
            wallets_[static_cast<size_t>(seat)] = coins;
            room_.setSeatCoins(seat, coins);
            changed = true;
        }
        const std::string name = sanitizePlayerName(root.get("name").asString());
        if (seat >= 0 && seat < static_cast<int>(names_.size()) && names_[static_cast<size_t>(seat)] != name) {
            names_[static_cast<size_t>(seat)] = name;
            changed = true;
            broadcastSeats();
        }
        if (changed) publishSnap();
        return;
    }
    if (type == "cmd") {
        Command cmd;
        if (parseCommandMessage(ev.text, cmd)) {
            cmd.seat = seat;  // the host assigns seats; clients cannot claim one
            room_.submit(cmd);
        }
        return;
    }
}

inline void HostLink::doStartMatch(uint64_t seed, int aiLevel, int hostWallet) {
    std::vector<SeatConfig> seats;
    for (int i = 0; i < seatCount_; ++i) {
        const bool human = i == 0 || occupied_[static_cast<size_t>(i)] != 0;
        SeatConfig cfg;
        cfg.human = human;
        cfg.level = (!human && aiLevel == 1) ? AiLevel::MonteCarlo : AiLevel::Default;
        seats.push_back(cfg);
    }
    room_.setSeats(seats);
    room_.setStake(stake_);
    room_.setAiPlayouts(aiPlayouts_);
    room_.setAnimationSpeed(speed_);
    room_.setVerbose(verbose_);
    room_.setHostSeat(0);
    room_.setSeatCoins(0, hostWallet);
    wallets_[0] = hostWallet;
    room_.setHandler(0, [this](const Event& ev) {
        std::lock_guard<std::mutex> lock(localMutex_);
        localEvents_.push_back(ev);
    });
    for (int s = 1; s < seatCount_; ++s) {
        room_.setHandler(s, [this, s](const Event& ev) {
            sendToSeat(s, eventMessage(ev));
        });
    }
    // Spectators receive only the room's public broadcast stream (public
    // events verbatim, deal/card_drawn stripped of cards - see GameRoom).
    room_.setBroadcastHandler([this](const Event& ev) {
        if (spectators_.empty()) return;
        const std::string msg = eventMessage(ev);
        for (PeerId peer : spectators_) sendToPeer(peer, msg);
    });
    started_ = true;
    Command cmd;
    cmd.type = "start_match";
    cmd.seat = 0;
    cmd.number = static_cast<int>(seed & 0x7fffffffull);
    room_.submit(cmd);
    broadcastSeats();
}

inline void HostLink::workerLoop() {
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    auto lastStale = last;
    while (running_.load()) {
        const auto now = Clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (dt > 0.05f) dt = 0.05f;

        if (tcp_) tcp_->poll(5);

        std::deque<TransportEvent> evs;
        {
            std::lock_guard<std::mutex> lock(inMutex_);
            evs.swap(inQueue_);
        }
        for (const auto& ev : evs) handleTransport(ev);

        {
            uint64_t seed = 0;
            int aiLevel = 0, hostWallet = 0;
            bool go = false;
            {
                std::lock_guard<std::mutex> lock(startMutex_);
                if (wantStart_) {
                    wantStart_ = false;
                    go = true;
                    seed = startSeed_;
                    aiLevel = startAiLevel_;
                    hostWallet = startHostWallet_;
                }
            }
            if (go) doStartMatch(seed, aiLevel, hostWallet);
        }

        room_.pump();
        room_.update(dt);

        // Drop TCP peers silent for 20 s (wire heartbeat); Bluetooth links
        // report a broken RFCOMM directly and are never timed out here.
        if (tcp_ && now - lastStale >= std::chrono::seconds(1)) {
            lastStale = now;
            std::vector<PeerId> stale;
            for (const auto& kv : lastSeen_) {
                if (kv.first >= 2000000) continue;
                if (now - kv.second > std::chrono::seconds(20)) stale.push_back(kv.first);
            }
            for (PeerId peer : stale) tcp_->close(peer);
        }
        if (tcp_) tcp_->reap();
    }
}

// ---- join links --------------------------------------------------------------

class TcpJoinLink {
public:
    TcpJoinLink(std::string host, int port) : ct_(std::move(host), port) {}
    void start() { ct_.start(); }
    void stop() { ct_.stop(); }
    bool connected() const { return ct_.connected(); }
    bool sendText(const std::string& text) { return ct_.send(text); }
    bool sendCommand(const Command& cmd) { return ct_.send(commandMessage(cmd)); }
    std::vector<TransportEvent> drain() { return ct_.drainEvents(); }

private:
    ClientTransport ct_;
};

#ifdef PLATFORM_ANDROID
class BtJoinLink {
public:
    explicit BtJoinLink(std::string address) : address_(std::move(address)) {
        relay_.setHandler([this](const TransportEvent& ev) {
            if (ev.kind == TransportEventKind::Connected) peer_.store(ev.peer);
            if (ev.kind == TransportEventKind::Disconnected) peer_.store(kInvalidPeer);
            std::lock_guard<std::mutex> lock(mutex_);
            queue_.push_back(ev);
        });
    }
    ~BtJoinLink() { stop(); }
    BtJoinLink(const BtJoinLink&) = delete;
    BtJoinLink& operator=(const BtJoinLink&) = delete;

    bool start() {
        activeBluetoothRelay() = &relay_;
        started_.store(android::bluetoothConnect(address_));
        return started_.load();
    }
    void stop() {
        if (activeBluetoothRelay() == &relay_) activeBluetoothRelay() = nullptr;
        android::bluetoothStop();
        started_.store(false);
        peer_.store(kInvalidPeer);
    }
    bool connected() const { return started_.load() && peer_.load() != kInvalidPeer; }
    bool sendText(const std::string& text) {
        const PeerId peer = peer_.load();
        return peer != kInvalidPeer && relay_.send(peer, text);
    }
    bool sendCommand(const Command& cmd) { return sendText(commandMessage(cmd)); }
    std::vector<TransportEvent> drain() {
        std::vector<TransportEvent> out;
        std::lock_guard<std::mutex> lock(mutex_);
        out.reserve(queue_.size());
        for (auto& ev : queue_) out.push_back(std::move(ev));
        queue_.clear();
        return out;
    }

private:
    BluetoothRelayTransport relay_{
        [](PeerId peer, const std::string& bytes) {
            return android::bluetoothSend(btJavaId(peer), bytes);
        }};
    std::string address_;
    std::atomic<bool> started_{false};
    std::atomic<PeerId> peer_{kInvalidPeer};
    std::mutex mutex_;
    std::deque<TransportEvent> queue_;
};
#endif  // PLATFORM_ANDROID

}  // namespace dash
