#pragma once
#include "raylib.h"

// Shared palette.  These are the gameplay table colours so the menus, the
// lobby and the overlays use exactly the same visual language as the table.
namespace dash::theme {

inline Color background() { return Color{14, 59, 58, 255}; }       // felt
inline Color panel() { return Color{5, 20, 20, 205}; }           // dark teal
inline Color panelLight() { return Color{14, 50, 48, 235}; }
inline Color panelEdge() { return Color{224, 180, 92, 120}; }     // gold, dim
inline Color accent() { return Color{224, 180, 92, 255}; }        // gold
inline Color accentDark() { return Color{166, 124, 46, 255}; }    // goldDark
inline Color gold() { return Color{224, 180, 92, 255}; }
inline Color green() { return Color{127, 214, 162, 255}; }        // ok
inline Color red() { return Color{226, 106, 106, 255}; }
inline Color textMain() { return Color{243, 232, 207, 255}; }     // cream
inline Color textDim() { return Color{243, 232, 207, 180}; }
inline Color cardFace() { return Color{243, 232, 207, 255}; }
inline Color cardEdge() { return Color{8, 25, 26, 255}; }         // ink
inline Color cardBack() { return Color{10, 42, 43, 255}; }        // feltDeep
inline Color tableGreen() { return Color{14, 59, 58, 255}; }      // felt

inline Color suitColor(int suit) {
    switch (suit) {
        case 0: return Color{200, 16, 46, 255};    // hearts
        case 1: return Color{200, 16, 46, 255};    // diamonds
        case 2: return Color{27, 27, 31, 255};     // spades
        default: return Color{27, 27, 31, 255};    // clubs
    }
}

inline Color suitChar(int suit) { return suitColor(suit); }

}  // namespace dash::theme
