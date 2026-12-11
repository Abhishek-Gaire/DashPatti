#pragma once
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include "game_core.hpp"
#include "melds.hpp"
#include "rules.hpp"

namespace dash {

enum class AiLevel { Default, MonteCarlo };

struct AiAction {
    enum class Type { Draw, Discard, Declare };
    Type type = Type::Draw;
    bool fromDiscard = false;  // Draw: take the top discard instead of the stock
    int cardIndex = -1;        // Discard: index of the card to throw
    MeldPlan plan;             // Declare: the winning partition
};

class AiPolicy {
public:
    virtual ~AiPolicy() = default;
    virtual AiLevel level() const = 0;
    // Called whenever the seat must act: with 10 cards it must draw, with
    // 11 cards it must declare or discard.
    virtual AiAction chooseAction(const GameSession& view, int seat) = 0;
    // Snapshot support (#15): the policy's RNG stream is part of the match,
    // so a restored match continues it exactly.
    virtual void snapshotState(std::vector<std::string>& out) const {
        out.clear();
    }
    virtual void restoreState(const std::vector<std::string>&) {}
    // Hint support: the index of the card the discard heuristic would throw.
    // Must never consume the policy's RNG stream - a hint cannot change how
    // the AI plays afterwards.
    virtual int hintDiscard(const GameSession& view, int seat) const;
};

// std::mt19937_64 round-trips through its stream operators as plain text
// (a few KB of decimal numbers), the same trick the 10 Mahra core uses.
std::string rngToText(const std::mt19937_64& rng);
bool rngFromText(const std::string& text, std::mt19937_64& out);

std::unique_ptr<AiPolicy> makeAi(AiLevel lvl, uint64_t seed, int playouts = kMcPlayouts);

// Heuristic helpers shared by both policies (also used by the UI hints).
int handValue(const std::vector<Card>& hand, int maalRank);

}  // namespace dash
