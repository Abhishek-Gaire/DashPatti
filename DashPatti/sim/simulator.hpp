#pragma once
// Headless AI-vs-AI driver.  Links core only - no raylib, no sockets.
#include <cstdint>
#include <utility>
#include <vector>

#include "core/ai.hpp"
#include "core/game_core.hpp"

namespace dash {

struct MatchResult {
    std::vector<int> roundWins;      // per seat
    std::vector<int> matchWinners;   // seats with >= kWinsToCollect round wins
    int coinsPaid = 0;
    int coinsReceived = 0;
};

class Simulator {
public:
    // One level for every seat, or a per-seat level list (padded with
    // Default when shorter than the seat count).
    Simulator(uint64_t seed, int seats, AiLevel level, int playouts = 60)
        : Simulator(seed, seats, std::vector<AiLevel>(static_cast<size_t>(seats), level),
                    playouts) {}
    Simulator(uint64_t seed, int seats, std::vector<AiLevel> levels, int playouts = 60)
        : seed_(seed), seats_(seats), levels_(std::move(levels)), playouts_(playouts) {
        if (static_cast<int>(levels_.size()) < seats_)
            levels_.resize(static_cast<size_t>(seats_), AiLevel::Default);
    }

    MatchResult runMatch();

    // Invariants checked after every accepted action.
    void checkInvariants(const GameSession& s) const;

private:
    uint64_t seed_;
    int seats_;
    std::vector<AiLevel> levels_;
    int playouts_;
};

}  // namespace dash
