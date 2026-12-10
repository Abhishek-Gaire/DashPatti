#pragma once
#include <map>
#include <string>

#include "raylib.h"

namespace dash::i18n {

enum class Lang { En, Ne };

// Loads the string table (strings.json) and the Nepali glyph atlas.
void init(const std::string& assetDir = "");
void shutdown();

void setLang(Lang lang);
Lang lang();
void toggleLang();

// Localized text for a key (falls back to English, then to the key itself).
const std::string& t(const std::string& key);

// True when the text is a known translation key (then it is drawn from the
// glyph atlas in Nepali).
bool isKey(const std::string& text);

// The loaded Latin font (with the card suit symbols included).
Font font();

// Draw localized text with the given baseline position.
void draw(const std::string& key, float x, float baselineY, int size, Color color);
void drawRaw(const std::string& text, float x, float baselineY, int size, Color color);
float width(const std::string& key, int size);
float widthRaw(const std::string& text, int size);

}  // namespace dash::i18n
