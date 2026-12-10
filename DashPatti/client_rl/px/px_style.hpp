#pragma once
#include <string>

#include "raylib.h"

namespace dash::px {

// The gameplay palette.  Every screen uses it so menus and the table share
// one visual language: dark teal felt, gold trim, cream type.
Color feltDeep();   // #0a2a2b
Color felt();       // #0e3b3a
Color feltLight();  // #17605a
Color wood();       // #2a1710
Color gold();       // #e0b45c
Color goldHi();     // #f4d489
Color goldDark();   // #a67c2e
Color cream();      // #f3e8cf
Color wine();       // #7a1f2e
Color ink();        // #08191a
Color ok();         // #7fd6a2

Color mix(Color a, Color b, float t);
float roundness(float radiusPx, float w, float h);
void rounded(Rectangle r, float radiusPx, Color fill);
void roundedOutline(Rectangle r, float radiusPx, float thick, Color edge);
void glow(Rectangle r, float radiusPx);

// The felt tabletop and wood/gold inset frame, shared by all scenes.
void drawTableBackground();
void styleShutdown();

// A labelled pill as used on the gameplay top bar.
void chip(float x, float y, float w, const std::string& labelKey, const std::string& value);

// A title with the soft shadow used on the gameplay prompt.
void title(const std::string& key, float y, int size);

}  // namespace dash::px
