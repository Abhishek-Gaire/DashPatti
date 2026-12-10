#pragma once
// text_atlas.hpp — shaped-text rendering from a baked atlas (the 10Mahra
// approach). The atlas is produced offline by tools/gen_text_atlas.py
// (Pillow + RAQM / HarfBuzz, FreeSans), so the client never shapes
// Devanagari itself. draw()/measure() greedily match the longest baked
// string at each position and fall back to the raylib font for anything
// not in the sheet (all ASCII is baked in, but i18n only routes Devanagari
// text here, keeping stb's pixel-exact Latin everywhere else).

#include <string>
#include <unordered_map>
#include <utility>

#include "raylib.h"

namespace dash {

struct Sprite {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

using SpriteMap = std::unordered_map<std::string, Sprite>;

class TextAtlas {
public:
    // Optional explicit path (set from i18n asset lookup), then conventional
    // locations relative to the working directory.
    void setPath(std::string path) { path_ = std::move(path); }
    bool load();
    bool loaded() const { return texture_.id != 0; }
    const std::string& path() const { return path_; }
    void unload();

    // Draw `text` with its top-left at `pos` (the same place DrawTextEx
    // puts the line top), scaling sprites from the baked base size.
    void draw(Font fallback, const std::string& text, Vector2 pos, float size,
              Color tint, bool centered = false) const;
    float measure(Font fallback, const std::string& text, float size) const;

private:
    Texture2D texture_{};
    std::string path_;
};

// Process-wide atlas, loaded once at startup from i18n::init().
TextAtlas& textAtlas();

void drawText(Font fallback, const std::string& text, Vector2 pos, float size,
              Color tint, bool centered = false);
float textWidth(Font fallback, const std::string& text, float size);

}  // namespace dash
