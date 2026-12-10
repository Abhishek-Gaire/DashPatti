#include "app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "client_rl/card_art.hpp"
#include "client_rl/i18n.hpp"
#include "rlgl.h"
#include "client_rl/px/px_gameplay.hpp"
#include "client_rl/px/px_style.hpp"
#include "client_rl/sound.hpp"
#include "client_rl/theme.hpp"
#include "core/rules.hpp"

namespace dash {
namespace {

const char* kSeatKeys[4] = {"seat_south", "seat_west", "seat_north", "seat_east"};

// The UI is authored in a fixed 1280x720 design space.  When the window is
// resized or maximised the space is scaled uniformly and letterboxed inside
// the window (the same canvas trick the 10 Mahra client uses).
constexpr float kDesignW = 1280.0f;
constexpr float kDesignH = 720.0f;

float uiScale() {
    const float sw = static_cast<float>(GetScreenWidth());
    const float sh = static_cast<float>(GetScreenHeight());
    if (sw <= 0.0f || sh <= 0.0f) return 1.0f;
    return std::min(sw / kDesignW, sh / kDesignH);
}

Vector2 uiOffset() {
    const float s = uiScale();
    return {(static_cast<float>(GetScreenWidth()) - kDesignW * s) * 0.5f,
            (static_cast<float>(GetScreenHeight()) - kDesignH * s) * 0.5f};
}

// Window pixels -> design-space coordinates (for hit testing and dragging).
Vector2 uiMouse() {
    const float s = uiScale();
    const Vector2 off = uiOffset();
    const Vector2 m = GetMousePosition();
    return {(m.x - off.x) / s, (m.y - off.y) / s};
}

void beginDesignSpace() {
    const Vector2 off = uiOffset();
    rlPushMatrix();
    rlTranslatef(off.x, off.y, 0.0f);  // letterbox/pillarbox offset, in pixels
    const float s = uiScale();
    rlScalef(s, s, 1.0f);              // design space -> window pixels
}

void endDesignSpace() { rlPopMatrix(); }

// BeginScissorMode works in framebuffer pixels and ignores the rlgl matrix,
// so design-space rectangles are converted through the same scale/offset.
void beginScissorDesign(Rectangle r) {
    const float s = uiScale();
    const Vector2 off = uiOffset();
    BeginScissorMode(static_cast<int>(std::lround(r.x * s + off.x)),
                     static_cast<int>(std::lround(r.y * s + off.y)),
                     static_cast<int>(std::lround(r.width * s)),
                     static_cast<int>(std::lround(r.height * s)));
}

std::string numberText(int value) { return std::to_string(value); }

// "2450" -> "2,450" for the Home coin chip.
std::string coinText(int value) {
    std::string digits = std::to_string(value < 0 ? -static_cast<long long>(value) : value);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return value < 0 ? "-" + out : out;
}

bool hasNonAscii(const std::string& s) {
    for (unsigned char c : s) {
        if (c >= 0x80) return true;
    }
    return false;
}

// Centre `text` at cx with its line top at `top`, through the i18n font/atlas
// routing (Devanagari text is shaped by the atlas inside drawRaw).
float drawCentered(const std::string& text, float cx, float top, int size, Color c) {
    float w = i18n::widthRaw(text, size);
    i18n::drawRaw(text, cx - w * 0.5f, top, size, c);
    return w;
}

// Letter-spaced centred text (the HTML `letter-spacing`). Per-character only
// for plain ASCII/Latin; anything else (Devanagari) keeps whole-string shaping.
void drawTrackedCentered(const std::string& text, float cx, float top, int size, Color c,
                         float tracking) {
    if (text.empty()) return;
    if (hasNonAscii(text)) {
        drawCentered(text, cx, top, size, c);
        return;
    }
    float total = 0.0f;
    for (char ch : text) total += i18n::widthRaw(std::string(1, ch), size) + tracking;
    float x = cx - total * 0.5f;
    for (char ch : text) {
        std::string glyph(1, ch);
        float gw = i18n::widthRaw(glyph, size);
        if (ch != ' ') DrawTextEx(i18n::font(), glyph.c_str(), Vector2{x, top},
                                  static_cast<float>(size), 1.0f, c);
        x += gw + tracking;
    }
}

// Vertical three-stop gradient inside a rounded rect, drawn as 1px strips
// whose ends follow the corner circles (the PLAY button's gold gradient).
void gradientRounded(Rectangle r, float radius, Color top, Color mid, Color bottom) {
    int steps = std::max(1, static_cast<int>(std::ceil(r.height)));
    for (int i = 0; i < steps; ++i) {
        float t = (static_cast<float>(i) + 0.5f) / r.height;
        Color c = t < 0.55f ? px::mix(top, mid, t / 0.55f)
                            : px::mix(mid, bottom, (t - 0.55f) / 0.45f);
        float inset = 0.0f;
        float dTop = static_cast<float>(i) + 0.5f;
        if (dTop < radius) {
            float dy = radius - dTop;
            inset = std::max(inset, radius - std::sqrt(std::max(0.0f, radius * radius - dy * dy)));
        }
        float dBot = r.height - dTop;
        if (dBot < radius) {
            float dy = radius - dBot;
            inset = std::max(inset, radius - std::sqrt(std::max(0.0f, radius * radius - dy * dy)));
        }
        DrawRectangleRec(Rectangle{r.x + inset, r.y + static_cast<float>(i),
                                   r.width - 2.0f * inset, 1.05f},
                         c);
    }
}

float smooth01(float t) {
    float u = std::clamp(t, 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

std::string upperAscii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    return s;
}

// Reset-button label with its leading ↺ drawn from the font (the atlas
// font has no ↺ glyph; DejaVu does), the rest via the normal routing.
void drawResetLabel(const std::string& text, float cx, float top, int size, Color c) {
    const std::string arrow = "\xe2\x86\xba";  // U+21BA
    if (text.rfind(arrow, 0) != 0) {
        drawCentered(text, cx, top, size, c);
        return;
    }
    std::string rest = text.substr(arrow.size());
    float arrowW = i18n::widthRaw(arrow, size);
    float spaceW = i18n::widthRaw(" ", size);
    float total = arrowW + spaceW + i18n::widthRaw(rest, size);
    float pen = cx - total * 0.5f;
    i18n::drawRaw(arrow, pen, top, size, c);
    pen += arrowW + spaceW;
    i18n::drawRaw(rest, pen, top, size, c);
}

float trackedWidth(const std::string& text, int size, float tracking) {
    if (text.empty()) return 0.0f;
    if (hasNonAscii(text)) return i18n::widthRaw(text, size);
    float total = 0.0f;
    for (char ch : text) total += i18n::widthRaw(std::string(1, ch), size) + tracking;
    return total;
}

void drawTrackedLeft(const std::string& text, float x, float top, int size, Color c,
                     float tracking) {
    if (text.empty()) return;
    if (hasNonAscii(text)) {
        i18n::drawRaw(text, x, top, size, c);
        return;
    }
    float pen = x;
    for (char ch : text) {
        std::string glyph(1, ch);
        float gw = i18n::widthRaw(glyph, size);
        if (ch != ' ') DrawTextEx(i18n::font(), glyph.c_str(), Vector2{pen, top},
                                  static_cast<float>(size), 1.0f, c);
        pen += gw + tracking;
    }
}

// The drifting suit ghosts (.suit-bg): 26s ease-in-out alternate, -6deg..5deg.
void drawSuitGhost(const char* glyph, float boxX, float boxY, float size, float delay) {
    float cycle = std::fmod(static_cast<float>(GetTime()) + delay, 52.0f);
    float u01 = cycle < 26.0f ? cycle / 26.0f : 1.0f - (cycle - 26.0f) / 26.0f;
    float u = smooth01(u01);
    float w = i18n::widthRaw(glyph, static_cast<int>(size));
    Vector2 centre{boxX + w * 0.5f, boxY + size * 0.5f};
    Color gold = px::gold();
    rlPushMatrix();
    rlTranslatef(centre.x, centre.y - 26.0f * u, 0.0f);
    rlRotatef(-6.0f + 11.0f * u, 0.0f, 0.0f, 1.0f);
    DrawTextEx(i18n::font(), glyph, Vector2{-w * 0.5f, -size * 0.5f}, size, 1.0f,
               Color{gold.r, gold.g, gold.b, 13});
    rlPopMatrix();
}

// The coin wallet pill (.chip) ending at rightEdge; returns its left x.
float drawCoinChip(int coins, float rightEdge, float top, float h, int valueSize) {
    Color gold = px::gold();
    std::string text = coinText(coins);
    float padX = valueSize <= 15 ? 12.0f : 14.0f;
    float w = padX + 18.0f + 8.0f + i18n::widthRaw(text, valueSize) + padX + 2.0f;
    float x = rightEdge - w;
    Rectangle chip{x, top, w, h};
    px::rounded(chip, h * 0.5f, Color{5, 20, 20, 140});
    px::roundedOutline(chip, h * 0.5f, 1.0f, Color{gold.r, gold.g, gold.b, 115});
    Vector2 coinCentre{x + padX + 9.0f, top + h * 0.5f};
    DrawCircleGradient(coinCentre, 9.0f, px::goldHi(), px::goldDark());
    drawCentered("\xe2\x82\xa8", coinCentre.x, coinCentre.y - 6.0f, 11, px::wood());
    i18n::drawRaw(text, coinCentre.x + 9.0f + 8.0f, top + h * 0.5f - valueSize * 0.42f,
                  valueSize, gold);
    return x;
}

// "+400" / "−1,450" for the stats coin cells.
std::string signedCoins(int v) {
    if (v >= 0) return "+" + coinText(v);
    return std::string("\xe2\x88\x92") + coinText(-v);
}

// ---- rich text: <b> gold-hi, <good>/<pure> green, <bad> salmon, <wild> gold,
// ---- <out> dim cream, <i> plain; "\n" forces a line break. ----------------
enum RichStyle { RS_NORMAL = 0, RS_BOLD, RS_GOOD, RS_BAD, RS_WILD, RS_PURE, RS_OUT };

Color richStyleColor(int style, Color base) {
    switch (style) {
        case RS_BOLD: return px::goldHi();
        case RS_GOOD:
        case RS_PURE: return px::ok();
        case RS_BAD: return Color{224, 138, 122, 255};
        case RS_WILD: return px::gold();
        case RS_OUT: {
            Color cream = px::cream();
            return Color{cream.r, cream.g, cream.b, 200};
        }
        default: return base;
    }
}

struct RichWord {
    std::string text;
    int style = RS_NORMAL;
    bool lineBreak = false;
    bool spaceBefore = false;  // whitespace preceded this word in the source
};

std::vector<RichWord> richWords(const std::string& text) {
    std::vector<RichWord> words;
    int style = RS_NORMAL;
    bool pendingSpace = false;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '<') {
            size_t j = text.find('>', i);
            if (j == std::string::npos) break;
            std::string tag = text.substr(i + 1, j - i - 1);
            if (tag == "b") style = RS_BOLD;
            else if (tag == "good") style = RS_GOOD;
            else if (tag == "bad") style = RS_BAD;
            else if (tag == "wild") style = RS_WILD;
            else if (tag == "pure") style = RS_PURE;
            else if (tag == "out") style = RS_OUT;
            else if (tag == "i") style = RS_NORMAL;
            else if (!tag.empty() && tag[0] == '/') style = RS_NORMAL;
            i = j + 1;
            continue;
        }
        if (text[i] == '\n') {
            words.push_back(RichWord{"", RS_NORMAL, true, false});
            pendingSpace = false;
            ++i;
            continue;
        }
        if (text[i] == ' ') {
            pendingSpace = true;
            ++i;
            continue;
        }
        size_t start = i;
        while (i < text.size() && text[i] != ' ' && text[i] != '<' && text[i] != '\n') ++i;
        words.push_back(RichWord{text.substr(start, i - start), style, false, pendingSpace});
        pendingSpace = false;
    }
    return words;
}

struct RichLine {
    std::vector<RichWord> words;
    float width = 0.0f;
};

std::vector<RichLine> richWrap(const std::string& text, float maxW, int size) {
    std::vector<RichLine> lines;
    RichLine cur;
    float spaceW = i18n::widthRaw(" ", size);
    auto flush = [&]() {
        lines.push_back(cur);
        cur = RichLine{};
    };
    for (const RichWord& wd : richWords(text)) {
        if (wd.lineBreak) {
            flush();
            continue;
        }
        float ww = i18n::widthRaw(wd.text, size);
        float add = (!cur.words.empty() && wd.spaceBefore) ? spaceW + ww : ww;
        if (cur.words.empty()) {
            cur.words.push_back(wd);
            cur.width = ww;
        } else if (cur.width + add <= maxW) {
            cur.words.push_back(wd);
            cur.width += add;
        } else {
            flush();
            cur.words.push_back(wd);
            cur.width = ww;
        }
    }
    if (!cur.words.empty() || lines.empty()) flush();
    return lines;
}

// Wrap and (optionally) draw rich text; returns the text block height.
float drawRich(const std::string& text, float x, float y, float maxW, int size, float lineH,
               Color base, bool centered, bool drawIt) {
    std::vector<RichLine> lines = richWrap(text, maxW, size);
    float spaceW = i18n::widthRaw(" ", size);
    for (size_t li = 0; li < lines.size(); ++li) {
        float pen = centered ? x + (maxW - lines[li].width) * 0.5f : x;
        float top = y + static_cast<float>(li) * lineH;
        bool firstWord = true;
        for (const RichWord& wd : lines[li].words) {
            if (!firstWord && wd.spaceBefore) pen += spaceW;
            firstWord = false;
            if (drawIt) i18n::drawRaw(wd.text, pen, top, size, richStyleColor(wd.style, base));
            pen += i18n::widthRaw(wd.text, size);
        }
    }
    return static_cast<float>(lines.size()) * lineH;
}

// Thin gold scrollbar thumb on the right edge of a scroll viewport.
void drawScrollbar(Rectangle view, float scroll, float contentH, bool strong = false) {
    if (contentH <= view.height + 1.0f) return;
    float thumbH = std::max(24.0f, view.height * view.height / contentH);
    float maxS = contentH - view.height;
    float thumbY = view.y + (maxS > 0.0f ? (scroll / maxS) * (view.height - thumbH) : 0.0f);
    const float tw = strong ? 10.0f : 8.0f;
    px::rounded(Rectangle{view.x + view.width - tw, thumbY, tw, thumbH}, tw * 0.5f,
                Color{224, 180, 92, static_cast<unsigned char>(strong ? 150 : 89)});
}

void dragScrollbar(Rectangle view, float& scroll, float contentH) {
    if (contentH <= view.height + 1.0f || !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) return;
    Vector2 m = uiMouse();
    float trackX = view.x + view.width - 8.0f;
    if (m.x < trackX - 6.0f || m.x > view.x + view.width || m.y < view.y ||
        m.y > view.y + view.height) {
        return;
    }
    float thumbH = std::max(24.0f, view.height * view.height / contentH);
    float maxS = contentH - view.height;
    float ratio = std::clamp((m.y - view.y - thumbH * 0.5f) /
                                 std::max(1.0f, view.height - thumbH),
                             0.0f, 1.0f);
    scroll = ratio * maxS;
}

// ---- How-to example groups: mini cards with a caption tag under each ------
struct MiniCard {
    int rank;
    int suit;
    int kind = 0;  // 0 normal (PNG face), 1 maal gold, 2 dimmed faltu, 3 pure ring
};
struct ExGroup {
    std::vector<MiniCard> cards;
    const char* tagKey;
};

std::string miniCardLabel(const MiniCard& c) {
    static const char* kSuits[4] = {"\xe2\x99\xa5", "\xe2\x99\xa6", "\xe2\x99\xa0",
                                    "\xe2\x99\xa3"};
    std::string rank = c.rank == 10 ? "10" : std::string(1, rankChar(c.rank));
    return rank + kSuits[c.suit & 3];
}

void drawMiniCard(const MiniCard& c, float x, float y, bool drawIt) {
    if (!drawIt) return;
    const float w = 58.0f, h = 82.0f;
    Rectangle r{x, y, w, h};
    if (c.kind == 1) {  // maal: gold gradient face with the rank on it
        gradientRounded(r, 6.0f, px::goldHi(), px::gold(), px::goldDark());
        drawCentered(miniCardLabel(c), x + w * 0.5f, y + 33.0f, 17, px::ink());
        return;
    }
    Color tint = c.kind == 2 ? Color{255, 255, 255, 115} : WHITE;
    Card card{c.rank, c.suit};
    if (!card_art::draw(card, r, tint)) {
        px::rounded(r, 6.0f, tint.a < 255 ? Color{243, 232, 207, tint.a} : theme::cardFace());
        drawCentered(miniCardLabel(c), x + w * 0.5f, y + 33.0f, 17, theme::suitChar(c.suit));
    }
    if (c.kind == 3) {
        px::roundedOutline(Rectangle{x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f}, 8.0f, 3.0f,
                           px::ok());
    }
}

// Lay out example groups left-to-right, wrapping like the HTML flex row.
// Returns the block height; draws only when drawIt (measure pass first).
float layoutExamples(const std::vector<ExGroup>& groups, float x, float y, float maxW,
                     bool drawIt) {
    const float cardW = 58.0f, cardH = 82.0f, cardGap = 6.0f, groupGap = 28.0f,
                rowGap = 14.0f;
    float cursorX = x, lineY = y, lineH = 0.0f;
    for (const ExGroup& g : groups) {
        float cardsW = g.cards.empty()
                           ? 0.0f
                           : static_cast<float>(g.cards.size()) * cardW +
                                 static_cast<float>(g.cards.size() - 1) * cardGap;
        std::string tag = i18n::t(g.tagKey);
        std::vector<RichLine> tagLines = richWrap(tag, 300.0f, 16);
        float tagW = 0.0f;
        for (const RichLine& ln : tagLines) tagW = std::max(tagW, ln.width);
        float groupW = std::max(cardsW, tagW);
        float groupH = cardH + 10.0f + static_cast<float>(tagLines.size()) * 26.0f;
        if (cursorX > x && cursorX + groupW > x + maxW) {
            cursorX = x;
            lineY += lineH + rowGap;  // tighter than the sideways gap
            lineH = 0.0f;
        }
        if (drawIt) {
            float cardsX = cursorX + (groupW - cardsW) * 0.5f;
            for (size_t i = 0; i < g.cards.size(); ++i) {
                drawMiniCard(g.cards[i], cardsX + static_cast<float>(i) * (cardW + cardGap),
                             lineY, true);
            }
            float tagX = cursorX + (groupW - tagW) * 0.5f;
            Color cream = px::cream();
            drawRich(tag, tagX, lineY + cardH + 10.0f, tagW, 16, 26.0f, cream, true, true);
        }
        cursorX += groupW + groupGap;
        lineH = std::max(lineH, groupH);
    }
    return (lineY + lineH) - y;
}

// Same five steps as 10 Mahra: the Home/Lobby play path, then Settings, Stats
// and How To Play.  Gameplay is left out on purpose - its cards depend on the
// live deal, and the felt tabletop is already warmed by the first menu scene.
struct PrewarmEntry { Scene scene; const char* status; };
constexpr PrewarmEntry kPrewarm[] = {
    {Scene::Home, "Setting the table..."},
    {Scene::Lobby, "Gathering players..."},
    {Scene::Settings, "Tuning the settings..."},
    {Scene::Stats, "Counting the scores..."},
    {Scene::HowTo, "Reading the rules..."},
};
constexpr int kPrewarmCount = static_cast<int>(sizeof(kPrewarm) / sizeof(kPrewarm[0]));

// Splash copy is raw Latin text on purpose: the Nepali glyph atlas is baked
// offline from strings.json, so brand-new keys would render as tofu until it
// is regenerated.
const char* const kSplashTips[] = {
    "Each player gets 10 cards; the face-up card beside the stock sets the maal rank.",
    "Draw from the stock or take the top discard, then throw one card away.",
    "Declare with 4 + 3 + 3 cards in melds and discard the 11th (faltu).",
    "Win 2 or more of the 4 rounds to take the stake.",
};
constexpr int kSplashTipCount = static_cast<int>(sizeof(kSplashTips) / sizeof(kSplashTips[0]));
constexpr float kSplashMinSeconds = 1.0f;
constexpr float kSplashLeaveSeconds = 0.35f;
constexpr float kSplashTipSeconds = 3.0f;
constexpr int kSplashPaintFirstFrames = 3;

// The same brand icon used for the window, loaded as a texture for the splash.
Texture2D loadBrandTexture() {
    for (const char* path : {"assets/icons/window_icon_256.png",
                             "../assets/icons/window_icon_256.png",
                             "client_rl/assets/icons/window_icon_256.png"}) {
        if (!FileExists(path)) continue;
        Image img = LoadImage(path);
        if (!IsImageValid(img)) continue;
        Texture2D tex = LoadTextureFromImage(img);
        UnloadImage(img);
        return tex;
    }
    return Texture2D{};
}

}  // namespace

bool App::init(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--verbose") {
            verbose_ = true;
        } else if (arg == "--seed" && i + 1 < argc) {
            seed_ = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--local" || arg == "--atlas") {
            // The only transport is the in-process room; the atlas is always
            // loaded next to the client.
        }
    }
    if (seed_ == 0) seed_ = static_cast<uint64_t>(std::time(nullptr));

    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(1280, 720, "DashPatti - 10 Patti");
    // The layout is designed for a 1280x720 canvas, so the window may be
    // maximised or made fullscreen freely but never dragged smaller than that
    // (unless the monitor itself is smaller, so the window still fits).
    {
        int minW = static_cast<int>(kDesignW), minH = static_cast<int>(kDesignH);
        const int mon = GetCurrentMonitor();
        if (GetMonitorWidth(mon) > 0) minW = std::min(minW, GetMonitorWidth(mon));
        if (GetMonitorHeight(mon) > 0) minH = std::min(minH, GetMonitorHeight(mon));
        SetWindowMinSize(minW, minH);
    }
    // Window icon from the shipped brand assets; harmless if not installed.
    for (const char* path : {"assets/icons/window_icon_256.png",
                             "../assets/icons/window_icon_256.png"}) {
        if (!FileExists(path)) continue;
        Image icon = LoadImage(path);
        if (IsImageValid(icon)) {
            SetWindowIcon(icon);
            UnloadImage(icon);
        }
        break;
    }
    SetTargetFPS(60);
    splashIcon_ = loadBrandTexture();

    i18n::init();
    card_art::init();
    sound::init();
    sound::setSfxEnabled(settings_.sfx);
    sound::setMusicEnabled(settings_.music);
    settingsStore_.load(settings_);
    statsStore_.load(stats_);
    i18n::setLang(settings_.language == "ne" ? i18n::Lang::Ne : i18n::Lang::En);

    // Daily check-in: +500 coins for opening the game on a new calendar
    // day (a fresh install has no claim date yet, so it is granted too).
    // Persist immediately so a quick quit cannot claim it twice today.
    if (claimDailyBonus(stats_, todayLocalDate())) {
        statsStore_.save(stats_);
        dailyBonusPending_ = true;  // toasted once the splash clears
    }

    room_.setVerbose(verbose_);
    room_.setStake(settings_.stake);
    room_.setAiPlayouts(std::max(30, static_cast<int>(kMcPlayouts * settings_.speed)));
    room_.setAnimationSpeed(settings_.speed);
    room_.setHumanCoins(stats_.coins);
    return true;
}

void App::shutdown() {
    saveSettings();
    if (splashTarget_.texture.id != 0) UnloadRenderTexture(splashTarget_);
    if (splashIcon_.id != 0) UnloadTexture(splashIcon_);
    sound::shutdown();
    px::gameplayShutdown();
    card_art::shutdown();
    i18n::shutdown();
    CloseWindow();
}

void App::run() {
    while (!WindowShouldClose() && !quit_) {
        float dt = static_cast<float>(GetFrameTime());
        if (splashActive_) {
            renderSplash(dt);
            continue;
        }
        update(dt);
        draw();
    }
}

void App::update(float dt) {
    if (dailyBonusPending_) {
        dailyBonusPending_ = false;
        showToast(i18n::t("daily_bonus"), 3.5f);
        sound::play("ten_captured");
    }
    transport_.pump();
    room_.update(dt);
    state_.tick(dt);
    sound::update();
    fly_.update(dt);
    if (scene_ != Scene::Home) homeClock_ = -1.0f;  // replay the fan deal-in on return
    int pressed = GetKeyPressed();
    if (pressed == KEY_ESCAPE) {
        resetSettingsModal_ = false;
        resetStatsModal_ = false;
    }
    if (scene_ == Scene::HowTo || scene_ == Scene::Stats) {
        float& sc = scene_ == Scene::HowTo ? howtoScroll_ : statsScroll_;
        float mx = scene_ == Scene::HowTo ? howtoMax_ : statsMax_;
        sc = std::clamp(sc - GetMouseWheelMove() * 64.0f, 0.0f, mx);
        if (pressed == KEY_DOWN || pressed == KEY_PAGE_DOWN) {
            sc = std::clamp(sc + 64.0f, 0.0f, mx);
        } else if (pressed == KEY_UP || pressed == KEY_PAGE_UP) {
            sc = std::clamp(sc - 64.0f, 0.0f, mx);
        }
    }
}

void App::saveSettings() {
    settingsStore_.save(settings_);
}

void App::draw() {
    BeginDrawing();
    ClearBackground(theme::background());
    beginDesignSpace();
    hits_.clear();
    // Gameplay draws the same tabletop itself; every other screen uses it too.
    if (scene_ != Scene::Gameplay) px::drawTableBackground();

    switch (scene_) {
        case Scene::Home: drawHome(); break;
        case Scene::Settings: drawSettings(); break;
        case Scene::Stats: drawStats(); break;
        case Scene::Profile: drawProfile(); break;
        case Scene::HowTo: drawHowTo(); break;
        case Scene::Lobby: drawLobby(); break;
        case Scene::Gameplay: drawGameplay(); break;
        case Scene::MatchOver: drawMatchOver(); break;
    }

    // Toast (Settings/Stats feedback): pill at bottom centre, fading out.
    {
        float now = static_cast<float>(GetTime());
        if (!toastText_.empty() && now < toastUntil_) {
            float fade = std::clamp((toastUntil_ - now) / 0.25f, 0.0f, 1.0f);
            // sits above the footer line (footer text starts at y 676)
            float tw = i18n::widthRaw(toastText_, 16);
            float w = tw + 44.0f, h = 40.0f;
            Rectangle pill{640.0f - w * 0.5f, 624.0f, w, h};
            unsigned char a = static_cast<unsigned char>(fade * 255.0f);
            px::rounded(pill, h * 0.5f, Color{5, 20, 20, static_cast<unsigned char>(235 * fade)});
            px::roundedOutline(pill, h * 0.5f, 1.0f, Color{166, 124, 46, a});
            i18n::drawRaw(toastText_, pill.x + 22.0f, pill.y + 10.0f, 16,
                          Color{243, 232, 207, a});
        }
    }

    Vector2 mouse = uiMouse();
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        std::string id = hits_.hit(mouse);
        if (!id.empty()) {
            onClick(id);
        } else if (resetSettingsModal_ || resetStatsModal_) {
            resetSettingsModal_ = false;  // backdrop click dismisses the sheet
            resetStatsModal_ = false;
        } else if (scene_ == Scene::Gameplay) {
            int card = px::handHitTest(state_.hand.size(), state_.selected, mouse);
            if (card >= 0) {
                std::vector<px::HandSlot> slots = px::handSlots(state_.hand.size(), state_.selected);
                const px::HandSlot& slot = slots[static_cast<size_t>(card)];
                dragOffset_ = Vector2{slot.topLeft.x + 50.0f - mouse.x, slot.topLeft.y + 71.0f - mouse.y};
                dragStart_ = mouse;
                dragIndex_ = card;
                dragActive_ = true;
            }
        }
    }
    if (dragActive_ && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
        float dx = mouse.x - dragStart_.x;
        float dy = mouse.y - dragStart_.y;
        bool moved = dx * dx + dy * dy > 64.0f;
        if (moved && mouse.y < 520.0f) {
            discardCard(dragIndex_);
        } else {
            onCardClick(dragIndex_);
        }
        dragActive_ = false;
        dragIndex_ = -1;
    }
    endDesignSpace();
    EndDrawing();
}

// ----------------------------------------------------------------- splash --

// Presents the brand while rasterising one scene per frame into an offscreen
// target.  Textures and glyphs uploaded here make the first real visit to each
// screen instant (the same trick the 10 Mahra client uses for its px cache).
void App::renderSplash(float dt) {
    splashClock_ += dt;
    ++splashFrames_;
    if (splashTipSeed_ < 0) {
        splashTipSeed_ = static_cast<int>(static_cast<long long>(GetTime() * 1000.0)) % kSplashTipCount;
    }
    if (splashLeaving_) splashLeave_ += dt / kSplashLeaveSeconds;

    // Offscreen target matches the design space: warm the exact layout that
    // will be used once the splash is gone.
    const int sw = GetScreenWidth(), sh = GetScreenHeight();
    if (splashTarget_.texture.id == 0) {
        splashTarget_ = LoadRenderTexture(sw, sh);
    } else if (splashTarget_.texture.width != sw || splashTarget_.texture.height != sh) {
        UnloadRenderTexture(splashTarget_);
        splashTarget_ = LoadRenderTexture(sw, sh);
    }

    // Heavy rasterisation can stall a frame; show the splash for a few frames
    // first, and let the bar flow into a stage before doing its work.
    const bool earlyFrames = splashFrames_ <= kSplashPaintFirstFrames;
    const bool alreadyWarmed = splashLeaving_ || prewarmIndex_ >= kPrewarmCount;
    if (!earlyFrames && !alreadyWarmed &&
        splashShown_ >= (static_cast<float>(prewarmIndex_) + 0.5f) / kPrewarmCount) {
        BeginTextureMode(splashTarget_);
        ClearBackground(theme::background());
        beginDesignSpace();
        px::drawTableBackground();
        hits_.clear();
        switch (kPrewarm[prewarmIndex_].scene) {
            case Scene::Home: drawHome(); break;
            case Scene::Lobby: drawLobby(); break;
            case Scene::Settings: drawSettings(); break;
            case Scene::Stats: drawStats(); break;
            case Scene::HowTo: drawHowTo(); break;
            default: break;
        }
        hits_.clear();
        endDesignSpace();
        EndTextureMode();
        ++prewarmIndex_;
    }

    // Recompute after a possible increment: the last warmed frame must not
    // index one past kPrewarm when choosing its status line.
    const bool warmed = prewarmIndex_ >= kPrewarmCount;
    const bool pending = splashLeaving_ || warmed;
    const float target = pending ? 1.0f : (static_cast<float>(prewarmIndex_) + 0.6f) / kPrewarmCount;
    splashShown_ += (target - splashShown_) * std::min(1.0f, dt * 12.0f);
    if (pending && splashShown_ > 0.995f) splashShown_ = 1.0f;
    const int percent = std::clamp(static_cast<int>(std::lround(splashShown_ * 100.0f)), 0, 100);

    const float fade = splashLeaving_ ? std::clamp(1.0f - splashLeave_, 0.0f, 1.0f) : 1.0f;
    const auto A = [fade](float a) {
        return static_cast<unsigned char>(std::clamp(a * fade, 0.0f, 255.0f));
    };
    const auto centered = [](const char* s, float y, int size, Color c) {
        i18n::drawRaw(s, 640.0f - i18n::widthRaw(s, size) * 0.5f, y, size, c);
    };

    BeginDrawing();
    ClearBackground(theme::background());
    beginDesignSpace();
    px::drawTableBackground();

    // Brand icon: brief scale-in, then a gentle pulse and bob over a gold halo.
    const float iconY = 185.0f;
    if (splashIcon_.id != 0) {
        const float in = std::clamp(splashClock_ / 0.4f, 0.0f, 1.0f);
        const float ease = 1.0f - (1.0f - in) * (1.0f - in);
        const float pulse = 1.0f + 0.02f * std::sin(splashClock_ * 2.2f);
        const float bob = 3.0f * std::sin(splashClock_ * 1.4f);
        const float size = 200.0f * (0.9f + 0.1f * ease) * pulse;
        const float aspect = static_cast<float>(splashIcon_.width) /
                             static_cast<float>(std::max(1, splashIcon_.height));
        DrawCircleGradient(Vector2{640.0f, iconY}, 165.0f,
                           Color{px::gold().r, px::gold().g, px::gold().b, A(55)},
                           Color{px::gold().r, px::gold().g, px::gold().b, 0});
        DrawTexturePro(splashIcon_,
                       Rectangle{0, 0, static_cast<float>(splashIcon_.width),
                                 static_cast<float>(splashIcon_.height)},
                       Rectangle{640.0f - size * aspect * 0.5f, iconY + bob - size * 0.5f,
                                 size * aspect, size},
                       Vector2{0, 0}, 0.0f, Color{255, 255, 255, A(255)});
    }

    centered("DashPatti", 320.0f, 48, Color{px::cream().r, px::cream().g, px::cream().b, A(255)});
    centered("10 Patti  |  C++17 + raylib", 382.0f, 19,
             Color{px::gold().r, px::gold().g, px::gold().b, A(220)});
    DrawRectangle(580, 386, 120, 2, Color{px::gold().r, px::gold().g, px::gold().b, A(110)});

    const char* status = pending ? "Ready!" : kPrewarm[prewarmIndex_].status;
    centered(status, 432.0f, 18,
             Color{px::cream().r, px::cream().g, px::cream().b, A(220)});

    // Progress bar: dim track, gold fill, passing shimmer, percent inside.
    const Rectangle bar{460.0f, 470.0f, 360.0f, 22.0f};
    px::rounded(Rectangle{bar.x - 2, bar.y - 2, bar.width + 4, bar.height + 4}, 13.0f,
                Color{px::gold().r, px::gold().g, px::gold().b, A(55)});
    px::rounded(bar, 11.0f, Color{12, 40, 38, A(255)});
    const float fillW = bar.width * splashShown_;
    if (fillW > bar.height) {
        px::rounded(Rectangle{bar.x, bar.y, fillW, bar.height}, 11.0f,
                    Color{px::gold().r, px::gold().g, px::gold().b, A(235)});
        const float sweep = std::fmod(splashClock_ * 140.0f, fillW + 36.0f) - 36.0f;
        const float x0 = std::max(bar.x + sweep, bar.x + 11.0f);
        const float x1 = std::min(bar.x + sweep + 36.0f, bar.x + fillW - 11.0f);
        if (x1 > x0) {
            const int ix0 = static_cast<int>(x0), ix1 = static_cast<int>(x1);
            const int mid = (ix0 + ix1) / 2;
            const Color clear{255, 236, 170, 0};
            const Color shine{255, 236, 170, A(90)};
            if (mid > ix0) DrawRectangleGradientH(ix0, 473, mid - ix0, 16, clear, shine);
            if (ix1 > mid) DrawRectangleGradientH(mid, 473, ix1 - mid, 16, shine, clear);
        }
    }
    {
        const std::string pct = std::to_string(percent) + "%";
        const float px0 = 640.0f - i18n::widthRaw(pct, 15) * 0.5f;
        i18n::drawRaw(pct, px0, 474.0f, 15, Color{px::ink().r, px::ink().g, px::ink().b, A(240)});
    }

    const int tipIdx = (splashTipSeed_ + static_cast<int>(splashClock_ / kSplashTipSeconds)) %
                       kSplashTipCount;
    const std::string tip = std::string("Tip: ") + kSplashTips[static_cast<size_t>(tipIdx)];
    centered(tip.c_str(), 555.0f, 17,
             Color{px::cream().r, px::cream().g, px::cream().b, A(205)});

    if (splashClock_ > 1.0f) {
        const float breathe = 0.8f + 0.2f * std::sin(splashClock_ * 3.0f);
        centered("Click to skip", 620.0f, 15,
                 Color{px::gold().r, px::gold().g, px::gold().b, A(235 * breathe)});
    }

    i18n::drawRaw("v1.0 - 10 Patti", 32, 686, 13,
                  Color{px::cream().r, px::cream().g, px::cream().b, A(150)});
    i18n::drawRaw("Powered by raylib", 1280 - 32 - i18n::widthRaw("Powered by raylib", 13), 686, 13,
                  Color{px::cream().r, px::cream().g, px::cream().b, A(150)});
    endDesignSpace();
    EndDrawing();

    if (!splashLeaving_) {
        splashSkip_ |= IsMouseButtonPressed(MOUSE_LEFT_BUTTON) || GetKeyPressed() != 0 ||
                       GetTouchPointCount() > 0;
        if (prewarmIndex_ >= kPrewarmCount &&
            (splashClock_ >= kSplashMinSeconds || splashSkip_)) {
            splashLeaving_ = true;
        }
    } else if (splashLeave_ >= 1.0f) {
        splashActive_ = false;
        UnloadRenderTexture(splashTarget_);
        splashTarget_ = RenderTexture2D{};
    }
}

// ------------------------------------------------------------------- home --

// Native port of dashpatti_home.html on the fixed 1280x720 canvas, enlarged
// to fill the space: kicker 13, title 72, fan 70x98 cards at 52px spread,
// PLAY 728x88, row buttons 226x96. Cards use the shipped PNG faces
// (assets/cards), actions keep the native scene wiring (PLAY -> Lobby,
// row -> Settings/Stats/How-to, coin chip -> Profile).
void App::drawHome() {
    const float now = static_cast<float>(GetTime());
    if (!splashActive_ && homeClock_ < 0.0f) homeClock_ = now;
    const float clockStart = homeClock_ >= 0.0f ? homeClock_ : now - 10.0f;

    const Color goldHi = px::goldHi();
    const Color gold = px::gold();
    const Color goldDark = px::goldDark();
    const Color cream = px::cream();
    const Color ink = px::ink();
    const Color pure = px::ok();

    const Vector2 mouse = uiMouse();
    const bool mouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    auto hovered = [&](Rectangle r) { return CheckCollisionPointRec(mouse, r); };

    // ---- drifting suit ghosts behind everything (.suit-bg, 26s alternate) --
    drawSuitGhost("\xe2\x99\xa0", -30.0f, 45.0f, 360.0f, 0.0f);  // spade, top left
    {
        float w = i18n::widthRaw("\xe2\x99\xa5", 360);
        drawSuitGhost("\xe2\x99\xa5", 1280.0f + 30.0f - w, 720.0f - 35.0f - 360.0f, 360.0f, 13.0f);
    }

    // ---- header: just the coin chip, which opens the profile screen ------
    {
        const float chipRight = 1280.0f - 24.0f;
        float chipX = drawCoinChip(stats_.coins, chipRight, 22.0f, 35.0f, 17);
        hits_.add("btn-profile", px::Rect{chipX, 22.0f, chipRight - chipX, 35.0f});
    }

    // ---- vertical rhythm -----------------------------------------------------
    const float kickerTop = 64.0f;
    const float titleTop = 84.0f;
    const float subTop = 184.0f;
    const float taglineTop = 226.0f;
    const float fanBottom = 392.0f;  // bottom edge of the centre cards
    const float playTop = 470.0f;
    const float playW = 520.0f, playH = 78.0f;
    const float rowTop = 566.0f;
    const float rowH = 58.0f;
    const float left = 640.0f - playW * 0.5f;

    // ---- hero: quiet kicker, embossed gold title, Nepali line, tagline -------
    drawCentered(i18n::t("home_kicker"), 640.0f, kickerTop, 15,
                 Color{cream.r, cream.g, cream.b, 165});
    {
        const std::string title = i18n::t("home_title");
        const int size = 84;
        const float track = 7.0f;
        // soft cast shadow, a dark-gold bevel, then the face drawn twice for weight
        drawTrackedCentered(title, 640.0f, titleTop + 7.0f, size, Color{0, 0, 0, 85}, track);
        drawTrackedCentered(title, 640.0f, titleTop + 3.0f, size, goldDark, track);
        drawTrackedCentered(title, 640.0f - 0.7f, titleTop, size, goldHi, track);
        drawTrackedCentered(title, 640.0f + 0.7f, titleTop, size, goldHi, track);
    }
    drawCentered(i18n::t("home_title_ne"), 640.0f, subTop, 28,
                 Color{cream.r, cream.g, cream.b, 215});
    // the highlighted phrase is green, matching the underline on the fan's pure run
    std::string a = i18n::t("home_tagline_a");
    std::string b = i18n::t("home_tagline_b");
    std::string c = i18n::t("home_tagline_c");
    const int ts = 18;
    Color dim{cream.r, cream.g, cream.b, 190};
    float total = i18n::widthRaw(a, ts) + i18n::widthRaw(b, ts) + i18n::widthRaw(c, ts);
    float pen = 640.0f - total * 0.5f;
    i18n::drawRaw(a, pen, taglineTop, ts, dim);
    pen += i18n::widthRaw(a, ts);
    i18n::drawRaw(b, pen, taglineTop, ts, pure);
    pen += i18n::widthRaw(b, ts);
    i18n::drawRaw(c, pen, taglineTop, ts, dim);

    // ---- card fan: a real winning hand, grouped by meld ---------------------
    // 7-8-9-10 of spades (pure run) | three queens | 4-5 of hearts + maal 6.
    {
        struct FanCard {
            int rank;
            int suit;
            int group;  // 0 pure run, 1 set, 2 run completed by maal
            bool maal;
        };
        static const FanCard kFan[10] = {
            {7, S_Spade, 0, false},  {8, S_Spade, 0, false},  {9, S_Spade, 0, false},
            {10, S_Spade, 0, false}, {12, S_Heart, 1, false}, {12, S_Club, 1, false},
            {12, S_Diamond, 1, false}, {4, S_Heart, 2, false}, {5, S_Heart, 2, false},
            {6, S_Spade, 2, true},
        };
        const float cw = 72.0f, ch = 100.0f;
        const float spread = 50.0f, groupGap = 24.0f;
        const float halfSpan = (9.0f * spread + 2.0f * groupGap) * 0.5f;

        // soft grounding shadow on the felt under the whole hand
        for (int k = 0; k < 4; ++k) {
            float g = static_cast<float>(k) * 10.0f;
            DrawEllipse(640, static_cast<int>(fanBottom + 16.0f), halfSpan + 10.0f + g,
                        12.0f + g * 0.6f, Color{0, 0, 0, 14});
        }

        // the pure run is underlined by one continuous arc following the hand
        {
            float t0 = std::clamp((now - clockStart - 0.6f) / 0.5f, 0.0f, 1.0f);
            unsigned char ua = static_cast<unsigned char>(smooth01(t0) * 235.0f);
            float x0 = -halfSpan - 8.0f, x1 = 3.0f * spread - halfSpan + 26.0f;
            Vector2 prev{};
            for (int k = 0; k <= 24; ++k) {
                float x = x0 + (x1 - x0) * static_cast<float>(k) / 24.0f;
                float u = x / halfSpan;
                Vector2 p{640.0f + x, fanBottom + u * u * 26.0f + 19.0f};
                if (k > 0) DrawLineEx(prev, p, 3.5f, Color{pure.r, pure.g, pure.b, ua});
                prev = p;
            }
        }

        for (int i = 0; i < 10; ++i) {
            const FanCard& fc = kFan[i];
            float x = static_cast<float>(i) * spread + static_cast<float>(fc.group) * groupGap -
                      halfSpan;
            float u = x / halfSpan;  // -1 .. 1 across the hand
            float y = u * u * 26.0f;
            float rot = u * 20.0f;

            // deal-in: .6s ease-out, staggered .07s; cards rise 14px into place
            float du = std::clamp((now - clockStart - static_cast<float>(i) * 0.07f) / 0.6f,
                                  0.0f, 1.0f);
            float ease = 1.0f - (1.0f - du) * (1.0f - du) * (1.0f - du);
            float rise = (1.0f - ease) * 14.0f;
            // gentle breathing bob, 5s alternate, staggered
            float bob = 0.0f;
            float lt = now - static_cast<float>(i) * 0.45f;
            if (lt > 0.0f) {
                float b = lt < 5.0f ? lt / 5.0f : 1.0f - (lt - 5.0f) / 5.0f;
                bob = 4.0f * smooth01(b);
            }
            unsigned char fade = static_cast<unsigned char>(ease * 255.0f);

            rlPushMatrix();
            rlTranslatef(640.0f + x, fanBottom + y - bob + rise, 0.0f);  // origin: bottom centre
            rlRotatef(rot, 0.0f, 0.0f, 1.0f);
            Rectangle local{-cw * 0.5f, -ch, cw, ch};
            px::rounded(Rectangle{local.x - 2, local.y + 4, cw + 4, ch + 4}, 9.0f,
                        Color{0, 0, 0, static_cast<unsigned char>(60 * ease)});
            px::rounded(Rectangle{local.x, local.y + 3, cw, ch}, 7.0f,
                        Color{0, 0, 0, static_cast<unsigned char>(100 * ease)});
            if (fc.maal) {
                px::rounded(Rectangle{local.x - 3, local.y - 3, cw + 6, ch + 6}, 9.0f,
                            Color{gold.r, gold.g, gold.b, fade});
            }
            Card card{fc.rank, fc.suit};
            if (!card_art::draw(card, local, Color{255, 255, 255, fade})) {
                px::card(Vector2{0.0f, -ch * 0.5f}, cw, ch, card, 0);
            }
            if (fc.maal) {
                float tw = i18n::widthRaw("MAAL", 12);
                float pillW = tw + 16.0f, pillH = 19.0f;
                float pillX = -pillW * 0.5f, pillY = -ch - 11.0f;
                px::rounded(Rectangle{pillX, pillY, pillW, pillH}, pillH * 0.5f,
                            Color{gold.r, gold.g, gold.b, fade});
                i18n::drawRaw("MAAL", pillX + (pillW - tw) * 0.5f, pillY + 2.5f, 12,
                              Color{ink.r, ink.g, ink.b, fade});
            }
            rlPopMatrix();
        }
    }

    // ---- PLAY: the one loud thing on the screen ------------------------------
    {
        Rectangle play{left, playTop, playW, playH};
        bool hot = hovered(play);
        float press = hot && mouseDown ? 2.0f : 0.0f;
        Rectangle face{play.x, play.y + press, play.width, play.height};
        const float r = 16.0f;
        // drop shadow instead of the banded glow rings
        px::rounded(Rectangle{play.x + 4.0f, play.y + 8.0f, play.width - 8.0f, play.height},
                    r, Color{0, 0, 0, static_cast<unsigned char>(hot ? 110 : 80)});
        Color top = hot ? px::mix(goldHi, WHITE, 0.18f) : goldHi;
        Color mid = hot ? px::mix(gold, goldHi, 0.35f) : gold;
        gradientRounded(face, r, top, mid, goldDark);
        px::roundedOutline(face, r, 1.0f, hot ? WHITE : goldHi);
        DrawRectangleRec(Rectangle{face.x + r, face.y + 1.0f, face.width - 2.0f * r, 1.0f},
                         Color{255, 255, 255, 140});

        const std::string label = i18n::t("home_play");
        drawTrackedCentered(label, 640.4f, face.y + 10.0f, 30, ink, 3.0f);
        drawTrackedCentered(label, 639.6f, face.y + 10.0f, 30, ink, 3.0f);
        drawCentered(i18n::t("home_play_sub"), 640.0f, face.y + 51.0f, 15,
                     Color{ink.r, ink.g, ink.b, 175});
        hits_.add("btn-start", px::Rect{play.x, play.y, play.width, play.height});
    }

    // ---- secondary row: one icon language, all gold, icon beside label ------
    {
        const float gap = 14.0f;
        const float bw = (playW - 2.0f * gap) / 3.0f;

        auto drawIcon = [&](int kind, float x, float cy, Color c) {
            if (kind == 0) {  // gear glyph from DejaVu
                i18n::drawRaw("\xe2\x9a\x99", x, cy - 12.0f, 22, c);
            } else if (kind == 1) {  // three bars on a baseline
                const float heights[3] = {9.0f, 16.0f, 12.0f};
                float base = cy + 8.0f;
                for (int b = 0; b < 3; ++b) {
                    DrawRectangleRec(Rectangle{x + 2.0f + static_cast<float>(b) * 7.0f,
                                               base - heights[b], 4.5f, heights[b]},
                                     c);
                }
                DrawRectangleRec(Rectangle{x, base + 1.5f, 22.0f, 1.5f}, c);
            } else {  // question mark in a ring
                DrawRing(Vector2{x + 11.0f, cy}, 9.0f, 10.6f, 0.0f, 360.0f, 32, c);
                drawCentered("?", x + 11.0f, cy - 8.0f, 14, c);
            }
        };

        auto rowButton = [&](int idx, const char* id, const char* labelKey) {
            Rectangle r{left + static_cast<float>(idx) * (bw + gap), rowTop, bw, rowH};
            bool hot = hovered(r);
            float press = hot && mouseDown ? 1.5f : 0.0f;
            Rectangle face{r.x, r.y + press, r.width, r.height};
            px::rounded(face, 13.0f, hot ? Color{18, 58, 56, 215} : Color{5, 20, 20, 150});
            px::roundedOutline(face, 13.0f, 1.0f,
                               hot ? goldHi : Color{gold.r, gold.g, gold.b, 110});
            Color fg = hot ? goldHi : cream;
            Color ic = hot ? goldHi : gold;

            const std::string label = i18n::t(labelKey);
            const int ls = 17;
            const float iconW = 22.0f, iconGap = 10.0f;
            float total = iconW + iconGap + i18n::widthRaw(label, ls);
            float x0 = r.x + (r.width - total) * 0.5f;
            float cy = face.y + face.height * 0.5f;
            drawIcon(idx, x0, cy, ic);
            i18n::drawRaw(label, x0 + iconW + iconGap, cy - ls * 0.58f, ls, fg);
            hits_.add(id, px::Rect{r.x, r.y, r.width, r.height});
        };
        rowButton(0, "btn-settings", "home_settings");
        rowButton(1, "btn-stats", "home_stats");
        rowButton(2, "btn-howto", "home_howto");
    }

    // ---- footer -------------------------------------------------------------
    {
        Color dim{cream.r, cream.g, cream.b, 130};
        std::string head = "v0.1.0 \xc2\xb7 \xc2\xa9 2026 \xc2\xb7 ";
        std::string tail = i18n::t("home_footer");
        const int fs = 15;
        float total = i18n::widthRaw(head, fs) + i18n::widthRaw(tail, fs);
        float pen = 640.0f - total * 0.5f;
        i18n::drawRaw(head, pen, 678.0f, fs, dim);
        pen += i18n::widthRaw(head, fs);
        i18n::drawRaw(tail, pen, 676.0f, fs, dim);  // atlas Devanagari sits ~2px low
    }
}

// ------------------------------------------------------- shared chrome --

void App::drawScreenHeader(const char* titleKey, bool showChip, bool centerTitle) {
    Color gold = px::gold();
    Color cream = px::cream();
    // Round back button (44px), hover-lit; vertically aligned with the coin chip.
    const Vector2 c{60.0f, 40.0f};
    const float r = 22.0f;
    bool hot = CheckCollisionPointCircle(uiMouse(), c, r + 4.0f);
    DrawCircleV(c, r, hot ? Color{18, 58, 56, 215} : Color{5, 20, 20, 150});
    DrawRing(c, r - 1.0f, r, 0.0f, 360.0f, 48,
             hot ? px::goldHi() : Color{gold.r, gold.g, gold.b, 110});
    drawCentered("\xe2\x86\x90", c.x, c.y - 11.0f, 19, hot ? px::goldHi() : cream);
    hits_.add("btn-back", px::Rect{c.x - r - 4.0f, c.y - r - 4.0f, 2.0f * r + 8.0f, 2.0f * r + 8.0f});
    if (centerTitle) {
        drawTrackedCentered(i18n::t(titleKey), 640.0f, c.y - 17.0f, 28, gold, 1.0f);
    } else {
        drawTrackedLeft(i18n::t(titleKey), 98.0f, c.y - 16.0f, 26, gold, 0.5f);
    }
    if (showChip) {
        const float chipRight = 1280.0f - 24.0f;
        float chipX = drawCoinChip(stats_.coins, chipRight, 22.0f, 35.0f, 17);
        hits_.add("btn-profile", px::Rect{chipX, 22.0f, chipRight - chipX, 35.0f});
    }
}

void App::showToast(const std::string& text, float seconds) {
    toastText_ = text;
    toastUntil_ = static_cast<float>(GetTime()) + seconds;
}

void App::drawConfirmModal(const char* titleKey, const char* bodyKey, const char* okId,
                           const char* cancelId) {
    Color gold = px::gold();
    Color cream = px::cream();
    Color bodyTone{cream.r, cream.g, cream.b, 204};
    const float sheetW = 480.0f, sheetX = (1280.0f - sheetW) * 0.5f;
    float bodyH = drawRich(i18n::t(bodyKey), 0.0f, 0.0f, 420.0f, 17, 25.0f, bodyTone,
                           false, false);
    float sheetH = 30.0f + 34.0f + 8.0f + bodyH + 20.0f + 54.0f + 30.0f;
    float sheetY = (720.0f - sheetH) * 0.5f;
    DrawRectangleRec(Rectangle{0, 0, 1280, 720}, Color{3, 10, 10, 184});
    Rectangle sheet{sheetX, sheetY, sheetW, sheetH};
    gradientRounded(sheet, 20.0f, Color{18, 63, 61, 255}, Color{18, 63, 61, 255},
                    Color{10, 42, 43, 255});
    px::roundedOutline(sheet, 20.0f, 1.0f, px::goldDark());
    i18n::drawRaw(i18n::t(titleKey), sheetX + 30.0f, sheetY + 30.0f, 28, gold);
    drawRich(i18n::t(bodyKey), sheetX + 30.0f, sheetY + 72.0f, 420.0f, 17, 25.0f,
             bodyTone, false, true);
    float by = sheetY + sheetH - 30.0f - 54.0f;
    float bw = (sheetW - 60.0f - 12.0f) * 0.5f;
    Rectangle cancel{sheetX + 30.0f, by, bw, 54.0f};
    px::rounded(cancel, 14.0f, Color{5, 20, 20, 179});
    px::roundedOutline(cancel, 14.0f, 1.0f, Color{gold.r, gold.g, gold.b, 220});
    drawCentered(i18n::t("set_cancel"), cancel.x + bw * 0.5f, by + 17.0f, 17, cream);
    hits_.add(cancelId, px::Rect{cancel.x, cancel.y, cancel.width, cancel.height});
    Rectangle ok{sheetX + 30.0f + bw + 12.0f, by, bw, 54.0f};
    px::rounded(ok, 14.0f, Color{60, 18, 14, 115});
    px::roundedOutline(ok, 14.0f, 1.0f, Color{201, 106, 90, 255});
    drawCentered(i18n::t("set_reset_ok"), ok.x + bw * 0.5f, by + 17.0f, 17,
                 Color{241, 185, 171, 255});
    hits_.add(okId, px::Rect{ok.x, ok.y, ok.width, ok.height});
}

// --------------------------------------------------------------- settings --

// Settings on the 1280x720 canvas: three grouped panels (language | game:
// stake + speed | sound: music + effects) with hairline dividers instead of
// five separate cards; segmented controls share one track; quiet reset link.
void App::drawSettings() {
    drawSuitGhost("\xe2\x99\xa6", -26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 0.0f);
    drawScreenHeader("settings_title", false, true);  // centred title, no coin chip

    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const Color ink = px::ink();
    const Color dimCream{cream.r, cream.g, cream.b, 150};
    const Vector2 mouse = uiMouse();
    const bool modal = resetSettingsModal_;
    auto hot = [&](Rectangle r) { return !modal && CheckCollisionPointRec(mouse, r); };

    drawCentered(i18n::t("set_note"), 640.0f, 78.0f, 15, Color{cream.r, cream.g, cream.b, 130});

    const float panelX = 320.0f, panelW = 640.0f;
    const float padX = 26.0f;
    const float ctrlRight = panelX + panelW - padX;

    auto panel = [&](float y, float h) {
        Rectangle r{panelX, y, panelW, h};
        px::rounded(Rectangle{r.x + 2.0f, r.y + 5.0f, r.width - 4.0f, r.height}, 16.0f,
                    Color{0, 0, 0, 55});
        px::rounded(r, 16.0f, Color{5, 22, 22, 165});
        px::roundedOutline(r, 16.0f, 1.0f, Color{gold.r, gold.g, gold.b, 70});
    };
    auto divider = [&](float y) {
        DrawRectangleRec(Rectangle{panelX + padX, y, panelW - 2.0f * padX, 1.0f},
                         Color{gold.r, gold.g, gold.b, 38});
    };
    // title + hint, vertically centred in a row of height h
    auto rowLabels = [&](float y, float h, const char* titleKey, const char* subKey) {
        float top = y + h * 0.5f - 21.0f;
        i18n::drawRaw(i18n::t(titleKey), panelX + padX, top, 18, cream);
        i18n::drawRaw(i18n::t(subKey), panelX + padX, top + 26.0f, 14, dimCream);
    };
    // atlas-drawn Devanagari rides ~2px high inside pills
    auto nudge = [](const std::string& t) { return hasNonAscii(t) ? 2.0f : 0.0f; };
    // one track holding all options; the selected one is a solid gold pill
    auto segmented = [&](float y, float h, int n, const std::string* labels, const bool* sel,
                         const char* const* ids) {
        const float ch = 42.0f, pad = 4.0f, ls = 16.0f;
        float widths[4];
        float total = pad * 2.0f;
        for (int i = 0; i < n; ++i) {
            widths[i] = i18n::widthRaw(labels[i], static_cast<int>(ls)) + 34.0f;
            total += widths[i];
        }
        float x = ctrlRight - total;
        float cy = y + (h - ch) * 0.5f;
        Rectangle track{x, cy, total, ch};
        px::rounded(track, ch * 0.5f, Color{0, 0, 0, 70});
        px::roundedOutline(track, ch * 0.5f, 1.0f, Color{gold.r, gold.g, gold.b, 80});
        float pen = x + pad;
        for (int i = 0; i < n; ++i) {
            Rectangle seg{pen, cy + pad, widths[i], ch - 2.0f * pad};
            bool h2 = hot(seg);
            if (sel[i]) {
                gradientRounded(seg, seg.height * 0.5f, goldHi, gold, gold);
                drawCentered(labels[i], seg.x + seg.width * 0.5f, seg.y + 7.5f + nudge(labels[i]),
                             static_cast<int>(ls), ink);
            } else {
                if (h2) px::rounded(seg, seg.height * 0.5f, Color{243, 232, 207, 22});
                drawCentered(labels[i], seg.x + seg.width * 0.5f, seg.y + 7.5f + nudge(labels[i]),
                             static_cast<int>(ls), h2 ? goldHi : cream);
            }
            hits_.add(ids[i], px::Rect{seg.x, seg.y, seg.width, seg.height});
            pen += widths[i];
        }
    };
    auto toggle = [&](float y, float h, bool on, const char* id) {
        const float tw = 54.0f, th = 30.0f;
        float tx = ctrlRight - tw, ty = y + (h - th) * 0.5f;
        Rectangle r{tx, ty, tw, th};
        bool h2 = hot(Rectangle{tx - 6.0f, ty - 6.0f, tw + 12.0f, th + 12.0f});
        if (on) {
            gradientRounded(r, th * 0.5f, goldHi, gold, px::goldDark());
        } else {
            px::rounded(r, th * 0.5f, Color{0, 0, 0, 80});
        }
        px::roundedOutline(r, th * 0.5f, 1.0f,
                           h2 ? goldHi
                              : (on ? Color{gold.r, gold.g, gold.b, 255}
                                    : Color{cream.r, cream.g, cream.b, 70}));
        float kr = 11.0f;
        float kx = on ? tx + tw - 4.0f - kr : tx + 4.0f + kr;
        DrawCircleV(Vector2{kx, ty + th * 0.5f + 1.0f}, kr, Color{0, 0, 0, 60});
        DrawCircleV(Vector2{kx, ty + th * 0.5f}, kr, on ? ink : Color{cream.r, cream.g, cream.b, 200});
        hits_.add(id, px::Rect{tx - 6.0f, ty - 6.0f, tw + 12.0f, th + 12.0f});
    };

    const float rowH = 68.0f;
    const float groupGap = 16.0f;
    float y = 122.0f;

    // ---- group 1: language ---------------------------------------------------
    panel(y, rowH);
    rowLabels(y, rowH, "set_lang_label", "set_lang_sub");
    {
        const std::string labels[2] = {
            "EN", "\xe0\xa4\xa8\xe0\xa5\x87\xe0\xa4\xaa\xe0\xa4\xbe\xe0\xa4\xb2\xe0\xa5\x80"};
        const bool sel[2] = {i18n::lang() == i18n::Lang::En, i18n::lang() == i18n::Lang::Ne};
        const char* ids[2] = {"btn-language-en", "btn-language-ne"};
        segmented(y, rowH, 2, labels, sel, ids);
    }
    y += rowH + groupGap;

    // ---- group 2: game (stake + speed + AI level) --------------------------------------
    const float stakeH = 88.0f;
    panel(y, stakeH + 2.0f * rowH);
    rowLabels(y, stakeH, "stake", "set_stake_sub");
    {
        // stake slider: 100..1000 step 50, saved on release
        const float boxW = 270.0f, boxX = ctrlRight - boxW;
        std::string val = coinText(settings_.stake) + " \xe2\x82\xa8";
        float vw = i18n::widthRaw(val, 20);
        i18n::drawRaw(val, ctrlRight - vw, y + 16.0f, 20, goldHi);
        float trackY = y + 54.0f;
        Vector2 m = mouse;
        bool inside = !modal && m.x >= boxX - 8.0f && m.x <= boxX + boxW + 8.0f &&
                      m.y >= trackY - 14.0f && m.y <= trackY + 18.0f;
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && inside) stakeDrag_ = true;
        if (stakeDrag_) {
            float p = std::clamp((m.x - boxX) / boxW, 0.0f, 1.0f);
            int v = 100 + static_cast<int>(std::lround(p * 900.0f / 50.0f)) * 50;
            v = std::max(kStakeMin, std::min(kStakeMax, v));
            if (v != settings_.stake) {
                settings_.stake = v;
                room_.setStake(v);
            }
            if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                stakeDrag_ = false;
                saveSettings();
                showToast(i18n::t("set_saved"));
            }
        }
        float prop = static_cast<float>(settings_.stake - 100) / 900.0f;
        // track, with a tick every 100
        px::rounded(Rectangle{boxX, trackY, boxW, 6.0f}, 3.0f, Color{243, 232, 207, 34});
        for (int k = 0; k <= 9; ++k) {
            float tx = boxX + boxW * static_cast<float>(k) / 9.0f;
            DrawRectangleRec(Rectangle{tx - 0.5f, trackY + 11.0f, 1.0f, 4.0f},
                             Color{cream.r, cream.g, cream.b, 60});
        }
        if (prop > 0.0f) px::rounded(Rectangle{boxX, trackY, boxW * prop, 6.0f}, 3.0f, gold);
        float thumbX = boxX + boxW * prop;
        bool thumbHot = inside || stakeDrag_;
        float tr = thumbHot ? 12.5f : 11.0f;
        Vector2 tc{thumbX, trackY + 3.0f};
        DrawCircleV(Vector2{tc.x, tc.y + 2.0f}, tr, Color{0, 0, 0, 80});
        DrawCircleV(tc, tr, goldHi);
        DrawCircleV(tc, 4.0f, px::goldDark());
        // range ends
        Color endTone{cream.r, cream.g, cream.b, 110};
        i18n::drawRaw("100", boxX, trackY + 17.0f, 12, endTone);
        float ew = i18n::widthRaw("1,000", 12);
        i18n::drawRaw("1,000", boxX + boxW - ew, trackY + 17.0f, 12, endTone);
    }
    divider(y + stakeH);
    {
        float ry = y + stakeH;
        rowLabels(ry, rowH, "set_speed_label", "set_speed_sub");
        const std::string labels[3] = {i18n::t("set_slow"), i18n::t("set_normal"),
                                       i18n::t("set_fast")};
        const bool sel[3] = {settings_.speed < 0.75f,
                             settings_.speed >= 0.75f && settings_.speed <= 1.25f,
                             settings_.speed > 1.25f};
        const char* ids[3] = {"btn-speed-slow", "btn-speed-normal", "btn-speed-fast"};
        segmented(ry, rowH, 3, labels, sel, ids);
    }
    divider(y + stakeH + rowH);
    {
        // AI difficulty for every computer seat (moved here from the lobby)
        float ry = y + stakeH + rowH;
        i18n::drawRaw(i18n::t("lobby_ai"), panelX + padX, ry + rowH * 0.5f - 11.0f, 18, cream);
        const std::string labels[2] = {i18n::t("ai_default"), i18n::t("ai_montecarlo")};
        const bool sel[2] = {settings_.aiLevel != 1, settings_.aiLevel == 1};
        const char* ids[2] = {"btn-ailevel-0", "btn-ailevel-1"};
        segmented(ry, rowH, 2, labels, sel, ids);
    }
    y += stakeH + 2.0f * rowH + groupGap;

    // ---- group 3: sound -------------------------------------------------------
    panel(y, rowH * 2.0f);
    rowLabels(y, rowH, "music", "set_music_sub");
    toggle(y, rowH, settings_.music, "btn-music");
    divider(y + rowH);
    rowLabels(y + rowH, rowH, "sfx", "set_sfx_sub");
    toggle(y + rowH, rowH, settings_.sfx, "btn-sfx");
    y += rowH * 2.0f + 20.0f;

    // ---- reset: quiet, destructive-coloured link-button ------------------------
    {
        const std::string label = i18n::t("set_reset");
        float w = i18n::widthRaw(label, 16) + 44.0f, h = 40.0f;
        Rectangle r{640.0f - w * 0.5f, y, w, h};
        bool h2 = hot(r);
        Color warn{224, 138, 122, 255};
        if (h2) px::rounded(r, h * 0.5f, Color{122, 31, 46, 90});
        px::roundedOutline(r, h * 0.5f, 1.0f,
                           Color{warn.r, warn.g, warn.b, static_cast<unsigned char>(h2 ? 230 : 90)});
        drawResetLabel(label, 640.0f, y + 11.0f, 16, h2 ? Color{241, 185, 171, 255} : warn);
        hits_.add("btn-setreset-open", px::Rect{r.x, r.y, r.width, r.height});
    }

    if (resetSettingsModal_) {
        drawConfirmModal("set_cr_title", "set_cr_body", "btn-setreset-ok",
                         "btn-setreset-cancel");
    }
}

// ------------------------------------------------------------------ stats --

// Stats on the 1280x720 canvas, matching Settings: centred title, no chip or
// footer. Lifetime numbers sit in two panels (results | coins) split by
// hairlines instead of eight boxes; the history table uses sentence-case
// headers, a result dot and right-aligned coins; quiet reset link-button.
void App::drawStats() {
    drawSuitGhost("\xe2\x99\xa3", 1280.0f + 26.0f - i18n::widthRaw("\xe2\x99\xa3", 300),
                  72.0f, 300.0f, 9.0f);
    drawScreenHeader("stats_title", false, true);  // centred title, no coin chip

    const Color goldHi = px::goldHi();
    const Color gold = px::gold();
    const Color cream = px::cream();
    const Color good = px::ok();
    const Color bad{224, 138, 122, 255};
    const Color dimCream{cream.r, cream.g, cream.b, 150};
    const bool modal = resetStatsModal_;
    drawCentered(i18n::t("st_note"), 640.0f, 78.0f, 15, Color{cream.r, cream.g, cream.b, 130});

    // ---- lifetime values (matchWins/bestWins are persisted counters) -------
    int matchWins = stats_.matchWins;
    int best = stats_.matches > 0 ? stats_.bestWins : -1;
    int totalRounds = stats_.matches * 4;
    int rate = totalRounds > 0 ? (stats_.wins * 100 + totalRounds / 2) / totalRounds : 0;
    int net = stats_.coinsWon - stats_.coinsLost;
    struct Tile {
        const char* label;
        std::string value;
        int tone;  // 0 gold-hi, 1 positive, 2 negative
    };
    std::string bestText = best >= 0 ? numberText(best) + "\xe2\x80\x93" +
                                        numberText(4 - best)
                                     : "\xe2\x80\x93";
    Tile tiles[8] = {
        {"st_matches", coinText(stats_.matches), 0},
        {"st_match_wins", coinText(matchWins), 0},
        {"st_rounds_won", coinText(stats_.wins), 0},
        {"st_rate", stats_.matches > 0 ? numberText(rate) + "%" : std::string("\xe2\x80\x93"), 0},
        // zero stays neutral so an empty wallet doesn't read as a loss
        {"st_coins_won", stats_.coinsWon > 0 ? signedCoins(stats_.coinsWon) : "0",
         stats_.coinsWon > 0 ? 1 : 0},
        {"st_coins_lost", stats_.coinsLost > 0 ? signedCoins(-stats_.coinsLost) : "0",
         stats_.coinsLost > 0 ? 2 : 0},
        {"st_net", net != 0 ? signedCoins(net) : "0", net > 0 ? 1 : net < 0 ? 2 : 0},
        {"st_best", bestText, 0},
    };

    // ---- recent-match rows (newest first) -----------------------------------
    struct RowData {
        std::string cells[6];
        int kind = 0;  // 0 draw, 1 won, 2 lost
    };
    std::vector<RowData> rows;
    for (int idx = static_cast<int>(stats_.history.size()) - 1; idx >= 0; --idx) {
        const MatchRecord& r = stats_.history[static_cast<size_t>(idx)];
        RowData rd;
        int matchNo = stats_.matches - static_cast<int>(stats_.history.size()) + idx + 1;
        rd.cells[0] = "#" + numberText(std::max(1, matchNo));
        rd.cells[1] = r.seats > 0 ? coinText(r.seats) + " " + i18n::t("st_players")
                                  : std::string("\xe2\x80\x93");
        if (!r.tally.empty()) {
            for (size_t s = 0; s < r.tally.size(); ++s) {
                if (s > 0) rd.cells[2] += "\xe2\x80\x93";
                rd.cells[2] += numberText(r.tally[s]);
            }
        } else {
            rd.cells[2] = "\xe2\x80\x93";
        }
        rd.cells[3] = numberText(r.roundWins) + " / 4";
        if (r.result == "win") {
            rd.kind = 1;
            rd.cells[4] = i18n::t("st_res_won");
        } else if (r.result == "lose") {
            rd.kind = 2;
            rd.cells[4] = i18n::t("st_res_lost");
        } else {
            rd.cells[4] = i18n::t("st_res_draw");
        }
        rd.cells[5] = r.tally.empty() ? std::string("\xe2\x80\x93")
                                      : signedCoins(r.coinsDelta) + " \xe2\x82\xa8";
        rows.push_back(rd);
    }

    // ---- layout --------------------------------------------------------------
    const Rectangle view{240.0f, 108.0f, 800.0f, 592.0f};
    const float boxX = view.x + 4.0f, boxW = view.width - 8.0f;  // inside the scissor
    const float statH = 90.0f, statGap = 12.0f;
    const float gridH = statH * 2.0f + statGap;
    const float headY = gridH + 24.0f;      // "Recent matches"
    const float tableTop = headY + 32.0f;
    const float headerRowH = 40.0f, rowH = 46.0f;
    const float cellPad = 20.0f;
    const char* headerKeys[6] = {"st_h_match", "st_h_table", "st_h_tally",
                                 "st_h_myrounds", "st_h_result", "st_h_coins"};
    const float dotW = 14.0f;  // result column: dot + gap before the word
    float colW[6] = {0, 0, 0, 0, 0, 0};
    for (int c = 0; c < 6; ++c) {
        float w = i18n::widthRaw(i18n::t(headerKeys[c]), 14);
        for (const RowData& rd : rows) {
            float cw = c == 2 ? trackedWidth(rd.cells[c], 17, 1.4f)
                              : i18n::widthRaw(rd.cells[c], 17);
            if (c == 4) cw += dotW;
            w = std::max(w, cw);
        }
        colW[c] = w + 26.0f;
    }
    {
        float total = 0.0f;
        for (float w : colW) total += w;
        float extra = std::max(0.0f, boxW - 2.0f * cellPad + 26.0f - total);
        for (float& w : colW) w += extra / 6.0f;
    }
    const float emptyH = 176.0f;
    float tableH = rows.empty() ? emptyH : headerRowH + rowH * static_cast<float>(rows.size());
    float resetY = tableTop + tableH + 24.0f;
    float contentH = resetY + 40.0f + 6.0f;
    statsMax_ = std::max(0.0f, contentH - view.height);
    statsScroll_ = std::clamp(statsScroll_, 0.0f, statsMax_);
    dragScrollbar(view, statsScroll_, contentH);

    auto panel = [&](Rectangle r) {
        px::rounded(Rectangle{r.x + 2.0f, r.y + 5.0f, r.width - 4.0f, r.height}, 16.0f,
                    Color{0, 0, 0, 55});
        px::rounded(r, 16.0f, Color{5, 22, 22, 165});
        px::roundedOutline(r, 16.0f, 1.0f, Color{gold.r, gold.g, gold.b, 70});
    };
    auto toneColor = [&](int tone) { return tone == 1 ? good : tone == 2 ? bad : goldHi; };

    beginScissorDesign(view);
    auto atY = [&](float contentY) { return view.y + contentY - statsScroll_; };

    // ---- two stat panels: results row, coins row -----------------------------
    for (int p = 0; p < 2; ++p) {
        float py = atY(static_cast<float>(p) * (statH + statGap));
        panel(Rectangle{boxX, py, boxW, statH});
        float cellW = boxW / 4.0f;
        for (int k = 0; k < 4; ++k) {
            const Tile& t = tiles[p * 4 + k];
            float cx = boxX + cellW * (static_cast<float>(k) + 0.5f);
            if (k > 0) {
                DrawRectangleRec(Rectangle{boxX + cellW * static_cast<float>(k), py + 20.0f,
                                           1.0f, statH - 40.0f},
                                 Color{gold.r, gold.g, gold.b, 45});
            }
            drawCentered(t.value, cx, py + 15.0f, 30, toneColor(t.tone));
            drawCentered(i18n::t(t.label), cx, py + 56.0f, 14, dimCream);
        }
    }

    // ---- recent matches --------------------------------------------------------
    i18n::drawRaw(i18n::t("st_recent"), boxX + 4.0f, atY(headY), 20, gold);
    float tableY = atY(tableTop);
    Rectangle tableBox{boxX, tableY, boxW, tableH};
    panel(tableBox);
    if (rows.empty()) {
        // empty state: say what will appear here, and offer the way to get it
        drawCentered(i18n::t("st_empty_title"), 640.0f, tableY + 30.0f, 20, cream);
        drawCentered(i18n::t("st_empty_body"), 640.0f, tableY + 62.0f, 15, dimCream);
        const std::string label = i18n::t("home_start");
        float bw = i18n::widthRaw(label, 17) + 56.0f, bh = 44.0f;
        Rectangle b{640.0f - bw * 0.5f, tableY + 104.0f, bw, bh};
        Vector2 m = uiMouse();
        bool hot = !modal && CheckCollisionPointRec(m, b) && CheckCollisionPointRec(m, view);
        px::rounded(Rectangle{b.x + 2.0f, b.y + 5.0f, b.width - 4.0f, b.height}, bh * 0.5f,
                    Color{0, 0, 0, 70});
        gradientRounded(b, bh * 0.5f, hot ? px::mix(goldHi, WHITE, 0.18f) : goldHi,
                        hot ? px::mix(gold, goldHi, 0.35f) : gold, px::goldDark());
        px::roundedOutline(b, bh * 0.5f, 1.0f, hot ? WHITE : goldHi);
        drawCentered(label, 640.0f, b.y + 12.0f + (hasNonAscii(label) ? 1.0f : 0.0f), 17,
                     px::ink());
        hits_.add("btn-start", px::Rect{b.x, b.y, b.width, b.height});
    } else {
        auto colX = [&](int c) {
            float x = boxX + cellPad;
            for (int k = 0; k < c; ++k) x += colW[k];
            return x;
        };
        const float coinsRight = boxX + boxW - cellPad;
        for (int c = 0; c < 6; ++c) {
            const std::string h = i18n::t(headerKeys[c]);
            float hx = c == 5 ? coinsRight - i18n::widthRaw(h, 14) : colX(c);
            i18n::drawRaw(h, hx, tableY + 12.0f, 14, dimCream);
        }
        DrawRectangleRec(Rectangle{boxX + cellPad, tableY + headerRowH,
                                   boxW - 2.0f * cellPad, 1.0f},
                         Color{gold.r, gold.g, gold.b, 70});
        size_t rowCount = rows.size();
        for (size_t i = 0; i < rowCount; ++i) {
            float ry = tableY + headerRowH + static_cast<float>(i) * rowH;
            if (i + 1 < rowCount) {
                DrawRectangleRec(Rectangle{boxX + cellPad, ry + rowH,
                                           boxW - 2.0f * cellPad, 1.0f},
                                 Color{gold.r, gold.g, gold.b, 28});
            }
            float ty = ry + 13.0f;
            const RowData& rd = rows[i];
            Color resColor = rd.kind == 1 ? good
                           : rd.kind == 2 ? bad
                                          : Color{cream.r, cream.g, cream.b, 170};
            i18n::drawRaw(rd.cells[0], colX(0), ty, 17, Color{cream.r, cream.g, cream.b, 170});
            i18n::drawRaw(rd.cells[1], colX(1), ty, 17, cream);
            drawTrackedLeft(rd.cells[2], colX(2), ty, 17, cream, 1.4f);
            i18n::drawRaw(rd.cells[3], colX(3), ty, 17, cream);
            DrawCircleV(Vector2{colX(4) + 4.0f, ry + rowH * 0.5f}, 4.0f, resColor);
            // atlas Devanagari height varies by word (matras); 1px splits the difference
            float resNudge = hasNonAscii(rd.cells[4]) ? 1.0f : 0.0f;
            i18n::drawRaw(rd.cells[4], colX(4) + dotW, ty + resNudge, 17, resColor);
            float cw = i18n::widthRaw(rd.cells[5], 17);
            i18n::drawRaw(rd.cells[5], coinsRight - cw, ty, 17, resColor);
        }
    }

    // ---- reset stats & wallet: quiet warn link-button --------------------------
    {
        const std::string label = i18n::t("st_reset");
        float w = i18n::widthRaw(label, 16) + 44.0f, h = 40.0f;
        Rectangle r{640.0f - w * 0.5f, atY(resetY), w, h};
        Vector2 m = uiMouse();
        bool hot = !modal && CheckCollisionPointRec(m, r) && CheckCollisionPointRec(m, view);
        Color warn = bad;
        if (hot) px::rounded(r, h * 0.5f, Color{122, 31, 46, 90});
        px::roundedOutline(r, h * 0.5f, 1.0f,
                           Color{warn.r, warn.g, warn.b, static_cast<unsigned char>(hot ? 230 : 90)});
        drawResetLabel(label, 640.0f, r.y + 11.0f, 16,
                       hot ? Color{241, 185, 171, 255} : warn);
        hits_.add("btn-stats-reset", px::Rect{r.x, r.y, r.width, r.height});
    }
    EndScissorMode();
    drawScrollbar(view, statsScroll_, contentH);

    if (resetStatsModal_) {
        drawConfirmModal("st_cr_title", "st_cr_body", "btn-streset-ok",
                         "btn-streset-cancel");
    }
}

// ---------------------------------------------------------------- profile --

// Player identity and the coin wallet, opened from the coin chip: the balance
// up front, the lifetime coin summary below and shortcuts into Settings/Stats.
void App::drawProfile() {
    drawSuitGhost("\xe2\x99\xa0", -26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 5.0f);
    drawScreenHeader("home_brand", false, true);  // centred like Settings/Stats

    Color goldHi = px::goldHi();
    Color gold = px::gold();
    Color cream = px::cream();
    Color dim{cream.r, cream.g, cream.b, 215};  // secondary text, readable on the felt
    Color panelFill{4, 18, 19, 195};
    Color panelEdge{gold.r, gold.g, gold.b, 130};

    // ---- avatar + tagline (the brand name is already the header title) -----------
    const Vector2 avatar{640.0f, 118.0f};
    DrawCircleV(avatar, 44.0f, Color{5, 20, 20, 190});
    DrawCircleLines(static_cast<int>(avatar.x), static_cast<int>(avatar.y), 44.0f,
                    Color{gold.r, gold.g, gold.b, 170});
    drawCentered("\xe2\x99\xa0", avatar.x, avatar.y - 26.0f, 46, goldHi);
    drawCentered(i18n::t("home_kicker"), 640.0f, 176.0f, 17, Color{gold.r, gold.g, gold.b, 235});

    // ---- wallet ------------------------------------------------------------
    int totalRounds = stats_.matches * 4;
    int rate = totalRounds > 0 ? (stats_.wins * 100 + totalRounds / 2) / totalRounds : 0;
    int net = stats_.coinsWon - stats_.coinsLost;

    Rectangle wallet{310.0f, 214.0f, 660.0f, 124.0f};
    px::rounded(wallet, 18.0f, panelFill);
    px::roundedOutline(wallet, 18.0f, 1.5f, panelEdge);
    i18n::drawRaw(i18n::t("stats_wallet"), wallet.x + 28.0f, wallet.y + 14.0f, 18, dim);
    const Vector2 coin{wallet.x + 60.0f, wallet.y + 78.0f};
    DrawCircleGradient(coin, 22.0f, goldHi, px::goldDark());
    drawCentered("\xe2\x82\xa8", coin.x, coin.y - 10.0f, 20, px::wood());
    i18n::drawRaw(coinText(stats_.coins), coin.x + 34.0f, wallet.y + 50.0f, 48, goldHi);
    {
        std::string val = signedCoins(net) + " \xe2\x82\xa8";
        float right = wallet.x + wallet.width - 28.0f;
        i18n::drawRaw(i18n::t("st_net"),
                      right - i18n::widthRaw(i18n::t("st_net"), 17),
                      wallet.y + 46.0f, 17, dim);
        Color vc = net >= 0 ? px::ok() : Color{238, 156, 140, 255};
        i18n::drawRaw(val, right - i18n::widthRaw(val, 24), wallet.y + 72.0f, 24, vc);
    }

    // ---- lifetime tiles ----------------------------------------------------
    int best = stats_.matches > 0 ? stats_.bestWins : -1;
    std::string bestText = best >= 0
                               ? numberText(best) + "\xe2\x80\x93" + numberText(4 - best)
                               : "\xe2\x80\x93";
    struct Tile {
        const char* label;
        std::string value;
        int tone;  // 0 gold-hi, 1 positive, 2 negative
    };
    Tile tiles[8] = {
        // zero stays neutral so an empty wallet doesn't read as a loss
        {"st_coins_won", signedCoins(stats_.coinsWon), stats_.coinsWon > 0 ? 1 : 0},
        {"st_coins_lost", signedCoins(-stats_.coinsLost), stats_.coinsLost > 0 ? 2 : 0},
        {"st_net", signedCoins(net), net > 0 ? 1 : net < 0 ? 2 : 0},
        {"st_matches", coinText(stats_.matches), 0},
        {"st_match_wins", coinText(stats_.matchWins), 0},
        {"st_rounds_won", coinText(stats_.wins), 0},
        {"st_rate", numberText(rate) + "%", 0},
        {"st_best", bestText, 0},
    };
    const float tileW = 188.0f, tileH = 88.0f, tileGap = 16.0f;
    for (int i = 0; i < 8; ++i) {
        const int col = i % 4, row = i / 4;  // 4 tiles per row
        float tx = 240.0f + static_cast<float>(col) * (tileW + tileGap);
        float ty = 356.0f + static_cast<float>(row) * (tileH + 14.0f);
        Rectangle tile{tx, ty, tileW, tileH};
        px::rounded(tile, 14.0f, panelFill);
        px::roundedOutline(tile, 14.0f, 1.0f, Color{gold.r, gold.g, gold.b, 105});
        Color vc = tiles[i].tone == 1 ? px::ok()
                                       : tiles[i].tone == 2 ? Color{238, 156, 140, 255}
                                                            : goldHi;
        drawCentered(tiles[i].value, tx + tileW * 0.5f, ty + 11.0f, 31, vc);
        drawCentered(i18n::t(tiles[i].label), tx + tileW * 0.5f, ty + 55.0f, 17, dim);
    }

    // ---- shortcuts ---------------------------------------------------------
    const Vector2 mouse = uiMouse();
    auto navButton = [&](Rectangle r, const char* id, const char* labelKey, bool chartIcon) {
        bool hot = CheckCollisionPointRec(mouse, r);
        px::rounded(r, 14.0f, hot ? Color{18, 58, 56, 225} : panelFill);
        px::roundedOutline(r, 14.0f, 1.5f, hot ? goldHi : Color{gold.r, gold.g, gold.b, 230});
        float cx = r.x + r.width * 0.5f;
        if (!chartIcon) {
            drawCentered("\xe2\x9a\x99", cx, r.y + 8.0f, 24, cream);
        } else {
            float base = r.y + 8.0f + 24.0f;
            const float heights[3] = {11.0f, 19.0f, 15.0f};
            const Color bars[3] = {gold, px::ok(), cream};
            for (int b = 0; b < 3; ++b) {
                DrawRectangleRec(Rectangle{cx - 12.0f + static_cast<float>(b) * 9.0f,
                                           base - heights[b], 5.0f, heights[b]},
                                 bars[b]);
            }
            DrawRectangleRec(Rectangle{cx - 14.0f, base + 1.0f, 28.0f, 1.0f},
                             Color{cream.r, cream.g, cream.b, 140});
        }
        drawCentered(i18n::t(labelKey), cx, r.y + 40.0f, 20, hot ? goldHi : cream);
        hits_.add(id, px::Rect{r.x, r.y, r.width, r.height});
    };
    navButton(Rectangle{320.0f, 574.0f, 310.0f, 68.0f}, "btn-settings", "home_settings", false);
    navButton(Rectangle{650.0f, 574.0f, 310.0f, 68.0f}, "btn-stats", "home_stats", true);
}

// ----------------------------------------------------------------- how to --

void App::drawHowTo() {
    drawSuitGhost("\xe2\x99\xa5", -26.0f, 43.0f, 300.0f, 0.0f);
    {
        float w = i18n::widthRaw("\xe2\x99\xa0", 300);
        drawSuitGhost("\xe2\x99\xa0", 1280.0f + 26.0f - w, 720.0f - 29.0f - 300.0f, 300.0f, 14.0f);
    }
    drawScreenHeader("howto_title", false, true);   // centred, like Settings/Stats

    Color gold = px::gold();
    Color cream = px::cream();
    Color paraTone = cream;  // full-opacity cream: body copy reads clearly on the felt

    // 816 wide, still centred: leaves a gutter right of the cards for the scrollbar
    const Rectangle view{232.0f, 76.0f, 816.0f, 596.0f};
    const float cardX = 244.0f, cardW = 792.0f, inX = 264.0f, inW = 752.0f;

    // Example groups (mini cards; kind 1 = maal gold, 2 = dimmed faltu, 3 = pure ring)
    std::vector<ExGroup> ex1 = {
        {{MiniCard{5, S_Diamond, 0}, MiniCard{6, S_Heart, 1}, MiniCard{6, S_Spade, 1},
          MiniCard{6, S_Diamond, 1}, MiniCard{6, S_Club, 1}},
         "howto_r1_tag"},
    };
    std::vector<ExGroup> ex3 = {
        {{MiniCard{9, S_Spade, 0}, MiniCard{10, S_Spade, 0}, MiniCard{6, S_Heart, 1}},
         "howto_r3_t1"},
        {{MiniCard{7, S_Spade, 0}, MiniCard{7, S_Heart, 0}, MiniCard{7, S_Diamond, 0}},
         "howto_r3_t2"},
        {{MiniCard{8, S_Spade, 0}, MiniCard{8, S_Heart, 0}, MiniCard{8, S_Diamond, 0},
          MiniCard{6, S_Diamond, 1}},
         "howto_r3_t3"},
        {{MiniCard{3, S_Heart, 0}, MiniCard{4, S_Heart, 0}, MiniCard{5, S_Heart, 0},
          MiniCard{6, S_Heart, 0}},
         "howto_r3_t4"},
    };
    std::vector<ExGroup> ex4 = {
        {{MiniCard{1, S_Heart, 3}, MiniCard{2, S_Heart, 3}, MiniCard{3, S_Heart, 3}},
         "howto_r4_t1"},
        {{MiniCard{8, S_Spade, 0}, MiniCard{8, S_Heart, 0}, MiniCard{8, S_Diamond, 0},
          MiniCard{6, S_Diamond, 1}},
         "howto_r4_t2"},
        {{MiniCard{9, S_Spade, 0}, MiniCard{10, S_Spade, 0}, MiniCard{6, S_Heart, 1}},
         "howto_r4_t3"},
        {{MiniCard{4, S_Club, 2}}, "howto_r4_t4"},
    };

    // Readability pass: larger body/callout type, roomier lines and rows.
    const int paraSize = 18;
    const float paraLine = 29.0f;
    const int callSize = 18;
    const float callLine = 28.0f;
    const float tblRow = 50.0f;
    auto paraH = [&](const char* key) {
        return drawRich(i18n::t(key), inX, 0.0f, inW, paraSize, paraLine, paraTone, false,
                        false);
    };
    auto callH = [&](const char* key) {
        return 22.0f + drawRich(i18n::t(key), 0.0f, 0.0f, inW - 36.0f, callSize, callLine,
                                cream, false, false);
    };
    const float tableH = tblRow + 4.0f * tblRow;
    const float headH = 56.0f;  // padding 12 + heading 28 + margin 16
    float ruleH[6];
    ruleH[0] = headH + paraH("howto_r1_p") + 10.0f +
               layoutExamples(ex1, inX, 0.0f, inW, false) + 10.0f;
    ruleH[1] = headH + paraH("howto_r2_p") + 10.0f;
    ruleH[2] = headH + paraH("howto_r3_p") + 10.0f +
               layoutExamples(ex3, inX, inX, inW, false) + 10.0f + callH("howto_r3_call") +
               10.0f;
    ruleH[3] = headH + paraH("howto_r4_p1") + 6.0f + paraH("howto_r4_p2") + 10.0f +
               layoutExamples(ex4, inX, 0.0f, inW, false) + 10.0f + callH("howto_r4_call") +
               10.0f;
    ruleH[4] = headH + paraH("howto_r5_p") + 10.0f;
    ruleH[5] = headH + paraH("howto_r6_p") + 8.0f + tableH + 10.0f;

    float relY[6];
    float cursor = 4.0f;
    for (int i = 0; i < 6; ++i) {
        relY[i] = cursor;
        cursor += ruleH[i] + 8.0f;
    }
    float contentH = cursor - 8.0f + 10.0f;
    howtoMax_ = std::max(0.0f, contentH - view.height);
    howtoScroll_ = std::clamp(howtoScroll_, 0.0f, howtoMax_);
    dragScrollbar(view, howtoScroll_, contentH);

    static const char* kNums[6] = {"\xe0\xa5\xa7", "\xe0\xa5\xa8", "\xe0\xa5\xa9",
                                   "\xe0\xa5\xaa", "\xe0\xa5\xab", "\xe0\xa5\xac"};
    static const char* kHeadKeys[6] = {"howto_r1_h", "howto_r2_h", "howto_r3_h",
                                       "howto_r4_h", "howto_r5_h", "howto_r6_h"};

    beginScissorDesign(view);
    for (int i = 0; i < 6; ++i) {
        float cy = view.y + relY[i] - howtoScroll_;
        Rectangle card{cardX, cy, cardW, ruleH[i]};
        px::rounded(card, 12.0f, Color{4, 16, 17, 205});
        px::roundedOutline(card, 12.0f, 1.5f, Color{gold.r, gold.g, gold.b, 140});
        float numW = i18n::widthRaw(kNums[i], 28);
        i18n::drawRaw(kNums[i], inX, cy + 10.0f, 28, gold);
        i18n::drawRaw(i18n::t(kHeadKeys[i]), inX + numW + 14.0f, cy + 13.0f, 24, px::goldHi());
        DrawRectangleRec(Rectangle{inX, cy + headH - 8.0f, inW, 1.0f},
                         Color{gold.r, gold.g, gold.b, 50});
        float py = cy + headH;
        auto drawPara = [&](const char* key, float textY) {
            return drawRich(i18n::t(key), inX, textY, inW, paraSize, paraLine, paraTone, false,
                            true);
        };
        auto drawCallout = [&](const char* key, float textY) {
            float h = callH(key);
            px::rounded(Rectangle{inX, textY, inW, h}, 12.0f, Color{224, 180, 92, 38});
            DrawRectangleRec(Rectangle{inX, textY, 5.0f, h}, gold);
            drawRich(i18n::t(key), inX + 20.0f, textY + 11.0f, inW - 36.0f, callSize,
                     callLine, cream, false, true);
            return h;
        };
        if (i == 0) {
            py += drawPara("howto_r1_p", py) + 10.0f;
            layoutExamples(ex1, inX, py, inW, true);
        } else if (i == 1) {
            drawPara("howto_r2_p", py);
        } else if (i == 2) {
            py += drawPara("howto_r3_p", py) + 10.0f;
            py += layoutExamples(ex3, inX, py, inW, true) + 10.0f;
            drawCallout("howto_r3_call", py);
        } else if (i == 3) {
            py += drawPara("howto_r4_p1", py) + 6.0f;
            py += drawPara("howto_r4_p2", py) + 10.0f;
            py += layoutExamples(ex4, inX, py, inW, true) + 10.0f;
            drawCallout("howto_r4_call", py);
        } else if (i == 4) {
            drawPara("howto_r5_p", py);
        } else {
            py += drawPara("howto_r6_p", py) + 8.0f;
            static const char* kPayKeys[4] = {"howto_pay1", "howto_pay2", "howto_pay3",
                                              "howto_pay4"};
            static const char* kTally[4] = {"3\xe2\x80\x93" "1\xe2\x80\x93" "0\xe2\x80\x93" "0",
                                            "2\xe2\x80\x93" "2\xe2\x80\x93" "0\xe2\x80\x93" "0",
                                            "2\xe2\x80\x93" "1\xe2\x80\x93" "1\xe2\x80\x93" "0",
                                            "1\xe2\x80\x93" "1\xe2\x80\x93" "1\xe2\x80\x93" "1"};
            float col1W = trackedWidth(upperAscii(i18n::t("howto_tbl_wins")), 16, 0.96f);
            for (const char* t : kTally) {
                col1W = std::max(col1W, i18n::widthRaw(t, 19));
            }
            col1W += 26.0f;
            drawTrackedLeft(upperAscii(i18n::t("howto_tbl_wins")), inX + 14.0f, py + 17.0f,
                            16, gold, 0.96f);
            drawTrackedLeft(upperAscii(i18n::t("howto_tbl_payout")), inX + col1W + 14.0f,
                            py + 17.0f, 16, gold, 0.96f);
            DrawRectangleRec(Rectangle{inX, py + tblRow, inW, 1.0f},
                             Color{gold.r, gold.g, gold.b, 120});
            for (int r = 0; r < 4; ++r) {
                float ry = py + tblRow + static_cast<float>(r) * tblRow;
                i18n::drawRaw(kTally[r], inX + 14.0f, ry + 15.0f, 19, cream);
                i18n::drawRaw(i18n::t(kPayKeys[r]), inX + col1W + 14.0f, ry + 15.0f, 19,
                              cream);
                if (r < 3) {
                    DrawRectangleRec(Rectangle{inX, ry + tblRow, inW, 1.0f},
                                     Color{gold.r, gold.g, gold.b, 50});
                }
            }
        }
    }
    EndScissorMode();
    drawScrollbar(view, howtoScroll_, contentH, true);
}

// ----------------------------------------------------------------- lobby --

// Lobby in the Settings style: centred header (the header owns Back), grouped
// panels (table size, stake), one big gold Start button. AI level is not
// offered here; every computer seat keeps its default level.
void App::drawLobby() {
    drawSuitGhost("\xe2\x99\xa6", -26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 0.0f);
    drawScreenHeader("lobby_title", false, true);

    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const Color ink = px::ink();
    const Vector2 mouse = uiMouse();
    auto hot = [&](Rectangle r) { return CheckCollisionPointRec(mouse, r); };

    const float panelX = 320.0f, panelW = 640.0f, padX = 26.0f;
    const float ctrlRight = panelX + panelW - padX;
    auto panel = [&](float y, float h) {
        Rectangle r{panelX, y, panelW, h};
        px::rounded(Rectangle{r.x + 2.0f, r.y + 5.0f, r.width - 4.0f, r.height}, 16.0f,
                    Color{0, 0, 0, 55});
        px::rounded(r, 16.0f, Color{5, 22, 22, 175});
        px::roundedOutline(r, 16.0f, 1.0f, Color{gold.r, gold.g, gold.b, 90});
    };
    // atlas-drawn Devanagari rides ~2px high inside pills
    auto nudge = [](const std::string& t) { return hasNonAscii(t) ? 2.0f : 0.0f; };
    // text vertically centred in a row of height h
    auto rowText = [&](const std::string& t, float x, float y, float h, int size, Color c) {
        i18n::drawRaw(t, x, y + h * 0.5f - static_cast<float>(size) * 0.62f + nudge(t), size, c);
    };
    // one track holding all options; the selected one is a solid gold pill
    auto segmented = [&](float y, float h, int n, const std::string* labels, int selected,
                         const std::string* ids, float minW) {
        const float ch = 46.0f, pad = 4.0f;
        const int ls = 18;
        float widths[3];
        float total = pad * 2.0f;
        for (int i = 0; i < n; ++i) {
            widths[i] = std::max(minW, i18n::widthRaw(labels[i], ls) + 40.0f);
            total += widths[i];
        }
        float x = ctrlRight - total;
        float cy = y + (h - ch) * 0.5f;
        Rectangle track{x, cy, total, ch};
        px::rounded(track, ch * 0.5f, Color{0, 0, 0, 80});
        px::roundedOutline(track, ch * 0.5f, 1.0f, Color{gold.r, gold.g, gold.b, 110});
        float pen = x + pad;
        for (int i = 0; i < n; ++i) {
            Rectangle seg{pen, cy + pad, widths[i], ch - 2.0f * pad};
            bool h2 = hot(seg);
            float ty = seg.y + (seg.height - static_cast<float>(ls)) * 0.5f - 2.0f + nudge(labels[i]);
            if (i == selected) {
                gradientRounded(seg, seg.height * 0.5f, goldHi, gold, gold);
                drawCentered(labels[i], seg.x + seg.width * 0.5f, ty, ls, ink);
            } else {
                if (h2) px::rounded(seg, seg.height * 0.5f, Color{243, 232, 207, 28});
                drawCentered(labels[i], seg.x + seg.width * 0.5f, ty, ls, h2 ? goldHi : cream);
            }
            hits_.add(ids[i], px::Rect{seg.x, seg.y, seg.width, seg.height});
            pen += widths[i];
        }
    };

    const float rowH = 72.0f, groupGap = 18.0f;
    float y = 104.0f;

    // ---- table size -----------------------------------------------------------
    panel(y, rowH);
    rowText(i18n::t("lobby_table"), panelX + padX, y, rowH, 20, cream);
    {
        const std::string labels[3] = {numberText(2), numberText(3), numberText(4)};
        const std::string ids[3] = {"btn-table-2", "btn-table-3", "btn-table-4"};
        segmented(y, rowH, 3, labels, lobbySeats_ - 2, ids, 64.0f);
    }
    y += rowH + groupGap;

    // ---- stake (set in Settings) ----------------------------------------------
    panel(y, rowH);
    rowText(i18n::t("lobby_stake"), panelX + padX, y, rowH, 20, cream);
    {
        const std::string val = coinText(settings_.stake) + " \xe2\x82\xa8";
        i18n::drawRaw(val, ctrlRight - i18n::widthRaw(val, 24), y + rowH * 0.5f - 15.0f, 24, goldHi);
    }
    y += rowH + 22.0f;

    // ---- start ----------------------------------------------------------------
    {
        Rectangle b{panelX, y, panelW, 60.0f};
        bool h2 = hot(b);
        px::rounded(Rectangle{b.x + 2.0f, b.y + 5.0f, b.width - 4.0f, b.height}, 16.0f,
                    Color{0, 0, 0, 80});
        gradientRounded(b, 16.0f, h2 ? Color{250, 226, 160, 255} : goldHi, gold, px::goldDark());
        const std::string label = i18n::t("lobby_start");
        drawCentered(label, 640.0f, b.y + (b.height - 24.0f) * 0.5f - 2.0f + nudge(label), 24, ink);
        hits_.add("btn-lobby-start", px::Rect{b.x, b.y, b.width, b.height});
    }
}


// --------------------------------------------------------------- gameplay --

void App::drawGameplay() {
    // ---- the mockup table --------------------------------------------
    px::GameplayView view;
    view.roundNo = state_.roundNo;
    view.roundsTotal = kRoundsPerMatch;
    view.wins = state_.roundWins.empty() ? 0 : state_.roundWins[0];
    view.stake = settings_.stake;
    view.coins = state_.coins.empty() ? 0 : state_.coins[0];
    view.seatCount = state_.seatCount;

    static const char kAvatars[4] = {'Y', 'W', 'N', 'E'};
    for (int seat = 0; seat < 4; ++seat) {
        px::SeatView& s = view.seats[seat];
        s.name = seat == 0 ? i18n::t("seat_you") : i18n::t(kSeatKeys[seat]);
        s.initial = kAvatars[seat];
        s.cards = seat == 0 ? static_cast<int>(state_.hand.size())
                            : (seat < static_cast<int>(state_.counts.size())
                                   ? state_.counts[static_cast<size_t>(seat)]
                                   : 0);
        s.roundWins = seat < static_cast<int>(state_.roundWins.size())
                          ? state_.roundWins[static_cast<size_t>(seat)]
                          : 0;
        s.turn = state_.currentSeat == seat;
    }

    view.hand = &state_.hand;
    view.selected = state_.selected;
    view.maalRank = state_.maalRank;
    view.stockCount = state_.stockCount;
    view.faceUp = state_.faceUp ? &*state_.faceUp : nullptr;
    view.discard = &state_.discardPile;
    view.yourTurn = state_.ourTurn();
    view.canDeclare = state_.canDeclare && state_.phase == Phase::AwaitDiscard;
    view.canDraw = state_.phase == Phase::AwaitDraw;
    view.canPickDiscard = state_.phase == Phase::AwaitDraw && !state_.discardPile.empty();
    view.showDeclareHint = state_.canDeclare;
    view.message = state_.message;
    if (dragActive_) {
        Vector2 mouse = uiMouse();
        view.draggingCard = dragIndex_;
        view.dragPos = Vector2{mouse.x + dragOffset_.x, mouse.y + dragOffset_.y};
    }
    view.hiddenCard = (fly_.active && flyIsDraw_) ? flyIndex_ : -1;
    px::gameplay(view, hits_);

    // ---- the card that is flying (drawn from the stock, thrown away) --
    if (fly_.active) {
        std::vector<px::HandSlot> slots = px::handSlots(state_.hand.size(), state_.selected);
        if (flyIsDraw_ && flyIndex_ >= 0 && flyIndex_ < static_cast<int>(slots.size())) {
            const px::HandSlot& slot = slots[static_cast<size_t>(flyIndex_)];
            flyTo_ = Vector2{slot.topLeft.x + 50.0f, slot.topLeft.y + 71.0f};
        } else if (!flyIsDraw_) {
            flyTo_ = Vector2{700.0f, 374.0f};
        }
        float t = fly_.value();
        Vector2 pos{flyFrom_.x + (flyTo_.x - flyFrom_.x) * t,
                    flyFrom_.y + (flyTo_.y - flyFrom_.y) * t};
        px::card(pos, 100.0f, 142.0f, flyCard_, state_.maalRank);
    }

    // ---- the declaration panel ---------------------------------------
    if (showDeclare_ && !state_.plans.empty()) {
        const MeldPlan& plan = state_.plans[static_cast<size_t>(declarePlan_)];
        px::panel(px::Rect{240, 200, 800, 330}, theme::panel(), theme::gold());
        px::label("game_declare", px::Rect{240, 215, 800, 34}, 28, theme::gold(),
                     px::Align::Center);
        const MeldGroup* groups[3] = {&plan.four, &plan.threeA, &plan.threeB};
        float gx = 300.0f;
        for (int g = 0; g < 3; ++g) {
            for (size_t i = 0; i < groups[g]->cards.size(); ++i) {
                int idx = groups[g]->cards[i];
                if (idx < 0 || idx >= static_cast<int>(state_.hand.size())) continue;
                px::card(Vector2{gx + static_cast<float>(i) * 66.0f, 320.0f}, 60, 84,
                         state_.hand[static_cast<size_t>(idx)], state_.maalRank);
            }
            gx += 66.0f * static_cast<float>(groups[g]->cards.size()) + 26.0f;
        }
        if (plan.faltu >= 0 && plan.faltu < static_cast<int>(state_.hand.size())) {
            px::card(Vector2{980, 320}, 60, 84, state_.hand[static_cast<size_t>(plan.faltu)],
                     state_.maalRank);
            px::label("game_faltu", px::Rect{930, 375, 100, 24}, 16, theme::textDim(),
                         px::Align::Center);
        }
        px::rawLabel(numberText(declarePlan_ + 1) + " / " + numberText(static_cast<int>(state_.plans.size())),
                     px::Rect{240, 380, 800, 24}, 18, theme::textDim(), px::Align::Center);
        px::button(hits_, "btn-declare-next", px::Rect{330, 440, 160, 50}, ">");
        px::button(hits_, "btn-declare-confirm", px::Rect{510, 440, 220, 50}, "game_declare");
        px::button(hits_, "btn-declare-cancel", px::Rect{750, 440, 160, 50}, "game_no");
    }

    // ---- the round over overlay --------------------------------------
    if (state_.phase == Phase::AwaitRoundNext) {
        px::panel(px::Rect{340, 250, 600, 220}, theme::panel(), theme::gold());
        px::label("game_round_over", px::Rect{340, 265, 600, 34}, 30, theme::gold(),
                     px::Align::Center);
        if (state_.roundWinner >= 0) {
            px::label(kSeatKeys[state_.roundWinner], px::Rect{340, 310, 600, 30}, 22,
                         theme::textMain(), px::Align::Center);
        }
        for (int seat = 0; seat < state_.seatCount && seat < 4; ++seat) {
            int wins = (seat < static_cast<int>(state_.roundWins.size()))
                           ? state_.roundWins[static_cast<size_t>(seat)]
                           : 0;
            for (int p = 0; p < kWinsToCollect; ++p) {
                px::pip(px::Rect{430 + static_cast<float>(seat) * 120 + static_cast<float>(p) * 24, 350, 16, 16},
                        p < wins, theme::gold());
            }
        }
        px::button(hits_, "btn-nextround", px::Rect{500, 390, 280, 54}, "game_next_round");
    }

    // ---- the leave modal ---------------------------------------------
    if (leaveModal_) {
        DrawRectangleRec(Rectangle{0, 0, 1280, 720}, Color{0, 0, 0, 140});
        px::panel(px::Rect{440, 280, 400, 180}, theme::panel(), theme::gold());
        px::label("game_leave_confirm", px::Rect{440, 300, 400, 30}, 24, theme::textMain(),
                     px::Align::Center);
        px::button(hits_, "btn-leave-yes", px::Rect{470, 360, 150, 50}, "game_yes");
        px::button(hits_, "btn-leave-no", px::Rect{660, 360, 150, 50}, "game_no");
    }
}

// -------------------------------------------------------------- match over --

void App::drawMatchOver() {
    px::title("game_match_over", 60.0f, 56);

    px::panel(px::Rect{270, 170, 740, 320}, theme::panel(), theme::panelEdge());
    if (state_.matchWinners.empty()) {
        px::label("game_no_winner", px::Rect{270, 240, 740, 44}, 34, theme::textDim(),
                  px::Align::Center);
    } else {
        px::label("game_winner", px::Rect{270, 236, 740, 44}, 34, theme::green(),
                  px::Align::Center);
        float nx = 320.0f;
        for (int seat : state_.matchWinners) {
            px::label(kSeatKeys[seat & 3], px::Rect{nx, 290, 180, 36}, 28, theme::green(),
                      px::Align::Center);
            nx += 180.0f;
        }
    }
    int wallet = state_.coins.empty() ? 0 : state_.coins[0];
    px::labelThen("game_coins", ": " + numberText(wallet), px::Rect{270, 340, 740, 36}, 28,
                  theme::gold(), px::Align::Center);
    px::labelThen("game_points", ": " + numberText(stats_.wins), px::Rect{270, 385, 740, 36},
                  26, theme::textDim(), px::Align::Center);

    px::button(hits_, "btn-newmatch", px::Rect{250, 540, 260, 74}, "game_new_match", true, 26);
    px::button(hits_, "btn-stats", px::Rect{530, 540, 240, 74}, "home_stats", true, 26);
    px::button(hits_, "btn-home", px::Rect{790, 540, 240, 74}, "game_home", true, 26);
}

// ----------------------------------------------------------------- actions --

void App::startMatch() {
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    for (int i = 1; i < lobbySeats_; ++i) {
        AiLevel level = settings_.aiLevel == 1 ? AiLevel::MonteCarlo : AiLevel::Default;
        seats.push_back(SeatConfig{false, level});
    }
    room_.setSeats(seats);
    room_.setHandler(0, [this](const Event& ev) {
        state_.apply(ev);
        if (ev.type == "deal") sound::playVariation("card_deal", 3);
        else if (ev.type == "maal_set") sound::play("trump_picked");
        else if (ev.type == "turn_start") {
            if (ev.number == 0) sound::play("your_turn");
        }
        else if (ev.type == "card_drawn") sound::playVariation("card_deal", 3);
        else if (ev.type == "card_discarded") sound::playVariation("card_play", 3);
        else if (ev.type == "stock_reshuffled") sound::play("shuffle");
        else if (ev.type == "declared") sound::play("trick_win");
        else if (ev.type == "round_over") {
            if (ev.number >= 0) sound::play(ev.number == 0 ? "round_win" : "round_lose");
        }
        else if (ev.type == "match_over") {
            if (!ev.seats.empty()) {
                bool won = std::find(ev.seats.begin(), ev.seats.end(), 0) != ev.seats.end();
                sound::play(won ? "match_win" : "match_lose");
            }
        }
        else if (ev.type == "coins") sound::play("ten_captured");
        else if (ev.type == "error") sound::play("error");
        if (ev.type == "coins") {
            stats_.coins = ev.number;
            statsStore_.save(stats_);
        }
        if (ev.type == "match_over") scene_ = Scene::MatchOver;
        if (ev.type == "card_drawn" && ev.seat == 0 && !ev.cards.empty()) {
            // the new card flies from the stock into the fan
            flyIndex_ = static_cast<int>(state_.hand.size()) - 1;
            flyCard_ = state_.hand.back();
            flyIsDraw_ = true;
            flyFrom_ = Vector2{342.0f, 374.0f};
            fly_.start(0.0f, 1.0f, 0.32f / std::max(0.25f, settings_.speed));
        }
        if (ev.type == "card_discarded" && ev.seat == 0 && !ev.cards.empty()) {
            // the discarded card flies onto the discard pile; flyFrom_ was
            // captured by discardCard() before the card left the hand
            flyIndex_ = -1;
            flyCard_ = Card{ev.cards.back().rank, ev.cards.back().suit};
            flyIsDraw_ = false;
            fly_.start(0.0f, 1.0f, 0.26f / std::max(0.25f, settings_.speed));
        }
        if (ev.type == "match_over") {
            stats_.matches += 1;
            stats_.rounds += kRoundsPerMatch;
            int wins = state_.roundWins.empty() ? 0 : state_.roundWins[0];
            stats_.wins += wins;
            MatchRecord rec;
            rec.result = state_.matchWinners.empty()
                             ? "none"
                             : (std::find(state_.matchWinners.begin(), state_.matchWinners.end(), 0) !=
                                        state_.matchWinners.end()
                                    ? "win"
                                    : "lose");
            rec.stake = settings_.stake;
            rec.roundWins = wins;
            rec.coins = stats_.coins;
            rec.seats = state_.seatCount;
            rec.tally = state_.roundWins;
            rec.coinsDelta = stats_.coins - walletBeforeMatch_;
            if (rec.coinsDelta > 0) stats_.coinsWon += rec.coinsDelta;
            else stats_.coinsLost += -rec.coinsDelta;
            if (rec.result == "win") stats_.matchWins += 1;
            stats_.bestWins = std::max(stats_.bestWins, wins);
            stats_.history.push_back(rec);
            if (stats_.history.size() > 20) stats_.history.erase(stats_.history.begin());
            statsStore_.save(stats_);
        }
    });
    room_.setStake(settings_.stake);
    walletBeforeMatch_ = stats_.coins;
    room_.setHumanCoins(stats_.coins);
    state_.reset();
    showDeclare_ = false;

    Command cmd;
    cmd.type = "start_match";
    cmd.seat = 0;
    cmd.number = static_cast<int>(seed_ & 0x7fffffffull);
    transport_.send(cmd);
    scene_ = Scene::Gameplay;
}

void App::nextRound() {
    Command cmd;
    cmd.type = "next_round";
    cmd.seat = 0;
    transport_.send(cmd);
}

void App::declareWithPlan(int index) {
    if (index < 0 || index >= static_cast<int>(state_.plans.size())) return;
    Command cmd;
    cmd.type = "declare";
    cmd.seat = 0;
    cmd.plan = state_.plans[static_cast<size_t>(index)];
    transport_.send(cmd);
    showDeclare_ = false;
}

void App::discardCard(int index) {
    if (state_.phase != Phase::AwaitDiscard) return;
    if (index < 0 || index >= static_cast<int>(state_.hand.size())) return;
    std::vector<px::HandSlot> slots = px::handSlots(state_.hand.size(), state_.selected);
    if (index < static_cast<int>(slots.size())) {
        flyFrom_ = Vector2{slots[static_cast<size_t>(index)].topLeft.x + 50.0f,
                           slots[static_cast<size_t>(index)].topLeft.y + 71.0f};
    }
    Command cmd;
    cmd.type = "discard";
    cmd.seat = 0;
    cmd.cardIndex = index;
    transport_.send(cmd);
    state_.selected = -1;
}

void App::onCardClick(int index) {
    if (scene_ != Scene::Gameplay) return;
    if (state_.phase != Phase::AwaitDiscard) return;
    if (index < 0 || index >= static_cast<int>(state_.hand.size())) return;
    if (state_.selected == index) {
        discardCard(index);
    } else {
        state_.selected = index;
    }
}

void App::onClick(const std::string& id) {
    if (id == "btn-back" || id == "btn-home") sound::play("ui_back");
    else if (id == "btn-music" || id == "btn-sfx" ||
             id.rfind("btn-language", 0) == 0 || id.rfind("btn-speed-", 0) == 0 ||
             id.rfind("btn-table-", 0) == 0 || id.rfind("btn-ailevel-", 0) == 0) {
        sound::play("ui_toggle");
    } else {
        sound::play("ui_click");
    }
    if (id == "btn-start") { scene_ = Scene::Lobby; return; }
    if (id == "btn-settings") { scene_ = Scene::Settings; return; }
    if (id == "btn-stats") { scene_ = Scene::Stats; statsScroll_ = 0.0f; return; }
    if (id == "btn-howto") { scene_ = Scene::HowTo; howtoScroll_ = 0.0f; return; }
    if (id == "btn-quit") { quit_ = true; return; }
    if (id == "btn-profile") {
        profileReturn_ = scene_;
        scene_ = Scene::Profile;
        return;
    }
    if (id == "btn-back") {
        scene_ = scene_ == Scene::Profile ? profileReturn_ : Scene::Home;
        return;
    }

    if (id == "btn-stake-minus") {
        settings_.stake = std::max(kStakeMin, settings_.stake - 50);
        room_.setStake(settings_.stake);
        saveSettings();
        return;
    }
    if (id == "btn-stake-plus") {
        settings_.stake = std::min(kStakeMax, settings_.stake + 50);
        room_.setStake(settings_.stake);
        saveSettings();
        return;
    }
    if (id == "btn-music") {
        settings_.music = !settings_.music;
        sound::setMusicEnabled(settings_.music);
        saveSettings();
        showToast(i18n::t("set_saved"));
        return;
    }
    if (id == "btn-sfx") {
        settings_.sfx = !settings_.sfx;
        sound::setSfxEnabled(settings_.sfx);
        saveSettings();
        showToast(i18n::t("set_saved"));
        return;
    }
    if (id == "btn-speed-slow" || id == "btn-speed-normal" || id == "btn-speed-fast") {
        settings_.speed = id == "btn-speed-slow" ? 0.5f : id == "btn-speed-fast" ? 1.5f : 1.0f;
        room_.setAnimationSpeed(settings_.speed);
        room_.setAiPlayouts(std::max(30, static_cast<int>(kMcPlayouts * settings_.speed)));
        saveSettings();
        showToast(i18n::t("set_saved"));
        return;
    }
    if (id == "btn-language-en" || id == "btn-language-ne") {
        bool ne = id == "btn-language-ne";
        i18n::setLang(ne ? i18n::Lang::Ne : i18n::Lang::En);
        settings_.language = ne ? "ne" : "en";
        saveSettings();
        showToast(i18n::t("set_saved"));
        return;
    }
    if (id == "btn-ailevel-0" || id == "btn-ailevel-1") {
        settings_.aiLevel = id == "btn-ailevel-1" ? 1 : 0;
        saveSettings();
        showToast(i18n::t("set_saved"));
        return;
    }
    if (id == "btn-setreset-open") { resetSettingsModal_ = true; return; }
    if (id == "btn-setreset-cancel") { resetSettingsModal_ = false; return; }
    if (id == "btn-setreset-ok") {
        settings_.stake = 200;
        settings_.aiLevel = 0;
        settings_.music = true;
        settings_.sfx = true;
        settings_.speed = 1.0f;  // language is kept, as in the mockup
        room_.setStake(settings_.stake);
        sound::setMusicEnabled(true);
        sound::setSfxEnabled(true);
        room_.setAnimationSpeed(1.0f);
        room_.setAiPlayouts(std::max(30, static_cast<int>(kMcPlayouts)));
        saveSettings();
        resetSettingsModal_ = false;
        showToast(i18n::t("set_reset_done"));
        return;
    }
    if (id == "btn-stats-reset") { resetStatsModal_ = true; return; }
    if (id == "btn-streset-cancel") { resetStatsModal_ = false; return; }
    if (id == "btn-streset-ok") {
        // Keep the daily claim date: resetting the wallet must not make
        // today's bonus claimable again on the next launch.
        std::string lastDaily = stats_.lastDailyClaim;
        stats_ = Stats{};
        stats_.coins = 1000;
        stats_.lastDailyClaim = lastDaily;
        statsStore_.reset();
        statsStore_.save(stats_);
        room_.setHumanCoins(1000);
        resetStatsModal_ = false;
        showToast(i18n::t("st_reset_done"));
        return;
    }

    if (id.rfind("btn-table-", 0) == 0) {
        lobbySeats_ = std::max(2, std::min(4, std::atoi(id.c_str() + 10)));
        return;
    }
    if (id == "btn-lobby-start") { startMatch(); return; }

    if (id == "btn-draw") {
        if (state_.phase != Phase::AwaitDraw) return;
        Command cmd;
        cmd.type = "draw";
        cmd.seat = 0;
        cmd.fromDiscard = false;
        transport_.send(cmd);
        return;
    }
    if (id == "btn-take-discard") {
        if (state_.phase != Phase::AwaitDraw) return;
        Command cmd;
        cmd.type = "draw";
        cmd.seat = 0;
        cmd.fromDiscard = true;
        transport_.send(cmd);
        return;
    }
    if (id == "btn-declare") {
        showDeclare_ = true;
        declarePlan_ = 0;
        return;
    }
    if (id == "btn-declare-confirm") { declareWithPlan(declarePlan_); return; }
    if (id == "btn-declare-next") {
        if (!state_.plans.empty()) {
            declarePlan_ = (declarePlan_ + 1) % static_cast<int>(state_.plans.size());
        }
        return;
    }
    if (id == "btn-declare-cancel") { showDeclare_ = false; return; }
    if (id == "btn-discard") {
        if (state_.selected >= 0) discardCard(state_.selected);
        return;
    }
    if (id == "btn-leave") { leaveModal_ = true; return; }
    if (id == "btn-leave-yes") { leaveModal_ = false; scene_ = Scene::Home; return; }
    if (id == "btn-leave-no") { leaveModal_ = false; return; }
    if (id == "btn-nextround") { nextRound(); return; }
    if (id == "btn-newmatch") { startMatch(); return; }
    if (id == "btn-home") { scene_ = Scene::Home; return; }
}

}  // namespace dash
