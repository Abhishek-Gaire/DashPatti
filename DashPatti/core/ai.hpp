#pragma once
#include <cstdint>
#include <memory>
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
};

std::unique_ptr<AiPolicy> makeAi(AiLevel lvl, uint64_t seed, int playouts = kMcPlayouts);

// Heuristic helpers shared by both policies (also used by the UI hints).
int handValue(const std::vector<Card>& hand, int maalRank);

}  // namespace dash
