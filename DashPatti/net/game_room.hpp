#pragma once
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ai.hpp"
#include "event.hpp"
#include "event_queue.hpp"
#include "game_core.hpp"
#include "melds.hpp"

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
    void setVerbose(bool v) { verbose_ = v; }
    void setHumanCoins(int coins) { humanCoins_ = coins; }
    int humanCoins() const { return humanCoins_; }

private:
    void emit(const Event& ev, int seat);
    void emitAll(const Event& ev);
    void deliver();  // hand the queued events to the clients, once per frame
    void handle(const Command& cmd);
    void startMatch(const Command& cmd);
    void startRound();
    void endRound();
    void endMatch();
    void runAiIfNeeded();
    void applyAiAction(const AiAction& action, int seat);

    GameSession session_;
    std::vector<SeatConfig> seats_;
    std::vector<Handler> handlers_;
    std::vector<EventQueue> queues_;  // one per seat, drained once per frame
    std::deque<Command> queue_;
    std::vector<std::unique_ptr<AiPolicy>> policies_;
    std::vector<uint64_t> policySeeds_;
    bool started_ = false;
    bool roundEnded_ = false;
    bool matchEnded_ = false;
    int stake_ = 100;
    int aiPlayouts_ = kMcPlayouts;
    float speed_ = 1.0f;
    bool verbose_ = false;
    int humanCoins_ = 0;
    float aiDelay_ = 0.0f;
    uint64_t seed_ = 0;
};

}  // namespace dash
