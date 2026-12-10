#pragma once
// Headless AI-vs-AI driver.  Links core only - no raylib, no sockets.
#include <cassert>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/ai.hpp"
#include "core/game_core.hpp"
#include "core/rules.hpp"

namespace dash {

struct MatchResult {
    std::vector<int> roundWins;      // per seat
    std::vector<int> matchWinners;   // seats with >= kWinsToCollect round wins
    int coinsPaid = 0;
    int coinsReceived = 0;
};

class Simulator {
public:
    Simulator(uint64_t seed, int seats, AiLevel level, int playouts = 60)
        : seed_(seed), seats_(seats), level_(level), playouts_(playouts) {}

    MatchResult runMatch();

    // Invariants checked after every accepted action.
    void checkInvariants(const GameSession& s) const;

private:
    uint64_t seed_;
    int seats_;
    AiLevel level_;
    int playouts_;
};

}  // namespace dash
