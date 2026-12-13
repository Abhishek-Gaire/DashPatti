#pragma once
#include <cstdint>
#include <memory>
#include <optional>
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

// A read-only view of the session data the AI policies may read (roadmap
// item #11). The "own hand + public events only" rule is structural: a
// policy can only see what this struct exposes.
struct AiView {
    // The deciding seat (the view is built for it).
    int seat = -1;
    // The deciding seat's own hand (borrowed from the session).
    const std::vector<Card>& hand;
    // Public state the policies legitimately use.
    int maalRank = 0;
    int discardCount = 0;
    std::optional<Card> topDiscard;  // top of the discard pile, if any
    int pickupCardId = -1;           // card picked up this turn, if any
    int seatCount = 0;
    // Full session for Monte-Carlo playout clones only (non-owning).
    const GameSession* session = nullptr;

    AiView() = delete;
    // Build the view for a seat from a session.
    AiView(const GameSession& s, int seat);
};

class AiPolicy {
public:
    virtual ~AiPolicy() = default;
    virtual AiLevel level() const = 0;
    // Called whenever the seat must act: with 10 cards it must draw, with
    // 11 cards it must declare or discard.
    virtual AiAction chooseAction(const AiView& view) = 0;
    // Snapshot support (#15): the policy's RNG stream is part of the match,
    // so a restored match continues it exactly.
    virtual void snapshotState(std::vector<std::string>& out) const {
        out.clear();
    }
    virtual void restoreState(const std::vector<std::string>&) {}
    // Hint support: the index of the card the discard heuristic would throw.
    // Must never consume the policy's RNG stream - a hint cannot change how
    // the AI plays afterwards.
    virtual int hintDiscard(const AiView& view) const;
};

// std::mt19937_64 round-trips through its stream operators as plain text
// (a few KB of decimal numbers), the same trick the 10 Mahra core uses.
std::string rngToText(const std::mt19937_64& rng);
bool rngFromText(const std::string& text, std::mt19937_64& out);

std::unique_ptr<AiPolicy> makeAi(AiLevel lvl, uint64_t seed, int playouts = kMcPlayouts);

// Heuristic helpers shared by both policies (also used by the UI hints).
int handValue(const std::vector<Card>& hand, int maalRank);

}  // namespace dash
