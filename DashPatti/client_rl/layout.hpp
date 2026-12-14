// client_rl/layout.hpp — aspect-aware canvas, ported from 10 Mahra (#22/#30).
//
// The UI is authored in a fixed 1280x720 design space. On a wider screen
// (~2.2:1 phone landscape) the canvas grows to the display aspect (capped
// at 2560 design px) and the design space is centred inside it, so the felt
// fills the screen without stretching cards or text. The West/East table
// elements shift outward by tableSideShift() to use the extra width.
// Safe insets (gesture bar / notch, Android only, design px) inset the
// interactive chrome; backgrounds fill the whole canvas.
#pragma once

#include <algorithm>
#include <cmath>

#include <raylib.h>

namespace dash {
namespace layout {

inline constexpr float kCanvasDesignW = 1280.0f;
inline constexpr float kCanvasDesignH = 720.0f;

inline int canvasWidth() {
    const int h = GetScreenHeight();
    if (h <= 0) return static_cast<int>(kCanvasDesignW);
    const double aspect = static_cast<double>(GetScreenWidth()) / h;
    const int w = static_cast<int>(std::lround(kCanvasDesignH * aspect));
    return std::clamp(w, static_cast<int>(kCanvasDesignW), 2560);
}

// Offset applied when drawing the 1280-wide design space into the canvas.
inline float canvasOffsetX() {
    return (static_cast<float>(canvasWidth()) - kCanvasDesignW) * 0.5f;
}

// How far the felt edges (and the West/East hands) move outward on each
// side so the table uses the extra width instead of leaving empty margins.
// 0 on a 16:9 canvas; capped so the side hands stay clear of the middle.
inline float tableSideShift() {
    return std::min(canvasOffsetX() * 0.85f, 220.0f);
}

// Gesture-bar / notch insets in design pixels (Android only; all zero on
// desktop so nothing moves there). Refreshed by App::updateSafeInsets().
struct SafeInsets {
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
};

inline SafeInsets& safeInsets() {
    static SafeInsets insets;
    return insets;
}

// Full-canvas rectangle expressed in design coordinates (after the translate).
inline Rectangle canvasRect() {
    return {-canvasOffsetX(), 0, static_cast<float>(canvasWidth()), kCanvasDesignH};
}

// Canvas edges in design coordinates. Corner-anchored chrome (header chips,
// back buttons, footers, modal backdrops) must anchor here, NOT to the fixed
// 0/1280 design edges: on a wider-than-16:9 screen the design space is
// centred inside the canvas, so 0/1280 anchoring leaves items inset from
// the frame (which follows canvasRect()) by canvasOffsetX().
inline float canvasLeft() { return canvasRect().x; }
inline float canvasRight() {
    const Rectangle c = canvasRect();
    return c.x + c.width;
}

}  // namespace layout
}  // namespace dash
