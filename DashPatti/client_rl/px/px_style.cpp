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

// DashPatti's own brand icon as the faint table watermark (port of 10Mahra's
// logo_watermark mechanism, not their artwork). Loaded direct via LoadTexture
// (no FileExists gate: access() cannot see inside the APK; raylib's fopen()
// shim can, and the first candidate is the APK assets-root path).
Texture2D g_logo{};
bool g_logoTried = false;

Texture2D* logoTexture() {
    if (!g_logoTried) {
        g_logoTried = true;
        const char* candidates[] = {"icons/window_icon_256.png",
                                    "assets/icons/window_icon_256.png",
                                    "../assets/icons/window_icon_256.png",
                                    "client_rl/assets/icons/window_icon_256.png"};
        for (const char* path : candidates) {
            g_logo = LoadTexture(path);
            if (g_logo.id != 0) {
                GenTextureMipmaps(&g_logo);
                SetTextureFilter(g_logo, TEXTURE_FILTER_TRILINEAR);
                break;
            }
        }
    }
    return g_logo.id != 0 ? &g_logo : nullptr;
}

struct ThemeColors {
    Color feltDeep, felt, feltLight, wood, gold, goldHi, goldDark, cream, wine, ink, ok;
};

// Same roles in every theme: only the felt/wood family and its accents move,
// so every screen keeps the gold-trim, cream-type look.
const ThemeColors kThemes[kThemeCount] = {
    // Classic: the original dark teal table.
    {{10, 42, 43, 255}, {14, 59, 58, 255}, {23, 96, 90, 255}, {42, 23, 16, 255},
     {224, 180, 92, 255}, {244, 212, 137, 255}, {166, 124, 46, 255},
     {243, 232, 207, 255}, {122, 31, 46, 255}, {8, 25, 26, 255}, {127, 214, 162, 255}},
    // Midnight: deep indigo felt, cool cream, a paler gold.
    {{8, 14, 38, 255}, {13, 22, 58, 255}, {30, 48, 110, 255}, {18, 12, 30, 255},
     {214, 186, 120, 255}, {240, 224, 170, 255}, {150, 120, 60, 255},
     {232, 236, 248, 255}, {80, 28, 70, 255}, {5, 8, 20, 255}, {120, 200, 220, 255}},
    // Crimson: wine-red felt, warm cream, a deeper gold.
    {{36, 8, 14, 255}, {58, 12, 20, 255}, {96, 26, 34, 255}, {28, 12, 10, 255},
     {226, 178, 88, 255}, {246, 214, 150, 255}, {160, 112, 42, 255},
     {246, 236, 218, 255}, {122, 20, 30, 255}, {20, 6, 8, 255}, {130, 210, 160, 255}},
};

}  // namespace

void applyTheme(int index) {
    const int i = std::max(0, std::min(kThemeCount - 1, index));
    const ThemeColors& t = kThemes[i];
    palette::feltDeep = t.feltDeep;
    palette::felt = t.felt;
    palette::feltLight = t.feltLight;
    palette::wood = t.wood;
    palette::gold = t.gold;
    palette::goldHi = t.goldHi;
    palette::goldDark = t.goldDark;
    palette::cream = t.cream;
    palette::wine = t.wine;
    palette::ink = t.ink;
    palette::ok = t.ok;
    // The table background is baked from the palette: rebuild it lazily.
    styleShutdown();
}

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
// Many thin, tightly packed outlines with a quadratic falloff read as one
// continuous haze (the old six 3.5px-spaced bands showed as rings), and a
// slow breathing pulse says "you can act on this".
void glow(Rectangle r, float radiusPx) {
    const float pulse = 0.75f + 0.25f * std::sin(static_cast<float>(GetTime()) * 2.6f);
    const int steps = 12;
    for (int i = steps; i >= 1; --i) {
        const float e = static_cast<float>(i) * 1.4f;
        const float f = 1.0f - static_cast<float>(i) / static_cast<float>(steps + 1);
        Rectangle g{r.x - e, r.y - e, r.width + 2.0f * e, r.height + 2.0f * e};
        const unsigned char a = static_cast<unsigned char>(70.0f * f * f * pulse);
        roundedOutline(g, radiusPx + e, 1.6f, Color{gold().r, gold().g, gold().b, a});
    }
    roundedOutline(r, radiusPx, 2.0f, goldHi());
}

void drawTableBackground(float logoAlpha) {
    // Stretch the baked felt gradient over the full (possibly widened)
    // canvas, and move the wood/gold frame inset to the canvas edges.
    const Rectangle canvas = layout::canvasRect();
    const Texture2D tex = backgroundTexture();
    DrawTexturePro(tex, Rectangle{0, 0, static_cast<float>(tex.width),
                                  static_cast<float>(tex.height)},
                   canvas, Vector2{0, 0}, 0.0f, WHITE);
    // Faint centred game-logo watermark on the felt, under everything else
    // (10Mahra: 0.66 * canvas height, cream tint). Canvas centre in design
    // coords is always (640, 360), so this stays centred on wide screens.
    if (Texture2D* wm = logoTexture()) {
        const float d = canvas.height * 0.66f;
        const float cx = canvas.x + canvas.width * 0.5f;
        const float cy = canvas.y + canvas.height * 0.5f;
        Color tint = cream();
        tint.a = static_cast<unsigned char>(std::lround(logoAlpha * 255.0f));
        DrawTexturePro(*wm, Rectangle{0, 0, static_cast<float>(wm->width),
                                      static_cast<float>(wm->height)},
                       Rectangle{cx - d / 2, cy - d / 2, d, d}, Vector2{0, 0}, 0.0f, tint);
    }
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
    if (g_logo.id != 0) UnloadTexture(g_logo);
    g_logo = Texture2D{};
    g_logoTried = false;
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
