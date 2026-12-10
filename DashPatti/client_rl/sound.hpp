#pragma once
#include <string>

namespace dash::sound {

// The embedded SFX bank (see tools/gen_sounds.py).
void init();
void shutdown();
bool available();

void play(const std::string& key);
// Picks one of prefix_1 .. prefix_N at random, e.g. ("card_play", 3).
void playVariation(const char* prefix, int count);
void setSfxEnabled(bool enabled);
void setMusicEnabled(bool enabled);
void update();  // keeps the music bed looping

}  // namespace dash::sound
