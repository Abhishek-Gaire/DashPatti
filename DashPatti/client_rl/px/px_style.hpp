#pragma once
#include <string>

#include "raylib.h"

namespace dash::px {

// The switchable gameplay palette (Settings -> Theme).  Every getter reads
// the mutable values below, so call sites never change when the theme does.
namespace palette {
inline Color feltDeep = Color{10, 42, 43, 255};   // #0a2a2b
inline Color felt = Color{14, 59, 58, 255};       // #0e3b3a
inline Color feltLight = Color{23, 96, 90, 255};  // #17605a
inline Color wood = Color{42, 23, 16, 255};       // #2a1710
inline Color gold = Color{224, 180, 92, 255};     // #e0b45c
inline Color goldHi = Color{244, 212, 137, 255};  // #f4d489
inline Color goldDark = Color{166, 124, 46, 255}; // #a67c2e
inline Color cream = Color{243, 232, 207, 255};   // #f3e8cf
inline Color wine = Color{122, 31, 46, 255};      // #7a1f2e
inline Color ink = Color{8, 25, 26, 255};         // #08191a
inline Color ok = Color{127, 214, 162, 255};      // #7fd6a2
}  // namespace palette

inline Color feltDeep() { return palette::feltDeep; }
inline Color felt() { return palette::felt; }
inline Color feltLight() { return palette::feltLight; }
inline Color wood() { return palette::wood; }
inline Color gold() { return palette::gold; }
inline Color goldHi() { return palette::goldHi; }
inline Color goldDark() { return palette::goldDark; }
inline Color cream() { return palette::cream; }
inline Color wine() { return palette::wine; }
inline Color ink() { return palette::ink; }
inline Color ok() { return palette::ok; }

// 0 = Classic (the default teal felt), 1 = Midnight, 2 = Crimson.
constexpr int kThemeCount = 3;
// Rewrites the palette and drops the baked table background so the next
// frame regenerates it from the new colours.
void applyTheme(int index);

Color mix(Color a, Color b, float t);
float roundness(float radiusPx, float w, float h);
void rounded(Rectangle r, float radiusPx, Color fill);
void roundedOutline(Rectangle r, float radiusPx, float thick, Color edge);
void glow(Rectangle r, float radiusPx);

// The felt tabletop, faint centred game-logo watermark and wood/gold inset
// frame, shared by all scenes. logoAlpha: menu screens ~0.10, gameplay ~0.16
// (10Mahra port).
void drawTableBackground(float logoAlpha = 0.10f);
void styleShutdown();

// A labelled pill as used on the gameplay top bar.
void chip(float x, float y, float w, const std::string& labelKey, const std::string& value);

// A title with the soft shadow used on the gameplay prompt.
void title(const std::string& key, float y, int size);

}  // namespace dash::px
