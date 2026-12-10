#pragma once

namespace dash {

// Locked rules.  Do not turn these into Settings knobs.
constexpr int kRoundsPerMatch = 4;    // exactly 4 rounds, all of them played
constexpr int kWinsToCollect = 2;     // round wins needed to be a match winner
constexpr int kCardsPerHand = 10;     // cards held between turns
constexpr int kRoundPoints = 1;       // fixed award for the round winner
constexpr int kStakeMin = 100;
constexpr int kStakeMax = 1000;
constexpr int kMcPlayouts = 400;      // Monte-Carlo playouts per decision
constexpr int kMaxSeats = 4;

// Maal (joker) rank = face-up rank + 1, wrapping K -> A, A -> 2.
inline int maalRankFor(int faceUpRank) {
    int r = faceUpRank + 1;
    if (r > 13) r = 1;   // K -> A
    if (r < 1) r = 2;    // A -> 2
    return r;
}

}  // namespace dash
