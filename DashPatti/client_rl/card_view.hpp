#pragma once
#include <vector>

#include "core/card.hpp"
#include "raylib.h"

namespace dash {

// Geometry and drawing of the player's hand (a fanned row of cards).
struct CardSlot {
    Vector2 center;
    float angle = 0.0f;   // radians
    Rectangle rect;
};

class CardFan {
public:
    // Lay the cards out in a shallow arc centred on (centerX, baseY).
    void layout(const std::vector<Card>& hand, float centerX, float baseY, float cardW, float cardH);

    // Index of the card under the mouse (-1 when none), topmost card first.
    int hitTest(Vector2 mouse) const;

    // `skipIndex` hides one card - it is drawn separately while it flies.
    void draw(const std::vector<Card>& hand, int selected, int maalRank, int skipIndex = -1) const;

    const std::vector<CardSlot>& slots() const { return slots_; }

private:
    std::vector<CardSlot> slots_;
};

}  // namespace dash
