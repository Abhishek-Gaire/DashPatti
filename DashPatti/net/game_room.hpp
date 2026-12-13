#pragma once
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ai.hpp"
#include "event.hpp"
#include "event_queue.hpp"
#include "game_core.hpp"
#include "melds.hpp"
#include "serialize.hpp"
#include "snapshot_store.hpp"

namespace dash {

struct Command {
    std::string type;
    int seat = 0;
    bool fromDiscard = false;
    int cardIndex = -1;
    MeldPlan plan;
    std::string key;
    std::string value;
    int number = 0;
    std::vector<int> numbers;
};

struct SeatConfig {
    bool human = false;
    AiLevel level = AiLevel::Default;
};

// The single routing point.  draw / discard / declare are rejected unless the
// sender owns the current turn seat, and no event ever carries another seat's
// cards.
class GameRoom {
public:
    using Handler = std::function<void(const Event&)>;

    GameRoom();

    void setSeats(const std::vector<SeatConfig>& seats);
    void setHandler(int seat, Handler handler);
    // Spectator broadcast hook (10 Mahra #8): invoked with every public
    // event - each emitAll event verbatim, plus card-stripped deal /
    // card_drawn events (never any card data).  Private per-seat events
    // (hint, coins, error, a seat's own drawn card) are never broadcast,
    // so the host link can forward these to seat -1 spectators safely.
    void setBroadcastHandler(Handler handler) { broadcastHandler_ = std::move(handler); }

    // Snapshot persistence (10 Mahra #15): the room saves itself whenever
    // the command queue drains with pending changes; an empty path
    // disables persistence.
    void setSnapshotPath(const std::string& path) { snapshotStore_.setPath(path); }
    const SnapshotStore& snapshotStore() const { return snapshotStore_; }
    // The current room snapshot: room flags, seat configs, stake, host
    // seat, per-seat wallets, AI policy seeds + RNG state, and the full
    // session state.
    json::Value snapshotValue() const;
    // Restores a snapshot from snapshotValue().  Returns false (and
    // changes nothing) on corrupt or incompatible input.
    bool restoreSnapshot(const json::Value& v);
    // Removes the saved snapshot (if any).
    void clearSnapshot();

    void submit(const Command& cmd);  // enqueue only
    void pump();                     // process the queued commands serially
    void update(float dt);           // drive the AI seats

    const GameSession& session() const { return session_; }
    GameSession& session() { return session_; }
    bool matchStarted() const { return started_; }
    int stake() const { return stake_; }
    void setStake(int stake);
    void setAiPlayouts(int playouts) { aiPlayouts_ = playouts; }
    int aiPlayouts() const { return aiPlayouts_; }
    void setAnimationSpeed(float s) { speed_ = s; }
    float animationSpeed() const { return speed_; }
    // Human turn timeout (10 Mahra #2): after this many seconds an idle
    // human turn is finished by the AI.  The seat stays human for later
    // turns.  0 disables the timeout.
    void setHumanTurnTimeout(float seconds);
    float humanTurnTimeout() const { return humanTurnTimeout_; }
    void setVerbose(bool v) { verbose_ = v; }
    // Wallet applied to a seat's session player at match start (-1 = unset,
    // the session default is used). Thread-safe: may be called from the
    // hosting thread when a remote player joins or disconnects.
    void setSeatCoins(int seat, int coins);
    void setHumanCoins(int coins) { setSeatCoins(0, coins); }
    int humanCoins() const {
        return seatCoins_.empty() ? 0 : seatCoins_[0];
    }
    // Only the host seat may start a match or advance to the next round.
    void setHostSeat(int seat) { hostSeat_ = seat; }
    int hostSeat() const { return hostSeat_; }
    // Flip a seat between human and AI mid-stream (e.g. a remote player
    // disconnected, so the AI takes over their seat). Hosting thread only.
    void setSeatHuman(int seat, bool human);
    bool seatHuman(int seat) const { return isHuman(seat); }

private:
    void emit(const Event& ev, int seat);
    void emitAll(const Event& ev);
    void broadcast(const Event& ev);  // spectator-safe public events only
    void deliver();  // hand the queued events to the clients, once per frame
    void handle(const Command& cmd);
    void startMatch(const Command& cmd);
    void flushDirty();
    void setDirty();
    void maybeSaveSnapshot();
    void startRound();
    void endRound();
    void endMatch();
    void runAiIfNeeded();
    void applyAiAction(const AiAction& action, int seat);
    bool isHuman(int seat) const;
    void resetTurnIdle();

    GameSession session_;
    std::vector<SeatConfig> seats_;
    std::vector<Handler> handlers_;
    Handler broadcastHandler_;
    std::vector<EventQueue> queues_;  // one per seat, drained once per frame
    mutable std::mutex submitMutex_;  // submit() may run on a transport thread
    std::deque<Command> queue_;
    std::vector<std::unique_ptr<AiPolicy>> policies_;
    std::vector<uint64_t> policySeeds_;
    bool dirty_ = false;
    bool started_ = false;
    bool roundEnded_ = false;
    bool matchEnded_ = false;
    int stake_ = 100;
    int aiPlayouts_ = kMcPlayouts;
    float speed_ = 1.0f;
    bool verbose_ = false;
    std::vector<int> seatCoins_;  // per-seat starting wallets, -1 = unset
    int hostSeat_ = 0;
    // Pause before each AI draw and discard, at Normal speed.
    static constexpr float kAiStepSeconds = 1.0f;
    float aiDelay_ = 0.0f;
    float humanTurnTimeout_ = 20.0f;  // 0 = disabled
    float turnIdle_ = 0.0f;           // seconds the watched turn has waited
    int watchedTurnSeat_ = -1;        // seat turnIdle_ belongs to
    int timeoutSeat_ = -2;            // seat whose turn the AI is finishing
    uint64_t seed_ = 0;
    SnapshotStore snapshotStore_;
};

}  // namespace dash
