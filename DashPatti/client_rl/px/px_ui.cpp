#include "px_ui.hpp"

#include "client_rl/card_art.hpp"
#include "client_rl/i18n.hpp"
#include "client_rl/px/px_style.hpp"
#include "client_rl/theme.hpp"

namespace dash::px {
namespace {

const char* kSuitGlyphs[4] = {"\xe2\x99\xa5", "\xe2\x99\xa6", "\xe2\x99\xa0", "\xe2\x99\xa3"};

}  // namespace

void panel(Rect r, Color fill, Color edge) {
    Rectangle rect{r.x, r.y, r.w, r.h};
    rounded(rect, 12.0f, fill);
    roundedOutline(rect, 12.0f, 1.0f, edge);
}

void label(const std::string& key, Rect r, int size, Color color, Align align) {
    if (i18n::t(key).empty()) {
        // not a translated string (a symbol, a number): draw it as it is
        rawLabel(key, r, size, color, align);
        return;
    }
    float w = i18n::width(key, size);
    float x = r.x;
    if (align == Align::Center) x = r.x + (r.w - w) * 0.5f;
    else if (align == Align::Right) x = r.x + r.w - w;
    i18n::draw(key, x, r.y + static_cast<float>(size), size, color);
}

void rawLabel(const std::string& text, Rect r, int size, Color color, Align align) {
    if (i18n::isKey(text)) {
        // a translation key: draw it from the glyph atlas in Nepali
        label(text, r, size, color, align);
        return;
    }
    float w = i18n::widthRaw(text, size);
    float x = r.x;
    if (align == Align::Center) x = r.x + (r.w - w) * 0.5f;
    else if (align == Align::Right) x = r.x + r.w - w;
    i18n::drawRaw(text, x, r.y + static_cast<float>(size), size, color);
}

void labelThen(const std::string& key, const std::string& suffix, Rect r, int size, Color color,
                Align align) {
    float keyWidth = i18n::width(key, size);
    float suffixWidth = i18n::widthRaw(suffix, size);
    float total = keyWidth + suffixWidth;
    float x = r.x;
    if (align == Align::Center) x = r.x + (r.w - total) * 0.5f;
    else if (align == Align::Right) x = r.x + r.w - total;
    i18n::draw(key, x, r.y + static_cast<float>(size), size, color);
    if (!suffix.empty()) {
        i18n::drawRaw(suffix, x + keyWidth, r.y + static_cast<float>(size), size, color);
    }
}

bool button(HitMap& hits, const std::string& id, Rect r, const std::string& labelKey, bool enabled,
            int size) {
    Rectangle rect{r.x, r.y, r.w, r.h};
    if (enabled) {
        glow(rect, 12.0f);
        rounded(rect, 12.0f, gold());
        roundedOutline(rect, 12.0f, 2.0f, Color{246, 220, 160, 255});
    } else {
        rounded(rect, 12.0f, Color{5, 20, 20, 150});
        roundedOutline(rect, 12.0f, 1.0f, Color{gold().r, gold().g, gold().b, 90});
    }
    label(labelKey, r, size, enabled ? ink() : theme::textDim(), Align::Center);
    if (enabled) hits.add(id, r);
    return enabled;
}

void choice(HitMap& hits, const std::string& id, Rect r, const std::string& labelKey, bool selected,
            int size) {
    Rectangle rect{r.x, r.y, r.w, r.h};
    if (selected) {
        glow(rect, 12.0f);
        rounded(rect, 12.0f, gold());
        roundedOutline(rect, 12.0f, 2.0f, Color{246, 220, 160, 255});
    } else {
        rounded(rect, 12.0f, Color{5, 20, 20, 150});
        roundedOutline(rect, 12.0f, 1.0f, Color{gold().r, gold().g, gold().b, 120});
    }
    label(labelKey, r, size, selected ? ink() : cream(), Align::Center);
    hits.add(id, r);
}

void card(Vector2 center, float w, float h, const Card& c, int maalRank, bool dimmed) {
    bool maal = c.rank == maalRank;
    Rectangle r{center.x - w * 0.5f, center.y - h * 0.5f, w, h};
    if (maal) {
        DrawRectangleRounded(Rectangle{r.x - 5, r.y - 5, r.width + 10, r.height + 10}, 0.12f, 8,
                             theme::gold());
    }
    Color tint = dimmed ? Color{150, 150, 150, 220} : WHITE;
    if (card_art::draw(c, r, tint)) return;
    DrawRectangleRounded(r, 0.10f, 8, dimmed ? theme::panelLight() : theme::cardFace());
    DrawRectangleRoundedLines(r, 0.10f, 8, theme::cardEdge());
    std::string rank(1, rankChar(c.rank));
    Color sc = theme::suitChar(c.suit);
    float rs = h * 0.26f;
    i18n::drawRaw(rank, r.x + w * 0.10f, r.y + rs + h * 0.06f, static_cast<int>(rs), sc);
    i18n::drawRaw(kSuitGlyphs[c.suit & 3], r.x + w * 0.5f - rs * 0.45f, r.y + h * 0.62f,
                  static_cast<int>(h * 0.34f), sc);
    i18n::drawRaw(kSuitGlyphs[c.suit & 3], r.x + w - rs * 1.15f, r.y + h - h * 0.06f,
                  static_cast<int>(rs * 0.85f), sc);
}

void cardBack(Vector2 center, float w, float h) {
    Rectangle r{center.x - w * 0.5f, center.y - h * 0.5f, w, h};
    if (card_art::drawBack(r)) return;
    DrawRectangleRounded(r, 0.10f, 8, theme::cardBack());
    DrawRectangleRoundedLines(r, 0.10f, 8, theme::accent());
    DrawRectangleRounded(Rectangle{r.x + 6, r.y + 6, r.width - 12, r.height - 12}, 0.08f, 6,
                         theme::accentDark());
}

void pip(Rect r, bool filled, Color color) {
    Rectangle rect{r.x, r.y, r.w, r.h};
    if (filled) {
        DrawRectangleRounded(rect, 0.5f, 6, color);
    } else {
        DrawRectangleRoundedLines(rect, 0.5f, 6, color);
    }
}

}  // namespace dash::px
