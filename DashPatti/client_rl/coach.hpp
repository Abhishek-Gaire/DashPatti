// client_rl/coach.hpp — in-game coach for a player's first game.
//
// Pure view logic: given the live ClientState it decides what advice to show
// (what to do, what not to do, which cards are allowed). It never sends
// anything and never decides rules — the host stays the authority. Texts come
// from the i18n table (coach_* keys).
#pragma once

#include <string>

#include "client_state.hpp"

namespace dash {

enum class CoachSituation {
    None,         // nothing to say (no game running)
    Watch,        // another player's turn
    DrawTurn,     // my turn, 10 cards: draw from the stock or the discard
    DiscardTurn,  // my turn, 11 cards, no declaration available
    CanDeclare,   // my turn, 11 cards and a legal declaration
};

CoachSituation coachSituation(const ClientState& state);

struct CoachTip {
    CoachSituation situation = CoachSituation::None;
    std::string title, doText, dontText, stats;
    bool wantsHint = false;  // my discard turn: ask the host for a suggested card
};

CoachTip coachTip(const ClientState& state);

}  // namespace dash
