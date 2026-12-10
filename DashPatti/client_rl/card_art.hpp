#pragma once
#include <string>

#include "core/card.hpp"
#include "raylib.h"

namespace dash::card_art {

// Loads the card face textures (client_rl/assets/cards/*.png) if they are
// present.  Safe to call when the art is missing: the draw helpers then
// return false and the caller falls back to the vector card look.
void init(const std::string& assetDir = "");
void shutdown();
bool ready();

// Draw the face of `c` into `dst`.  Returns false when there is no texture.
bool draw(const Card& c, Rectangle dst, Color tint = WHITE);

// Draw the card back into `dst`.  Returns false when there is no texture.
bool drawBack(Rectangle dst, Color tint = WHITE);

}  // namespace dash::card_art
