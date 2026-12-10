#include "px_style.hpp"

#include <algorithm>
#include <cmath>

#include "client_rl/i18n.hpp"
#include "client_rl/layout.hpp"

namespace dash::px {
namespace {

float colorLerp(float a, float b, float t) { return a + (b - a) * t; }

Texture2D g_background{};

Texture2D backgroundTexture() {
    if (g_background.id != 0) return g_background;
    Image img = GenImageColor(1280, 720, felt());
    const float cx = 640.0f, cy = 345.6f, rx = 768.0f, ry = 396.0f;
    for (int y = 0; y < 720; ++y) {
        for (int x = 0; x < 1280; ++x) {
            float dx = (x - cx) / rx;
            float dy = (y - cy) / ry;
            float t = std::min(1.0f, std::sqrt(dx * dx + dy * dy));
            Color c = t <= 0.55f ? mix(feltLight(), felt(), t / 0.55f)
                                 : mix(felt(), feltDeep(), (t - 0.55f) / 0.45f);
            // inset shadow: darken the last 120 px towards the border
            float edge = static_cast<float>(
                std::min(std::min(x, 1279 - x), std::min(y, 719 - y)));
            float v = std::clamp(1.0f - edge / 120.0f, 0.0f, 1.0f);
            v *= v;
            float shade = 1.0f - 0.45f * v;
            c.r = static_cast<unsigned char>(c.r * shade);
            c.g = static_cast<unsigned char>(c.g * shade);
            c.b = static_cast<unsigned char>(c.b * shade);
            ImageDrawPixel(&img, x, y, c);
        }
    }
    g_background = LoadTextureFromImage(img);
    UnloadImage(img);
    return g_background;
}

}  // namespace

Color feltDeep() { return Color{10, 42, 43, 255}; }
Color felt() { return Color{14, 59, 58, 255}; }
Color feltLight() { return Color{23, 96, 90, 255}; }
Color wood() { return Color{42, 23, 16, 255}; }
Color gold() { return Color{224, 180, 92, 255}; }
Color goldHi() { return Color{244, 212, 137, 255}; }
Color goldDark() { return Color{166, 124, 46, 255}; }
Color cream() { return Color{243, 232, 207, 255}; }
Color wine() { return Color{122, 31, 46, 255}; }
Color ink() { return Color{8, 25, 26, 255}; }
Color ok() { return Color{127, 214, 162, 255}; }

Color mix(Color a, Color b, float t) {
    return Color{static_cast<unsigned char>(colorLerp(a.r, b.r, t)),
                 static_cast<unsigned char>(colorLerp(a.g, b.g, t)),
                 static_cast<unsigned char>(colorLerp(a.b, b.b, t)), 255};
}

float roundness(float radiusPx, float w, float h) {
    float half = std::min(w, h) * 0.5f;
    if (half <= 0.0f) return 1.0f;
    return std::min(1.0f, radiusPx / half);
}

void rounded(Rectangle r, float radiusPx, Color fill) {
    DrawRectangleRounded(r, roundness(radiusPx, r.width, r.height), 12, fill);
}

void roundedOutline(Rectangle r, float radiusPx, float thick, Color edge) {
    DrawRectangleRoundedLinesEx(r, roundness(radiusPx, r.width, r.height), 12, thick, edge);
}

// A soft golden halo around a rectangle (the CSS box-shadow glow).
void glow(Rectangle r, float radiusPx) {
    for (int i = 6; i >= 1; --i) {
        float e = static_cast<float>(i) * 3.5f;
        Rectangle g{r.x - e, r.y - e, r.width + 2.0f * e, r.height + 2.0f * e};
        unsigned char a = static_cast<unsigned char>(52 / i);
        roundedOutline(g, radiusPx + e, 2.0f, Color{gold().r, gold().g, gold().b, a});
    }
    roundedOutline(r, radiusPx, 3.0f, gold());
}

void drawTableBackground() {
    // Stretch the baked felt gradient over the full (possibly widened)
    // canvas, and move the wood/gold frame inset to the canvas edges.
    const Rectangle canvas = layout::canvasRect();
    const Texture2D tex = backgroundTexture();
    DrawTexturePro(tex, Rectangle{0, 0, static_cast<float>(tex.width),
                                  static_cast<float>(tex.height)},
                   canvas, Vector2{0, 0}, 0.0f, WHITE);
    const float x0 = canvas.x, x1 = canvas.x + canvas.width;
    // box-shadow: inset 0 0 0 10px wood, inset 0 0 0 12px gold2
    DrawRectangleRec(Rectangle{x0, 0, canvas.width, 10}, wood());
    DrawRectangleRec(Rectangle{x0, 710, canvas.width, 10}, wood());
    DrawRectangleRec(Rectangle{x0, 10, 10, 700}, wood());
    DrawRectangleRec(Rectangle{x1 - 10, 10, 10, 700}, wood());
    DrawRectangleRec(Rectangle{x0 + 10, 10, canvas.width - 20, 2}, goldDark());
    DrawRectangleRec(Rectangle{x0 + 10, 708, canvas.width - 20, 2}, goldDark());
    DrawRectangleRec(Rectangle{x0 + 10, 12, 2, 696}, goldDark());
    DrawRectangleRec(Rectangle{x1 - 12, 12, 2, 696}, goldDark());
}

void styleShutdown() {
    if (g_background.id != 0) UnloadTexture(g_background);
    g_background = Texture2D{};
}

void chip(float x, float y, float w, const std::string& labelKey, const std::string& value) {
    Rectangle r{x, y, w, 32.0f};
    rounded(r, 16.0f, Color{5, 20, 20, 150});
    roundedOutline(r, 16.0f, 1.0f, Color{gold().r, gold().g, gold().b, 120});
    i18n::draw(labelKey, x + 16.0f, y + 7.0f, 15, cream());
    float vw = i18n::widthRaw(value, 18);
    i18n::drawRaw(value, x + w - 16.0f - vw, y + 5.0f, 18, gold());
}

void title(const std::string& key, float y, int size) {
    float w = i18n::width(key, size);
    float x = 640.0f - w * 0.5f;
    // i18n::draw takes the top-left of the glyph box, not a baseline.
    i18n::draw(key, x + 2.0f, y + 2.0f, size, Color{0, 0, 0, 150});
    i18n::draw(key, x, y, size, gold());
    // a short gold rule under the title, matching the table's trim
    DrawRectangle(static_cast<int>(640.0f - 60.0f), static_cast<int>(y + size + 6.0f), 120, 2,
                  Color{gold().r, gold().g, gold().b, 150});
}

}  // namespace dash::px
