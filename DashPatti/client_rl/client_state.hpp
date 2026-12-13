#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/card.hpp"
#include "core/melds.hpp"
#include "net/event.hpp"  // Event (apply); GameRoom itself is not used here

namespace dash {

enum class Phase { Idle, AwaitDraw, AwaitDiscard, AwaitRoundNext, RoundOver, MatchOver };

// The host room's human turn timeout (GameRoom::setHumanTurnTimeout default).
// The countdown is informational: both sides measure from turn_start and the
// host is authoritative.
inline constexpr float kHumanTurnTimeout = 20.0f;

// The client's mirror of the room state.  It only ever holds the local
// seat's own cards - the other seats are counts.
struct ClientState {
    int localSeat = 0;  // our seat at the table (0 for local play)
    std::vector<Card> hand;      // as arranged on screen by the player
    std::vector<Card> hostHand;  // same cards, in the host's order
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
    int hintIndex = -1;  // card the host's hint event pointed at (-1 = none), host order

    // Seconds since our current turn was announced (turn_start): drives the
    // informational countdown while the local seat is to draw or discard.
    float turnElapsed = 0.0f;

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

    // Seat -1: a spectator (10 Mahra #8) - watches the public table, holds
    // no cards, and can never be the current seat.
    bool spectating() const { return localSeat < 0; }
    bool ourTurn() const { return localSeat >= 0 && currentSeat == localSeat; }
    bool mustDraw() const { return phase == Phase::AwaitDraw; }
    bool mustDiscard() const { return phase == Phase::AwaitDiscard; }
    void refreshDeclaration();

    // Drag-to-arrange: moves a card on screen only. The host still addresses
    // cards by its own order, so translate with these before talking to it.
    void moveCard(int from, int to);
    int indexOf(const Card& card) const;  // position in `hand`, -1 if absent
    int hostIndex(int handIndex) const;   // hand position -> host position
};

}  // namespace dash
