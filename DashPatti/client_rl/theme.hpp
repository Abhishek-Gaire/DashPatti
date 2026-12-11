#pragma once
#include "raylib.h"

#include "px/px_style.hpp"

// Shared palette.  These forward to the switchable px palette so the menus,
// the lobby and the overlays use exactly the same visual language as the
// table - and follow the theme picked in Settings.
namespace dash::theme {

inline Color withAlpha(Color c, unsigned char a) {
    c.a = a;
    return c;
}

inline Color background() { return px::felt(); }
inline Color panel() { return withAlpha(px::ink(), 205); }        // dark teal
inline Color panelLight() { return withAlpha(px::mix(px::felt(), px::cream(), 0.06f), 235); }
inline Color panelEdge() { return withAlpha(px::gold(), 120); }
inline Color accent() { return px::gold(); }
inline Color accentDark() { return px::goldDark(); }
inline Color gold() { return px::gold(); }
inline Color green() { return px::ok(); }
inline Color red() { return Color{226, 106, 106, 255}; }          // warning, theme-independent
inline Color textMain() { return px::cream(); }
inline Color textDim() { return withAlpha(px::cream(), 180); }
inline Color cardFace() { return px::cream(); }
inline Color cardEdge() { return px::ink(); }
inline Color cardBack() { return px::feltDeep(); }
inline Color tableGreen() { return px::felt(); }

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
