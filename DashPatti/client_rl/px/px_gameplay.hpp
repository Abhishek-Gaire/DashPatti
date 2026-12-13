#pragma once
#include <cstddef>
#include <string>
#include <vector>

#include "core/card.hpp"
#include "px_ui.hpp"
#include "raylib.h"

namespace dash::px {

// One seat around the table, as shown on its plate.
struct SeatView {
    std::string name;
    char initial = '?';
    int cards = 0;
    int roundWins = 0;
    bool turn = false;
};

// Everything the gameplay table needs to draw one frame.  It mirrors the
// 1280x720 gameplay mockup (gameplay.html) and is filled from ClientState.
struct GameplayView {
    int roundNo = 1;
    int roundsTotal = 4;
    int wins = 0;
    int stake = 0;
    int coins = 0;

    SeatView seats[4];  // 0 = you (south), 1 = west, 2 = north, 3 = east
    int seatCount = 4;

    const std::vector<Card>* hand = nullptr;
    int selected = -1;
    int maalRank = 0;

    int stockCount = 0;
    const Card* faceUp = nullptr;
    const std::vector<Card>* discard = nullptr;

    bool yourTurn = false;
    bool spectating = false;  // seat -1: prompt reads "Spectating"
    bool canDeclare = false;
    bool canDraw = false;
    bool canPickDiscard = false;
    bool showDeclareHint = false;
    // Hint button (discard phase): the card the host suggests throwing.
    bool canHint = false;
    int hintCard = -1;
    // Seconds left before the host's idle-turn AI takes over; < 0 hides the
    // countdown (not our turn, or the timeout is disabled).
    float turnRemaining = -1.0f;
    std::string message;

    int draggingCard = -1;  // hand index that follows the pointer
    Vector2 dragPos{};      // its centre while dragged
    int hiddenCard = -1;    // hand index hidden while its card flies

    // First-game coach panel (client_rl/coach.cpp): advice text for this
    // frame, shown when coachOn. Purely informational - it blocks nothing.
    bool coachOn = false;
    std::string coachTitle;
    std::string coachDo;
    std::string coachDont;
    std::string coachStats;
};

// Geometry of one card of the fanned hand.  The hand is laid out exactly like
// the mockup: cards overlap 66 px, tilt 3.2 degrees per step and rotate around
// a point far below the card.
struct HandSlot {
    Vector2 topLeft;
    Vector2 pivot;
    float angleDeg = 0.0f;
};

std::vector<HandSlot> handSlots(size_t count, int selected = -1);
int handHitTest(size_t count, int selected, Vector2 mouse);
// Hand position whose (tilted) card centre is closest to x.
int handDropIndex(size_t count, float x);

// Draws the whole table and registers its clickable areas.
void gameplay(const GameplayView& view, HitMap& hits);
void gameplayShutdown();

}  // namespace dash::px
