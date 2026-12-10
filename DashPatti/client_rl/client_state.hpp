#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/card.hpp"
#include "core/melds.hpp"
#include "net/event.hpp"  // Event (apply); GameRoom itself is not used here

namespace dash {

enum class Phase { Idle, AwaitDraw, AwaitDiscard, AwaitRoundNext, RoundOver, MatchOver };

// The client's mirror of the room state.  It only ever holds the local
// seat's own cards - the other seats are counts.
struct ClientState {
    int localSeat = 0;  // our seat at the table (0 for local play)
    std::vector<Card> hand;
    std::vector<int> counts;
    std::vector<Card> discardPile;  // newest first
    int stockCount = 0;
    std::optional<Card> faceUp;
    int maalRank = 0;
    int roundNo = 1;
    int currentSeat = 0;
    std::vector<int> roundWins;
    std::vector<int> coins;
    int stake = 100;
    int seatCount = 4;

    Phase phase = Phase::Idle;
    bool canDeclare = false;
    std::vector<MeldPlan> plans;
    int selected = -1;

    std::string message;
    float messageTimer = 0.0f;

    int roundWinner = -1;
    std::vector<int> matchWinners;
    bool matchOver = false;
    std::vector<std::vector<Card>> shownGroups;
    Card faltu;
    bool hasFaltu = false;
    std::vector<Card> justDrawn;

    void reset();
    void apply(const Event& ev);
    // Rebuild the full mirror from a host catch-up snapshot (wire.cpp):
    // used when joining (or rejoining) a match already in progress.
    void applySnapshot(const std::string& json);
    void tick(float dt);

    bool ourTurn() const { return currentSeat == localSeat; }
    bool mustDraw() const { return phase == Phase::AwaitDraw; }
    bool mustDiscard() const { return phase == Phase::AwaitDiscard; }
    void refreshDeclaration();
};

}  // namespace dash
