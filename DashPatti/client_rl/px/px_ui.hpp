#pragma once
#include <string>
#include <utility>
#include <vector>

#include "core/card.hpp"
#include "raylib.h"

namespace dash::px {

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool contains(Vector2 p) const {
        return p.x >= x && p.x <= x + w && p.y >= y && p.y <= y + h;
    }
};

enum class Align { Left, Center, Right };

// Registers the clickable rectangles of the current frame.
class HitMap {
public:
    void clear() { items_.clear(); }
    void add(const std::string& id, Rect r) { items_.emplace_back(id, r); }
    // The registered items in draw order (focus navigation walks them).
    const std::vector<std::pair<std::string, Rect>>& items() const { return items_; }
    // The topmost (last drawn) id under the pointer, empty when none.
    std::string hit(Vector2 p) const {
        for (size_t i = items_.size(); i > 0; --i) {
            if (items_[i - 1].second.contains(p)) return items_[i - 1].first;
        }
        return std::string();
    }

private:
    std::vector<std::pair<std::string, Rect>> items_;
};

void panel(Rect r, Color fill, Color edge);
void label(const std::string& key, Rect r, int size, Color color, Align align = Align::Left);
void rawLabel(const std::string& text, Rect r, int size, Color color, Align align = Align::Left);
// A translated key followed by plain text (a number, a colon, ...).
void labelThen(const std::string& key, const std::string& suffix, Rect r, int size, Color color,
                Align align = Align::Left);
bool button(HitMap& hits, const std::string& id, Rect r, const std::string& labelKey, bool enabled = true,
            int size = 22);
// A selectable option: gold (with the gameplay glow) when selected, dark when not.
void choice(HitMap& hits, const std::string& id, Rect r, const std::string& labelKey, bool selected,
            int size = 20);
void card(Vector2 center, float w, float h, const Card& c, int maalRank, bool dimmed = false);
void cardBack(Vector2 center, float w, float h);
void pip(Rect r, bool filled, Color color);

}  // namespace dash::px
