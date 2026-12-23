#include "app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "client_rl/card_art.hpp"
#include "client_rl/i18n.hpp"
#include "client_rl/layout.hpp"
#include "rlgl.h"
#include "client_rl/join_target.hpp"
#include "client_rl/net_link.hpp"
#include "client_rl/px/px_gameplay.hpp"
#include "client_rl/px/px_style.hpp"
#include "client_rl/sound.hpp"
#include "client_rl/theme.hpp"
#include "core/ai.hpp"
#include "core/rules.hpp"
#include "net/host_address.hpp"
#include "net/qr_code.hpp"
#include "net/snapshot_store.hpp"
#include "net/wire.hpp"
#ifdef PLATFORM_ANDROID
#include "client_rl/android_jni.hpp"
#endif

#ifdef _WIN32
// windows.h (via raylib) defines LoadImage as a macro; we want raylib's.
#undef LoadImage
#endif

namespace dash {
namespace {

// Packaged builds keep client_rl/assets next to the executable (or in
// Contents/Resources for a macOS .app, or share/dashpatti for a Linux
// install). Running from the source tree has no such folder, so dev builds
// keep their working directory untouched.
std::filesystem::path executableDir() {
#if defined(_WIN32)
    char buf[MAX_PATH] = {};
    const DWORD n = ::GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return n ? std::filesystem::path(std::string(buf, n)).parent_path()
             : std::filesystem::path();
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    return std::filesystem::path(buf.c_str()).parent_path();
#else
    std::error_code ec;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path() : exe.parent_path();
#endif
}

void useInstalledAssetsDir() {
    const auto dir = executableDir();
    if (dir.empty()) return;
    std::error_code ec;
    for (const auto& candidate : {dir / "client_rl" / "assets",
                                  dir / ".." / "Resources" / "client_rl" / "assets",
                                  dir / ".." / "share" / "dashpatti" / "client_rl" / "assets"}) {
        if (std::filesystem::exists(candidate, ec)) {
            std::filesystem::current_path(candidate.parent_path().parent_path(), ec);
            return;
        }
    }
}

const char* kSeatKeys[4] = {"seat_south", "seat_west", "seat_north", "seat_east"};

// Format a game-log line template ("Deal, round %d", "Seat %d discarded %s",
// "Seat %d declared", "Round %d over").
std::string logLineFmt(const char* tpl, int a, const std::string& b = std::string()) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), tpl, a, b.c_str());
    return std::string(buf);
}

// The UI is authored in a fixed 1280x720 design space.  When the window is
// resized or maximised the space is scaled uniformly and letterboxed inside
// the window (the same canvas trick the 10 Mahra client uses).
constexpr float kDesignW = 1280.0f;
constexpr float kDesignH = 720.0f;

// Aspect-aware canvas (layout.hpp, ported from 10 Mahra): the design space
// is centred in a canvas grown to the display aspect, so wide screens fill
// with felt instead of pillarbox bars. On a 16:9 window (or a narrow one)
// this reduces to the plain letterbox scale/offset it replaces.
float uiScale() {
    const float sw = static_cast<float>(GetScreenWidth());
    const float sh = static_cast<float>(GetScreenHeight());
    if (sw <= 0.0f || sh <= 0.0f) return 1.0f;
    return std::min(sw / static_cast<float>(layout::canvasWidth()), sh / kDesignH);
}

// Android IME: the whole design space rides up so the focused text field
// stays above the keyboard (window pixels; driven in App::update).
float gKbLift = 0.0f;

Vector2 uiOffset() {
    const float s = uiScale();
    const float canvasW = static_cast<float>(layout::canvasWidth());
    return {(static_cast<float>(GetScreenWidth()) - canvasW * s) * 0.5f +
                layout::canvasOffsetX() * s,
            (static_cast<float>(GetScreenHeight()) - kDesignH * s) * 0.5f - gKbLift};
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

// One typed character: desktop keyboard first, then the Android IME queue
// fed by GameActivity's hidden EditText (see android_jni.hpp).
int nextTypedChar() {
    int cp = GetCharPressed();
#ifdef PLATFORM_ANDROID
    if (cp == 0) cp = android::popTypedChar();
#endif
    return cp;
}

// Normalises whatever the player pasted/scanned/typed into "ip[:port]":
// dashpatti://join?ip=..&port=.. deep links keep their port, other URLs
// (browser join links) lose it — 8081 is the game port, not the web port.
std::string cleanJoinAddress(const std::string& raw) {
    std::string t;
    for (char c : raw)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') t += c;
    if (t.rfind("dashpatti://", 0) == 0) {
        std::string ip, port;
        const size_t ipPos = t.find("ip=");
        if (ipPos != std::string::npos) {
            for (size_t i = ipPos + 3; i < t.size() && ip.size() < 40; ++i) {
                const char c = t[i];
                if ((c >= '0' && c <= '9') || c == '.')
                    ip += c;
                else
                    break;
            }
        }
        const size_t portPos = t.find("port=");
        if (portPos != std::string::npos) {
            for (size_t i = portPos + 5; i < t.size() && port.size() < 6; ++i) {
                if (t[i] >= '0' && t[i] <= '9')
                    port += t[i];
                else
                    break;
            }
        }
        if (!ip.empty()) return port.empty() ? ip : ip + ":" + port;
        return t;
    }
    const size_t scheme = t.find("://");
    if (scheme != std::string::npos) {
        t = t.substr(scheme + 3);
        std::string host;
        for (char c : t) {
            if (c == '/' || c == '?' || c == '#') break;
            if ((c >= '0' && c <= '9') || c == '.' || c == ':') host += c;
        }
        const size_t colon = host.find(':');
        if (colon != std::string::npos && host.find(':', colon + 1) == std::string::npos)
            host = host.substr(0, colon);  // drop the (web) port
        return host;
    }
    return t;
}

// The LAN address short codes expand against: Wi-Fi address on Android,
// preferred interface address elsewhere.
std::string localJoinIp() {
#ifdef PLATFORM_ANDROID
    std::string wifi;
    if (android::wifiAddress(wifi)) return wifi;
#endif
    const std::string ip = preferredHostAddress();
    return ip.empty() ? "192.168.1.1" : ip;
}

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
    px::rounded(Rectangle{x + 2.0f, y + 4.0f, w, h}, 6.0f, Color{0, 0, 0, 80});  // shadow
    Color tint = c.kind == 2 ? Color{255, 255, 255, 115} : WHITE;
    Card card{c.rank, c.suit};
    if (!card_art::draw(card, r, tint)) {
        px::rounded(r, 6.0f, tint.a < 255 ? Color{243, 232, 207, tint.a} : theme::cardFace());
        drawCentered(miniCardLabel(c), x + w * 0.5f, y + 33.0f, 17, theme::suitChar(c.suit));
    }
    if (c.kind == 1) {  // maal
        px::roundedOutline(Rectangle{x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f}, 8.0f, 3.0f,
                           px::gold());
        const Rectangle badge{x + (w - 44.0f) * 0.5f, y - 9.0f, 44.0f, 17.0f};
        px::rounded(badge, 8.5f, px::goldHi());
        drawCentered("MAAL", x + w * 0.5f, badge.y + 2.0f, 11, px::ink());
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
    const float pad = 14.0f;  // inside each group's tray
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
        float groupW = std::max(cardsW, tagW) + 2.0f * pad;
        float groupH = cardH + 10.0f + static_cast<float>(tagLines.size()) * 26.0f + 2.0f * pad;
        if (cursorX > x && cursorX + groupW > x + maxW) {
            cursorX = x;
            lineY += lineH + rowGap;  // tighter than the sideways gap
            lineH = 0.0f;
        }
        if (drawIt) {
            px::rounded(Rectangle{cursorX, lineY, groupW, groupH}, 12.0f, Color{0, 0, 0, 65});
            float cardsX = cursorX + (groupW - cardsW) * 0.5f;
            for (size_t i = 0; i < g.cards.size(); ++i) {
                drawMiniCard(g.cards[i], cardsX + static_cast<float>(i) * (cardW + cardGap),
                             lineY + pad, true);
            }
            float tagX = cursorX + (groupW - tagW) * 0.5f;
            Color cream = px::cream();
            drawRich(tag, tagX, lineY + pad + cardH + 10.0f, tagW, 16, 26.0f, cream, true, true);
        }
        cursorX += groupW + groupGap - pad;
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

// Gameplay tips live in strings.json (tip_0 .. tip_9, en + ne) so the splash
// and Home's "Tip of the day" share one localized list. Adding a tip means a
// new tip_N key in both languages, bumping kTipCount, and re-baking the atlas
// (tools/gen_text_atlas.py) so the Nepali text has shaped sprites.
constexpr int kTipCount = 10;
std::string tipText(int index) {
    const int i = ((index % kTipCount) + kTipCount) % kTipCount;
    return i18n::t("tip_" + std::to_string(i));
}
constexpr float kSplashMinSeconds = 1.0f;
constexpr float kSplashLeaveSeconds = 0.35f;
constexpr float kSplashTipSeconds = 3.0f;
constexpr int kSplashPaintFirstFrames = 3;

// ---- Home: player chip, rank ladder, tip of the day ------------------------

// Rank is earned by lifetime match wins; the chip's thin bar shows the climb
// to the next tier (full at the top tier).
struct RankTier {
    int minMatchWins;
    const char* key;  // strings.json
};
constexpr RankTier kRankTiers[] = {
    {0, "rank_0"},   // Naya Khiladi
    {3, "rank_1"},   // Khiladi
    {10, "rank_2"},  // Kaji
    {25, "rank_3"},  // Sardar
    {50, "rank_4"},  // Rana
};
constexpr int kRankTierCount = static_cast<int>(sizeof(kRankTiers) / sizeof(kRankTiers[0]));

int rankTierFor(int matchWins) {
    int tier = 0;
    for (int i = 0; i < kRankTierCount; ++i) {
        if (matchWins >= kRankTiers[i].minMatchWins) tier = i;
    }
    return tier;
}

float rankProgress(int matchWins) {
    const int tier = rankTierFor(matchWins);
    if (tier >= kRankTierCount - 1) return 1.0f;
    const int lo = kRankTiers[tier].minMatchWins;
    const int hi = kRankTiers[tier + 1].minMatchWins;
    return std::clamp(static_cast<float>(matchWins - lo) / static_cast<float>(hi - lo), 0.0f, 1.0f);
}

// One tip per calendar day, advancing by one each day (todayLocalDate is
// "YYYY-MM-DD"; an unreadable clock falls back to the first tip).
int tipIndexForToday() {
    const std::string d = todayLocalDate();
    if (d.size() < 10) return 0;
    const int y = std::atoi(d.substr(0, 4).c_str());
    const int m = std::atoi(d.substr(5, 2).c_str());
    const int day = std::atoi(d.substr(8, 2).c_str());
    return ((y * 372 + m * 31 + day) % kTipCount + kTipCount) % kTipCount;
}

// Shortens `text` at a word boundary and appends "..." until it fits maxW.
// (A text with no spaces is returned as is; names and ranks are short.)
std::string fitText(const std::string& text, int size, float maxW) {
    if (i18n::widthRaw(text, size) <= maxW) return text;
    std::string cur = text;
    for (;;) {
        const std::size_t sp = cur.find_last_of(' ');
        if (sp == std::string::npos) return text;
        cur.erase(sp);
        const std::string cand = cur + "...";
        if (i18n::widthRaw(cand, size) <= maxW) return cand;
    }
}

// Home's top-left identity chip: avatar disc with the player's initial, the
// display name, the rank title and a bar toward the next rank. Mirrors the
// coin chip's pill styling on the opposite corner. Returns the chip rectangle.
Rectangle drawPlayerChip(const std::string& name, int matchWins, float left, float top,
                         Vector2 mouse, bool allowHot) {
    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const float h = 46.0f, avatarR = 17.0f, pad = 6.0f;
    const int nameSize = 15, rankSize = 12;

    const std::string shown = fitText(name.empty() ? i18n::t("seatYou") : name, nameSize, 150.0f);
    const std::string rank = i18n::t(kRankTiers[rankTierFor(matchWins)].key);
    const float colW = std::clamp(std::max(i18n::widthRaw(shown, nameSize),
                                           i18n::widthRaw(rank, rankSize)),
                                  84.0f, 150.0f);
    const float textX = left + pad + avatarR * 2.0f + 10.0f;
    Rectangle chip{left, top, (textX - left) + colW + 18.0f, h};
    const bool hot = allowHot && CheckCollisionPointRec(mouse, chip);

    px::rounded(chip, h * 0.5f, hot ? Color{18, 58, 56, 215} : Color{5, 20, 20, 140});
    px::roundedOutline(chip, h * 0.5f, 1.0f,
                       hot ? goldHi : Color{gold.r, gold.g, gold.b, 115});

    // avatar: dark disc, gold ring, the initial (a spade until a name is set)
    const Vector2 c{left + pad + avatarR, top + h * 0.5f};
    DrawCircleV(c, avatarR, Color{4, 16, 17, 215});
    DrawRing(c, avatarR - 1.6f, avatarR, 0.0f, 360.0f, 40, hot ? goldHi : gold);
    std::string glyph = "\xe2\x99\xa0";
    int gs = 17;
    if (!name.empty() && std::isalnum(static_cast<unsigned char>(name[0]))) {
        glyph = std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(name[0]))));
        gs = 20;
    }
    drawCentered(glyph, c.x, c.y - gs * 0.64f, gs, goldHi);

    // name + rank (the atlas draws Devanagari ~2px low, so nudge those lines)
    auto lineY = [](const std::string& t, float y) { return hasNonAscii(t) ? y - 2.0f : y; };
    i18n::drawRaw(shown, textX, lineY(shown, top + 6.0f), nameSize, hot ? goldHi : cream);
    i18n::drawRaw(rank, textX, lineY(rank, top + 23.0f), rankSize,
                  Color{gold.r, gold.g, gold.b, 235});

    // progress toward the next rank
    const float barY = top + h - 8.0f;
    px::rounded(Rectangle{textX, barY, colW, 3.0f}, 1.5f, Color{gold.r, gold.g, gold.b, 55});
    const float fill = colW * rankProgress(matchWins);
    if (fill >= 3.0f) px::rounded(Rectangle{textX, barY, fill, 3.0f}, 1.5f, gold);
    return chip;
}

// fopen-based probe, not raylib FileExists(): access() cannot see inside
// the APK on Android, while raylib's fopen() shim opens assets there.
bool pathReadable(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

// The same brand icon used for the window, loaded as a texture for the splash.
Texture2D loadBrandTexture() {
    for (const char* path : {"assets/icons/window_icon_256.png",
                             "../assets/icons/window_icon_256.png",
                             "client_rl/assets/icons/window_icon_256.png",
                             "icons/window_icon_256.png"}) {  // APK assets root
        if (!pathReadable(path)) continue;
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
        } else if (arg == "--host-port" && i + 1 < argc) {
            pendingHostPort_ = std::atoi(argv[++i]);
        } else if (arg == "--join" && i + 1 < argc) {
            pendingJoin_ = argv[++i];
        } else if (arg == "--local" || arg == "--atlas") {
            // The only transport is the in-process room; the atlas is always
            // loaded next to the client.
        }
    }
    if (seed_ == 0) seed_ = static_cast<uint64_t>(std::time(nullptr));

#ifdef PLATFORM_ANDROID
    // Settings/stats files are relative paths: land them in the app's
    // private data dir (std::fstream is not covered by raylib's fopen wrap).
    android::chdirToInternalData();
#endif

    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    int windowW = static_cast<int>(kDesignW), windowH = static_cast<int>(kDesignH);
#ifdef PLATFORM_ANDROID
    // On Android GetScreenWidth()/GetScreenHeight() return the InitWindow
    // size, not the display size, and raylib centres that surface inside a
    // display-aspect buffer with side bars. Passing the real display size
    // here is what lets layout::canvasWidth()/uiScale() (and the wood/gold
    // frame in drawTableBackground, which follows canvasRect()) actually
    // span corner to corner. The activity is landscape-locked, so keep
    // w >= h even if queried before the rotation settles.
    {
        int dw = 0, dh = 0;
        if (android::displaySize(dw, dh) && dw > 0 && dh > 0) {
            if (dw < dh) std::swap(dw, dh);
            windowW = dw;
            windowH = dh;
        }
    }
#endif
    InitWindow(windowW, windowH, "DashPatti - 10 Patti");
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
#ifndef PLATFORM_ANDROID
    // Packaged layouts: run from the install dir so the relative asset
    // lookups below (icon, fonts, atlas, cards, strings, sounds) resolve.
    useInstalledAssetsDir();
#endif
    // Window icon from the shipped brand assets; harmless if not installed.
    for (const char* path : {"assets/icons/window_icon_256.png",
                             "../assets/icons/window_icon_256.png"}) {
        if (!pathReadable(path)) continue;
        Image icon = LoadImage(path);
        if (IsImageValid(icon)) {
            SetWindowIcon(icon);
            UnloadImage(icon);
        }
        break;
    }
    // Escape belongs to the UI (close modals, drop the coach), not to the
    // window: raylib's default exit key would quit on the same press.
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
#ifdef PLATFORM_ANDROID
    android::installLifecycleHooks();  // keep-screen-on across pause/resume
#endif
    splashIcon_ = loadBrandTexture();

    i18n::init();
    card_art::init();
    sound::init();
    settingsStore_.load(settings_);
    sound::setSfxVolume(settings_.sfx / 100.0f);
    sound::setMusicVolume(settings_.music / 100.0f);
    nameText_ = settings_.playerName;
    for (int k = 0; k < 3; ++k)
        aiNameText_[static_cast<size_t>(k)] =
            k < static_cast<int>(settings_.aiNames.size()) ? settings_.aiNames[static_cast<size_t>(k)]
                                                           : std::string();
    statsStore_.load(stats_);
    loadCoachFlag();  // after the Android chdir, so the flag lives in internal storage
    i18n::setLang(settings_.language == "ne" ? i18n::Lang::Ne : i18n::Lang::En);
    px::applyTheme(settings_.theme);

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

    // Snapshot persistence (10 Mahra #15): the room path is kSnapshotFileName
    // next to the working directory (Android chdir's to the internal data
    // dir in App::init).  A snapshot found here turns Home's PLAY into a
    // "Continue previous game / New game" prompt.
    room_.setSnapshotPath(kSnapshotFileName);
    refreshResume();
    tipOfDay_ = tipIndexForToday();

    // CLI multiplayer shortcuts (desktop testing / power users).
    if (!pendingJoin_.empty()) {
        joinText_ = pendingJoin_;
        scene_ = Scene::Join;
        connectJoinText();
    } else if (pendingHostPort_ > 0) {
        hostTcpPort_ = pendingHostPort_;
        startHosting(false);
    }
    return true;
}

void App::shutdown() {
    stopHosting();
    disconnectJoin();
    discovery_.stop();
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
    // Home just became visible (after leaving a match, finishing one, or coming
    // back from another screen): re-read the save so the Continue strip is
    // accurate, and roll the tip of the day over if midnight passed.
    if (scene_ == Scene::Home && prevScene_ != Scene::Home) {
        refreshResume();
        tipOfDay_ = tipIndexForToday();
    }
    prevScene_ = scene_;
    switch (mode_) {
        case NetMode::Local:
            transport_.pump();
            room_.update(dt);
            break;
        case NetMode::Host:
            if (host_) {
                for (const Event& ev : host_->drainLocal()) onRoomEvent(ev);
                seatNames_ = host_->names();
            }
            break;
        case NetMode::JoinTcp:
        case NetMode::JoinBt:
            pollJoin(dt);
            break;
    }
    state_.tick(dt);
    sound::update();
    fly_.update(dt);
    if (scene_ != Scene::Home) homeClock_ = -1.0f;  // replay the fan deal-in on return

    // LAN discovery only while the Join screen is up and unconnected.
    const bool wantDiscovery = scene_ == Scene::Join && mode_ == NetMode::Local;
    if (wantDiscovery && !discoveryOn_) {
        discovery_.start();
        discoveryOn_ = true;
        joinRefreshT_ = 0.0f;
    }
    if (!wantDiscovery && discoveryOn_) {
        discovery_.stop();
        discoveryOn_ = false;
        joinTables_.clear();
    }
    if (discoveryOn_) {
        joinRefreshT_ -= dt;
        if (joinRefreshT_ <= 0.0f) {
            joinRefreshT_ = 0.25f;
            joinTables_ = discovery_.tables();
        }
    }
#ifdef PLATFORM_ANDROID
    if (scene_ == Scene::Join && mode_ == NetMode::Local) {
        btRefreshT_ -= dt;
        if (btRefreshT_ <= 0.0f) {
            btRefreshT_ = 1.0f;
            btDevices_.clear();
            for (const std::string& entry : android::pairedBluetoothDevices()) {
                const size_t bar = entry.find('|');
                if (bar != std::string::npos)
                    btDevices_.push_back({entry.substr(0, bar), entry.substr(bar + 1)});
            }
        }
    }
    // QR scans and OS deep links arrive through the same one-shot slot.
    {
        std::string scanned;
        if (android::takeQrScanResult(scanned)) {
            joinText_ = cleanJoinAddress(scanned);
            scene_ = Scene::Join;
            connectJoinText();
        }
    }
    const bool wantKeyboard = (scene_ == Scene::Join && joinFocus_) ||
                              (scene_ == Scene::Settings && (nameFocus_ || aiNameFocus_ >= 0));
    if (wantKeyboard != kbShown_) {
        kbShown_ = wantKeyboard;
        android::showSoftKeyboard(wantKeyboard, true);
    }
    // Keep the focused field above the IME (10 Mahra's kbLift_): the design
    // space rides up by just enough to clear the keyboard, smoothed so the
    // canvas does not jump when the IME animates in.
    {
        float target = 0.0f;
        std::string fieldId;
        if (scene_ == Scene::Join && joinFocus_) fieldId = "btn-join-field";
        if (scene_ == Scene::Settings) {
            if (nameFocus_) fieldId = "btn-name-field";
            else if (aiNameFocus_ >= 0)
                fieldId = "btn-ai" + std::to_string(aiNameFocus_ + 1) + "-field";
        }
        const int ime = kbShown_ ? android::imeHeight() : 0;  // physical pixels
        if (ime > 0 && !fieldId.empty()) {
            int dw = 0, dh = 0;
            static float physicalHeight = 0.0f;
            if (physicalHeight <= 0.0f && android::displaySize(dw, dh))
                physicalHeight = static_cast<float>(std::min(dw, dh));
            // Android reports physical pixels; convert to raylib screen units.
            const float imeScreen = physicalHeight > 0.0f
                ? static_cast<float>(ime) * static_cast<float>(GetScreenHeight()) / physicalHeight
                : static_cast<float>(ime);
            const float s = uiScale();
            const float baseY = uiOffset().y + gKbLift;  // un-lifted offset
            for (const auto& item : hits_.items()) {  // last frame's hit map
                if (item.first != fieldId) continue;
                const float top = baseY + item.second.y * s;
                const float bottom = top + item.second.h * s;
                const float kbTop = static_cast<float>(GetScreenHeight()) - imeScreen;
                const float margin = 16.0f * s;
                const float need = bottom + margin - kbTop;
                const float noGap = (baseY + kDesignH * s) - kbTop;
                const float keepOnScreen = top - margin;
                target = std::clamp(need, 0.0f,
                                    std::max(0.0f, std::min(noGap, keepOnScreen)));
                break;
            }
        }
        gKbLift += (target - gKbLift) * std::min(1.0f, dt * 14.0f);
        if (std::abs(gKbLift - target) < 0.5f) gKbLift = target;
    }
    updateSafeInsets();
    android::setKeepScreenOn(scene_ == Scene::Gameplay);
#endif

    // Every key queued this frame: the legacy shortcuts and the focus
    // navigation share the list (text fields read GetCharPressed instead).
    std::vector<int> keys;
    for (int k; (k = GetKeyPressed()) != 0;) keys.push_back(k);
    auto anyKey = [&keys](int k) {
        return std::find(keys.begin(), keys.end(), k) != keys.end();
    };
    if (anyKey(KEY_ESCAPE)) {
        resetSettingsModal_ = false;
        resetStatsModal_ = false;
        mpOpen_ = false;
    }
    if (scene_ == Scene::HowTo || scene_ == Scene::Stats || scene_ == Scene::Settings) {
        float& sc = scene_ == Scene::HowTo ? howtoScroll_
                    : scene_ == Scene::Stats ? statsScroll_
                                             : settingsScroll_;
        float mx = scene_ == Scene::HowTo ? howtoMax_
                   : scene_ == Scene::Stats ? statsMax_
                                            : settingsMax_;
        sc = std::clamp(sc - GetMouseWheelMove() * 64.0f, 0.0f, mx);
        if (anyKey(KEY_DOWN) || anyKey(KEY_PAGE_DOWN)) {
            sc = std::clamp(sc + 64.0f, 0.0f, mx);
        } else if (anyKey(KEY_UP) || anyKey(KEY_PAGE_UP)) {
            sc = std::clamp(sc - 64.0f, 0.0f, mx);
        }
    }
    updateCoach();
    updateFocus(dt, keys);
}

// The coach flag is client-local (no host protocol change), a relative path
// like settings.json: the working directory on desktop, the app's internal
// data dir on Android (chdir in init).
namespace {
constexpr const char* kCoachFlagFile = "tutorial_seen";
}

void App::loadCoachFlag() {
    std::error_code ec;
    coachSaved_ = std::filesystem::exists(kCoachFlagFile, ec);
    coachSeen_ = coachSaved_;
}

void App::saveCoachFlag() {
    if (coachSaved_) return;
    std::ofstream out(kCoachFlagFile, std::ios::trunc);
    if (out << "1\n") coachSaved_ = true;
}

// Per-frame coach bookkeeping: persist the "seen" flag, switch the coach on
// for a brand-new player's first game, end it with the round or when leaving,
// and ask the host for one suggested card per discard turn.
void App::updateCoach() {
    if (coachSeen_) saveCoachFlag();
    const bool inGame = scene_ == Scene::Gameplay;
    if (inGame) coachSawGameplay_ = true;
    if (!coachActive_ && inGame && !coachSeen_ && stats_.rounds == 0) {
        coachActive_ = true;  // first game ever (How To Play can also request it)
        coachSeen_ = true;
    }
    const bool over = state_.phase == Phase::RoundOver ||
                      state_.phase == Phase::MatchOver || state_.matchOver ||
                      state_.roundWinner >= 0;
    if (coachActive_ && ((coachSawGameplay_ && !inGame) || over)) {
        coachActive_ = false;  // the coached game ended or was left
        coachTip_ = CoachTip{};
    }
    if (!inGame) coachSawGameplay_ = false;
    if (!coachActive_) return;
    coachTip_ = coachTip(state_);
    // One suggested card per discard turn. Skip the tail of the turn: past the
    // idle timeout the host's AI finishes it, and a hint racing that end would
    // come back as a "no hint right now" error toast.
    if (coachTip_.wantsHint && state_.hintIndex < 0 && !state_.spectating() &&
        state_.turnElapsed < kHumanTurnTimeout - 2.0f) {
        const std::string key = std::to_string(state_.roundNo) + ":" +
                                std::to_string(state_.currentSeat) + ":" +
                                std::to_string(state_.hand.size()) + ":" +
                                std::to_string(state_.discardPile.size());
        if (key != coachHintKey_) {
            coachHintKey_ = key;
            Command cmd;
            cmd.type = "hint";
            cmd.seat = state_.localSeat;
            sendCommand(cmd);
        }
    }
}

void App::saveSettings() {
    settingsStore_.save(settings_);
}

// Refresh the layout safe insets from Android (physical px -> design px via
// the current uniform scale; DashPatti renders straight to the screen, so
// uiScale() is exactly the physical-per-design factor 10 Mahra derives
// from JNI displaySize). No-op on desktop (insets stay zero).
void App::updateSafeInsets() {
    insetsT_ -= 1.0f / 60.0f;  // called once per update() (~60 Hz)
    if (insetsT_ > 0.0f) return;
    insetsT_ = 0.5f;
#ifdef PLATFORM_ANDROID
    int px[4] = {0, 0, 0, 0};
    if (android::safeInsets(px[0], px[1], px[2], px[3])) {
        const float s = uiScale();
        if (s > 0.0f)
            layout::safeInsets() =
                layout::SafeInsets{px[0] / s, px[1] / s, px[2] / s, px[3] / s};
    }
#endif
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
        case Scene::Join: drawJoin(); break;
    }

    // Keyboard/gamepad focus ring: the focused item of this frame's hit map
    // (10 Mahra #6).  Never registered as a hit itself.
    if (focusActive_ && focusIndex_ >= 0 &&
        focusIndex_ < static_cast<int>(hits_.items().size())) {
        const px::Rect& r = hits_.items()[static_cast<std::size_t>(focusIndex_)].second;
        const float pad = 3.0f;
        px::roundedOutline(Rectangle{r.x - pad, r.y - pad, r.w + 2.0f * pad, r.h + 2.0f * pad},
                           12.0f, 3.0f, px::goldHi());
        px::roundedOutline(
            Rectangle{r.x - pad - 3.0f, r.y - pad - 3.0f, r.w + 2.0f * pad + 6.0f,
                      r.h + 2.0f * pad + 6.0f},
            14.0f, 1.5f, Color{px::gold().r, px::gold().g, px::gold().b, 130});
    }

    // Toast (Settings/Stats feedback): pill at bottom centre, fading out.
    {
        float now = static_cast<float>(GetTime());
        if (!toastText_.empty() && now < toastUntil_) {
            float fade = std::clamp((toastUntil_ - now) / 0.25f, 0.0f, 1.0f);
            // sits above the footer line (footer text starts at y 684)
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
        } else {
            // A press on empty space drops the text fields, so the Android
            // keyboard closes (10 Mahra blurs on any non-field press).
            if (nameFocus_ || aiNameFocus_ >= 0) commitNames();
            joinFocus_ = false;
            if (scene_ == Scene::Gameplay) {
                int card = px::handHitTest(state_.hand.size(), state_.selected, mouse);
                if (card >= 0) {
                    std::vector<px::HandSlot> slots =
                        px::handSlots(state_.hand.size(), state_.selected);
                    const px::HandSlot& slot = slots[static_cast<size_t>(card)];
                    dragOffset_ =
                        Vector2{slot.topLeft.x + 50.0f - mouse.x, slot.topLeft.y + 71.0f - mouse.y};
                    dragStart_ = mouse;
                    dragIndex_ = card;
                    dragCard_ = state_.hand[static_cast<size_t>(card)];
                    dragMoved_ = false;
                    dragActive_ = true;
                }
            }
        }
    }
    if (dragActive_) {
        // Look the card up again: the hand can change under a held card
        // (turn timeout, new deal).
        dragIndex_ = state_.indexOf(dragCard_);
        const float dx = mouse.x - dragStart_.x;
        const float dy = mouse.y - dragStart_.y;
        if (dx * dx + dy * dy > 64.0f) dragMoved_ = true;
        // Over the hand, the other cards make room for the dragged one.
        if (dragIndex_ >= 0 && dragMoved_ && mouse.y >= 520.0f) {
            const int to = px::handDropIndex(state_.hand.size(), mouse.x + dragOffset_.x);
            state_.moveCard(dragIndex_, to);
            dragIndex_ = to;
        }
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            if (!dragMoved_) onCardClick(dragIndex_);
            else if (mouse.y < 520.0f) discardCard(dragIndex_);
        }
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT) || dragIndex_ < 0) {
            dragActive_ = false;
            dragIndex_ = -1;
        }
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
        splashTipSeed_ = static_cast<int>(static_cast<long long>(GetTime() * 1000.0)) % kTipCount;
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
                       kTipCount;
    const std::string tip = i18n::t("tip_short") + ": " + tipText(tipIdx);
    centered(tip.c_str(), 555.0f, 17,
             Color{px::cream().r, px::cream().g, px::cream().b, A(205)});

    if (splashClock_ > 1.0f) {
        const float breathe = 0.8f + 0.2f * std::sin(splashClock_ * 3.0f);
        centered("Click to skip", 620.0f, 15,
                 Color{px::gold().r, px::gold().g, px::gold().b, A(235 * breathe)});
    }

    i18n::drawRaw("v1.0 - 10 Patti", layout::canvasLeft() + 32, 686, 13,
                  Color{px::cream().r, px::cream().g, px::cream().b, A(150)});
    i18n::drawRaw("Powered by raylib",
                  layout::canvasRight() - 32 - i18n::widthRaw("Powered by raylib", 13), 686, 13,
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
    // While a sheet is up the screen behind it must not light up under the cursor.
    const bool covered = mpOpen_ || resumeOpen_;
    auto hovered = [&](Rectangle r) { return !covered && CheckCollisionPointRec(mouse, r); };

    // ---- drifting suit ghosts behind everything (.suit-bg, 26s alternate) --
    drawSuitGhost("\xe2\x99\xa0", layout::canvasLeft() - 30.0f, 45.0f, 360.0f, 0.0f);  // spade, top left
    {
        float w = i18n::widthRaw("\xe2\x99\xa5", 360);
        drawSuitGhost("\xe2\x99\xa5", layout::canvasRight() + 30.0f - w,
                      720.0f - 35.0f - 360.0f, 360.0f, 13.0f);
    }

    // ---- header: player chip (left) and coin chip (right) open the profile --
    {
        const float chipRight = layout::canvasRight() - 24.0f - layout::safeInsets().right;
        float chipX = drawCoinChip(stats_.coins, chipRight, 22.0f, 35.0f, 17);
        hits_.add("btn-profile", px::Rect{chipX, 22.0f, chipRight - chipX, 35.0f});

        // vertically centred on the coin chip (centre y = 39.5)
        const Rectangle pc = drawPlayerChip(settings_.playerName, stats_.matchWins,
                                            layout::canvasLeft() + 24.0f + layout::safeInsets().left,
                                            16.5f, mouse,
                                            !covered);
        hits_.add("btn-profile", px::Rect{pc.x, pc.y, pc.width, pc.height});
    }

    // ---- game log toggle (10 Mahra #19) -------------------------------
    // A small "Log" button under the coin chip opens the collected public
    // match events (deal, discard, declare, round_over, match_over).
    if (!gameLogOpen_) {
        px::button(hits_, "btn-log",
                   px::Rect{layout::canvasRight() - 24.0f - 110.0f, 70.0f, 110.0f, 34.0f},
                   i18n::t("log"), true, 20);
    }

    // ---- Continue strip animation -------------------------------------------
    // With a save present the hero glides up to open a lane for the strip
    // between the fan's pure-run underline and PLAY; without one the layout
    // is exactly the original.
    {
        const float target = resumePending_ ? 1.0f : 0.0f;
        const float dtSlide = std::min(GetFrameTime(), 0.05f);
        resumeSlide_ += (target - resumeSlide_) * (1.0f - std::exp(-dtSlide * 9.0f));
        if (std::fabs(target - resumeSlide_) < 0.003f) resumeSlide_ = target;
    }
    const float lift = -40.0f * smooth01(resumeSlide_);

    // ---- vertical rhythm -----------------------------------------------------
    const float kickerTop = 64.0f + lift;
    const float titleTop = 84.0f + lift;
    const float subTop = 184.0f + lift;
    const float taglineTop = 226.0f + lift;
    const float fanBottom = 392.0f + lift;  // bottom edge of the centre cards
    const float playTop = 452.0f;
    const float playW = 520.0f, playH = 78.0f;
    const float mpTop = 542.0f;   // multiplayer sits with PLAY: it is a way to play
    const float mpH = 54.0f;
    const float rowTop = 610.0f;  // utilities last, quieter
    const float rowH = 52.0f;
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

    // ---- Continue strip: a saved match, one tap from where you left off -------
    if (resumeSlide_ > 0.01f) {
        const float a = resumeSlide_;
        auto A = [&](int v) { return static_cast<unsigned char>(std::clamp(v * a, 0.0f, 255.0f)); };
        Rectangle r{left, 407.0f + (1.0f - a) * 8.0f, playW, 36.0f};
        const bool hot = a > 0.95f && hovered(r);
        const float press = hot && mouseDown ? 1.5f : 0.0f;
        Rectangle face{r.x, r.y + press, r.width, r.height};
        px::rounded(face, 12.0f, hot ? Color{26, 76, 72, A(240)} : Color{10, 34, 33, A(225)});
        px::roundedOutline(face, 12.0f, 1.5f,
                           hot ? Color{goldHi.r, goldHi.g, goldHi.b, A(255)}
                               : Color{gold.r, gold.g, gold.b, A(210)});
        const float cy = face.y + face.height * 0.5f;

        // play badge
        const Vector2 bc{face.x + 24.0f, cy};
        DrawCircleV(bc, 11.0f, Color{gold.r, gold.g, gold.b, A(hot ? 255 : 235)});
        DrawTriangle(Vector2{bc.x - 3.5f, bc.y - 5.5f}, Vector2{bc.x - 3.5f, bc.y + 5.5f},
                     Vector2{bc.x + 6.0f, bc.y}, Color{ink.r, ink.g, ink.b, A(255)});

        // label
        const std::string label = i18n::t("home_continue");
        const int ls = 17;
        i18n::drawRaw(label, face.x + 46.0f, cy - ls * 0.58f - (hasNonAscii(label) ? 2.0f : 0.0f),
                      ls, hot ? Color{goldHi.r, goldHi.g, goldHi.b, A(255)}
                              : Color{cream.r, cream.g, cream.b, A(250)});

        // round pips (filled = played, ring = the round you're in) + "Round 3/4"
        const int total = resumeInfo_.roundsTotal;
        const int done = resumeInfo_.roundEnded ? resumeInfo_.round : resumeInfo_.round - 1;
        const float pipD = 9.0f, pipGap = 8.0f;
        const float pipsW = static_cast<float>(total) * pipD + static_cast<float>(total - 1) * pipGap;
        const float pip0 = face.x + face.width - 18.0f - pipsW;
        for (int i = 0; i < total; ++i) {
            const Vector2 pc{pip0 + static_cast<float>(i) * (pipD + pipGap) + pipD * 0.5f, cy};
            if (i < done) {
                DrawCircleV(pc, pipD * 0.5f, Color{gold.r, gold.g, gold.b, A(255)});
            } else if (i == done) {
                DrawRing(pc, 2.4f, pipD * 0.5f + 0.4f, 0.0f, 360.0f, 24,
                         Color{goldHi.r, goldHi.g, goldHi.b, A(255)});
            } else {
                DrawRing(pc, pipD * 0.5f - 1.2f, pipD * 0.5f, 0.0f, 360.0f, 24,
                         Color{gold.r, gold.g, gold.b, A(120)});
            }
        }
        const std::string rt = i18n::t("game_round") + " " + std::to_string(resumeInfo_.round) +
                               "/" + std::to_string(total);
        const int rs = 15;
        i18n::drawRaw(rt, pip0 - 14.0f - i18n::widthRaw(rt, rs),
                      cy - rs * 0.58f - (hasNonAscii(rt) ? 2.0f : 0.0f), rs,
                      Color{cream.r, cream.g, cream.b, A(190)});
        hits_.add("btn-resume-home", px::Rect{r.x, r.y, r.width, r.height});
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

    // ---- multiplayer: second play path, gold-edged so it reads above the row --
    {
        Rectangle r{left, mpTop, playW, mpH};
        bool hot = hovered(r);
        float press = hot && mouseDown ? 1.5f : 0.0f;
        Rectangle face{r.x, r.y + press, r.width, r.height};
        px::rounded(Rectangle{r.x + 3.0f, r.y + 5.0f, r.width - 6.0f, r.height}, 14.0f,
                    Color{0, 0, 0, 60});
        px::rounded(face, 14.0f, hot ? Color{22, 66, 62, 235} : Color{10, 34, 33, 210});
        px::roundedOutline(face, 14.0f, 1.5f,
                           hot ? goldHi : Color{gold.r, gold.g, gold.b, 200});
        const std::string label = i18n::t("mpTitle");
        const std::string sub = i18n::t("mp_sub");
        const int ls = 20, ss = 15;
        const float iconW = 30.0f, iconGap = 12.0f, subGap = 14.0f;
        float total = iconW + iconGap + i18n::widthRaw(label, ls) + subGap +
                      i18n::widthRaw(sub, ss);
        float x0 = r.x + (r.width - total) * 0.5f;
        float cy = face.y + face.height * 0.5f;
        Color ic = hot ? goldHi : gold;
        // two seated players: heads over shoulders
        for (int k = 0; k < 2; ++k) {
            float px0 = x0 + 8.0f + static_cast<float>(k) * 14.0f;
            DrawCircleV(Vector2{px0, cy - 5.0f}, 4.5f, ic);
            DrawCircleSector(Vector2{px0, cy + 10.0f}, 8.5f, 180.0f, 360.0f, 16, ic);
        }
        float pen = x0 + iconW + iconGap;
        i18n::drawRaw(label, pen, cy - ls * 0.58f, ls, hot ? goldHi : cream);
        pen += i18n::widthRaw(label, ls) + subGap;
        i18n::drawRaw(sub, pen, cy - ss * 0.55f, ss, Color{cream.r, cream.g, cream.b, 150});
        hits_.add("btn-multi", px::Rect{r.x, r.y, r.width, r.height});
    }

    // ---- footer: version (left), tip of the day (centre), credit (right) ----
    {
        Color dim{cream.r, cream.g, cream.b, 130};
        const int fs = 14;
        const float inset = 24.0f;
        const float yBase = 684.0f;
        const float leftEdge = layout::canvasLeft() + inset + layout::safeInsets().left;
        const float rightEdge = layout::canvasRight() - inset - layout::safeInsets().right;

        const std::string ver = "v0.1.0";
        i18n::drawRaw(ver, leftEdge, yBase, fs, dim);

        const std::string head = "\xc2\xa9 2026 \xc2\xb7 ";
        const std::string tail = i18n::t("home_footer");
        const float creditW = i18n::widthRaw(head, fs) + i18n::widthRaw(tail, fs);
        float pen = rightEdge - creditW;
        i18n::drawRaw(head, pen, yBase, fs, dim);
        pen += i18n::widthRaw(head, fs);
        i18n::drawRaw(tail, pen, yBase - 2.0f, fs, dim);  // atlas Devanagari sits ~2px low

        // tip of the day: [diamond] LABEL | tip, centred between the corners
        const std::string tipLabel = i18n::t("tip_label");
        std::string tip = tipText(tipOfDay_);
        // the centred tip may use as much width as fits clear of both corners
        const float halfRoom = std::min(640.0f - (leftEdge + i18n::widthRaw(ver, fs) + 24.0f),
                                        (rightEdge - creditW - 24.0f) - 640.0f);
        const float maxW = 2.0f * halfRoom;
        const float chrome = 8.0f + 8.0f + 12.0f + 1.0f + 12.0f;  // diamond, gaps, hairline
        int ts = 15;
        while (ts > 13 && chrome + i18n::widthRaw(tipLabel, ts) + i18n::widthRaw(tip, ts) > maxW) --ts;
        tip = fitText(tip, ts, std::max(40.0f, maxW - chrome - i18n::widthRaw(tipLabel, ts)));
        const float labelW = i18n::widthRaw(tipLabel, ts);
        const float tipW = i18n::widthRaw(tip, ts);
        float tx = 640.0f - (chrome + labelW + tipW) * 0.5f;
        const float cyTip = yBase + ts * 0.5f + 1.0f;
        DrawPoly(Vector2{tx + 4.0f, cyTip}, 4, 4.6f, 0.0f, Color{gold.r, gold.g, gold.b, 230});
        tx += 16.0f;
        i18n::drawRaw(tipLabel, tx, yBase - (hasNonAscii(tipLabel) ? 2.0f : 0.0f), ts,
                      Color{gold.r, gold.g, gold.b, 230});
        tx += labelW + 12.0f;
        DrawRectangleRec(Rectangle{tx, cyTip - 7.0f, 1.0f, 14.0f},
                         Color{gold.r, gold.g, gold.b, 90});
        tx += 13.0f;
        i18n::drawRaw(tip, tx, yBase - (hasNonAscii(tip) ? 2.0f : 0.0f), ts,
                      Color{cream.r, cream.g, cream.b, 185});
    }

    // ---- multiplayer overlay -------------------------------------------------
    // Same sheet language as drawConfirmModal: deep-teal gradient card, hairline
    // gold edge, left-aligned title. Each way in is one tappable tile carrying
    // its own hint, so nothing floats between buttons. Pops in over 180 ms.
    if (mpOpen_) {
        const float t = smooth01((now - mpOpenAt_) / 0.18f);
        const Rectangle canvas = layout::canvasRect();
        DrawRectangleRec(canvas, Color{3, 10, 10, static_cast<unsigned char>(205.0f * t)});
        hits_.add("btn-mp-back", px::Rect{canvas.x, canvas.y, canvas.width, canvas.height});  // backdrop closes (under sheet)

        struct MpItem {
            const char* id;
            const char* labelKey;
            const char* hintKey;
            int icon;  // 0 wifi broadcast, 1 bluetooth, 2 join arrow
        };
        std::vector<MpItem> items;
        items.push_back({"btn-host", "host", "hintHost", 0});
#ifdef PLATFORM_ANDROID
        items.push_back({"btn-bt-host", "btHost", "hintBt", 1});
#endif
        items.push_back({"btn-join-open", "join", "hintJoin", 2});

        const float pad = 32.0f, tileH = 76.0f, tileGap = 12.0f, backH = 50.0f;
        const float sw = 600.0f;
        const float n = static_cast<float>(items.size());
        const float sh = 102.0f + n * tileH + (n - 1.0f) * tileGap + 22.0f + backH + 28.0f;
        const float sx = (1280.0f - sw) * 0.5f;
        const float sy = (720.0f - sh) * 0.5f + (1.0f - t) * 16.0f;
        const Vector2 m = uiMouse();
        const bool down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);

        Rectangle sheet{sx, sy, sw, sh};
        px::rounded(Rectangle{sx + 6.0f, sy + 14.0f, sw - 12.0f, sh}, 22.0f, Color{0, 0, 0, 90});
        gradientRounded(sheet, 20.0f, Color{20, 68, 65, 255}, Color{16, 58, 56, 255},
                        Color{9, 38, 39, 255});
        px::roundedOutline(sheet, 20.0f, 1.0f, goldDark);
        DrawRectangleRec(Rectangle{sx + 20.0f, sy + 1.0f, sw - 40.0f, 1.0f},
                         Color{255, 255, 255, 28});  // top sheen

        // header
        drawTrackedLeft(i18n::t("mpTitle"), sx + pad, sy + 26.0f, 28, gold, 0.5f);
#ifdef PLATFORM_ANDROID
        const char* sheetSub = "mp_sheet_sub_bt";
#else
        const char* sheetSub = "mp_sheet_sub";
#endif
        i18n::drawRaw(i18n::t(sheetSub), sx + pad, sy + 58.0f, 15,
                      Color{cream.r, cream.g, cream.b, 160});
        DrawRectangleRec(Rectangle{sx + pad, sy + 86.0f, sw - 2.0f * pad, 1.0f},
                         Color{gold.r, gold.g, gold.b, 60});

        auto drawMpIcon = [&](int kind, Vector2 c, Color col) {
            if (kind == 0) {  // a source dot radiating two arcs upward
                DrawCircleV(Vector2{c.x, c.y + 6.0f}, 3.2f, col);
                DrawRing(Vector2{c.x, c.y + 6.0f}, 7.5f, 9.8f, 225.0f, 315.0f, 16, col);
                DrawRing(Vector2{c.x, c.y + 6.0f}, 13.0f, 15.3f, 225.0f, 315.0f, 20, col);
            } else if (kind == 1) {  // the bluetooth rune from line segments
                const float w = 2.4f;
                Vector2 top{c.x, c.y - 12.0f}, bot{c.x, c.y + 12.0f};
                Vector2 ur{c.x + 7.0f, c.y - 6.0f}, lr{c.x + 7.0f, c.y + 6.0f};
                DrawLineEx(top, bot, w, col);
                DrawLineEx(top, ur, w, col);
                DrawLineEx(ur, Vector2{c.x - 7.0f, c.y + 6.0f}, w, col);
                DrawLineEx(bot, lr, w, col);
                DrawLineEx(lr, Vector2{c.x - 7.0f, c.y - 6.0f}, w, col);
            } else {  // arrow entering a table edge
                const float w = 2.6f;
                DrawLineEx(Vector2{c.x - 11.0f, c.y}, Vector2{c.x + 4.0f, c.y}, w, col);
                DrawLineEx(Vector2{c.x - 2.0f, c.y - 6.0f}, Vector2{c.x + 4.5f, c.y + 0.5f}, w, col);
                DrawLineEx(Vector2{c.x - 2.0f, c.y + 6.0f}, Vector2{c.x + 4.5f, c.y - 0.5f}, w, col);
                DrawLineEx(Vector2{c.x + 10.0f, c.y - 11.0f}, Vector2{c.x + 10.0f, c.y + 11.0f}, w, col);
            }
        };

        float y = sy + 102.0f;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const MpItem& it = items[i];
            const bool primary = i == 0;  // hosting is the usual first step
            Rectangle r{sx + pad, y, sw - 2.0f * pad, tileH};
            bool hot = t >= 1.0f && CheckCollisionPointRec(m, r);
            float press = hot && down ? 1.5f : 0.0f;
            Rectangle face{r.x, r.y + press, r.width, r.height};
            if (primary) {
                px::rounded(Rectangle{r.x + 3.0f, r.y + 6.0f, r.width - 6.0f, r.height}, 14.0f,
                            Color{0, 0, 0, static_cast<unsigned char>(hot ? 110 : 75)});
                gradientRounded(face, 14.0f, hot ? px::mix(goldHi, WHITE, 0.15f) : goldHi,
                                hot ? px::mix(gold, goldHi, 0.35f) : gold, goldDark);
                px::roundedOutline(face, 14.0f, 1.0f, hot ? WHITE : goldHi);
            } else {
                px::rounded(face, 14.0f, hot ? Color{26, 76, 72, 255} : Color{8, 30, 30, 200});
                px::roundedOutline(face, 14.0f, 1.0f,
                                   hot ? goldHi : Color{gold.r, gold.g, gold.b, 120});
            }
            const Color fg = primary ? ink : (hot ? goldHi : cream);
            const Color dim = primary ? Color{ink.r, ink.g, ink.b, 170}
                                      : Color{cream.r, cream.g, cream.b, 150};
            // icon badge
            Vector2 ic{face.x + 22.0f + 24.0f, face.y + tileH * 0.5f};
            DrawCircleV(ic, 24.0f, primary ? Color{ink.r, ink.g, ink.b, 30}
                                           : Color{gold.r, gold.g, gold.b, 30});
            drawMpIcon(it.icon, ic, primary ? ink : (hot ? goldHi : gold));
            // text block
            const float tx = face.x + 88.0f;
            i18n::drawRaw(i18n::t(it.labelKey), tx, face.y + 14.0f, 21, fg);
            i18n::drawRaw(i18n::t(it.hintKey), tx, face.y + 45.0f, 15, dim);
            // chevron
            {
                const float cx = face.x + face.width - 26.0f, cy = face.y + tileH * 0.5f;
                Color cc = primary ? ink : (hot ? goldHi : Color{gold.r, gold.g, gold.b, 170});
                float nudge = hot ? 3.0f : 0.0f;
                DrawLineEx(Vector2{cx - 4.0f + nudge, cy - 8.0f}, Vector2{cx + 3.0f + nudge, cy}, 2.4f, cc);
                DrawLineEx(Vector2{cx + 3.0f + nudge, cy}, Vector2{cx - 4.0f + nudge, cy + 8.0f}, 2.4f, cc);
            }
            hits_.add(it.id, px::Rect{r.x, r.y, r.width, r.height});
            y += tileH + tileGap;
        }

        // quiet ghost Back, matching the confirm sheet's cancel
        {
            Rectangle b{sx + pad, y - tileGap + 22.0f, sw - 2.0f * pad, backH};
            bool hot = t >= 1.0f && CheckCollisionPointRec(m, b);
            px::rounded(b, 14.0f, hot ? Color{18, 58, 56, 220} : Color{5, 20, 20, 150});
            px::roundedOutline(b, 14.0f, 1.0f,
                               hot ? goldHi : Color{gold.r, gold.g, gold.b, 90});
            drawCentered(i18n::t("back"), b.x + b.width * 0.5f, b.y + 15.0f, 17,
                         hot ? goldHi : Color{cream.r, cream.g, cream.b, 210});
            hits_.add("btn-mp-back", px::Rect{b.x, b.y, b.width, b.height});
        }
    }

    // ---- the resume prompt (10 Mahra #15) -------------------------------
    if (resumeOpen_) drawResumeModal();
    // ---- the game log modal (10 Mahra #19) -----------------------------
    if (gameLogOpen_) drawGameLogModal();
}

// ------------------------------------------------------- shared chrome --

void App::drawScreenHeader(const char* titleKey, bool showChip, bool centerTitle) {
    Color gold = px::gold();
    Color cream = px::cream();
    // Round back button (44px), hover-lit; vertically aligned with the coin chip.
    // Inset by the gesture-bar/notch safe area on Android (layout.hpp).
    const layout::SafeInsets insets = layout::safeInsets();
    const Vector2 c{layout::canvasLeft() + 60.0f + insets.left, 40.0f};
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
        drawTrackedLeft(i18n::t(titleKey), layout::canvasLeft() + 98.0f, c.y - 16.0f, 26, gold, 0.5f);
    }
    if (showChip) {
        const float chipRight = layout::canvasRight() - 24.0f - insets.right;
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
    const Rectangle canvas = layout::canvasRect();
    DrawRectangleRec(canvas, Color{3, 10, 10, 184});
    // The backdrop shares the cancel id: clicking outside dismisses the sheet.
    hits_.add(cancelId, px::Rect{canvas.x, canvas.y, canvas.width, canvas.height});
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
    drawSuitGhost("\xe2\x99\xa6", layout::canvasLeft() - 26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 0.0f);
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

    // Two columns so everything fits on one screen: players and appearance on
    // the left, game and sound on the right. column() picks which one the
    // helpers below draw into.
    const float leftX = 68.0f, rightX = 652.0f, panelW = 560.0f;
    const float padX = 22.0f;
    float panelX = leftX;
    float ctrlRight = panelX + panelW - padX;
    auto column = [&](float x) {
        panelX = x;
        ctrlRight = x + panelW - padX;
    };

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
            widths[i] = i18n::widthRaw(labels[i], static_cast<int>(ls)) + 28.0f;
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
    const float top = 126.0f;
    const float groupGap = 16.0f;

    // ---- left: your name, then the computer seats' names --------------------
    const float nameRowH = 64.0f;
    float y = top;
    panel(y, nameRowH * 4.0f);
    rowLabels(y, nameRowH, "set_name_label", "set_name_sub");
    drawTextField("btn-name", px::Rect{ctrlRight - 270.0f, y + 9.0f, 270.0f, 46.0f},
                  i18n::t("set_name_ph"), nameText_, nameFocus_);
    if (nameFocus_ && handleTextFieldKeys(nameText_, 16))
        commitNames();  // Done on the IME: persist and close the keyboard
    for (int k = 0; k < 3; ++k) {
        const float ry = y + static_cast<float>(k + 1) * nameRowH;
        divider(ry);
        if (k == 0) {
            rowLabels(ry, nameRowH, "set_ainames_label", "set_ainames_sub");
        } else {
            const std::string lab = "AI " + std::to_string(k + 1);
            i18n::drawRaw(lab, panelX + padX, ry + nameRowH * 0.5f - 11.0f, 18, cream);
        }
        bool focus = aiNameFocus_ == k;
        drawTextField("btn-ai" + std::to_string(k + 1),
                      px::Rect{ctrlRight - 270.0f, ry + 9.0f, 270.0f, 46.0f},
                      "AI " + std::to_string(k + 1), aiNameText_[static_cast<size_t>(k)],
                      focus);
        if (focus && handleTextFieldKeys(aiNameText_[static_cast<size_t>(k)], 16))
            commitNames();
    }
    y += nameRowH * 4.0f + groupGap;

    // ---- left: language and theme -------------------------------------------
    const float rowH = 84.0f;
    const float lookH = 82.0f;
    panel(y, lookH * 2.0f);
    rowLabels(y, lookH, "set_lang_label", "set_lang_sub");
    {
        const std::string labels[2] = {
            "EN", "\xe0\xa4\xa8\xe0\xa5\x87\xe0\xa4\xaa\xe0\xa4\xbe\xe0\xa4\xb2\xe0\xa5\x80"};
        const bool sel[2] = {i18n::lang() == i18n::Lang::En, i18n::lang() == i18n::Lang::Ne};
        const char* ids[2] = {"btn-language-en", "btn-language-ne"};
        segmented(y, lookH, 2, labels, sel, ids);
    }
    divider(y + lookH);
    rowLabels(y + lookH, lookH, "set_theme_label", "set_theme_sub");
    {
        const std::string labels[3] = {i18n::t("set_theme_classic"),
                                       i18n::t("set_theme_midnight"),
                                       i18n::t("set_theme_crimson")};
        const bool sel[3] = {settings_.theme == 0, settings_.theme == 1,
                             settings_.theme == 2};
        const char* ids[3] = {"btn-theme-0", "btn-theme-1", "btn-theme-2"};
        segmented(y + lookH, lookH, 3, labels, sel, ids);
    }

    // ---- right: game (stake + speed + AI level) -----------------------------
    column(rightX);
    y = top;
    const float stakeH = 100.0f, gameRowH = 76.0f;
    panel(y, stakeH + 2.0f * gameRowH);
    rowLabels(y, stakeH, "stake", "set_stake_sub");
    {
        // stake slider: 100..1000 step 50, saved on release
        const float boxW = 200.0f, boxX = ctrlRight - boxW;
        std::string val = coinText(settings_.stake) + " \xe2\x82\xa8";
        float vw = i18n::widthRaw(val, 20);
        i18n::drawRaw(val, ctrlRight - vw, y + 24.0f, 20, goldHi);
        float trackY = y + 62.0f;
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
        rowLabels(ry, gameRowH, "set_speed_label", "set_speed_sub");
        const std::string labels[3] = {i18n::t("set_slow"), i18n::t("set_normal"),
                                       i18n::t("set_fast")};
        const bool sel[3] = {settings_.speed < 0.75f,
                             settings_.speed >= 0.75f && settings_.speed <= 1.25f,
                             settings_.speed > 1.25f};
        const char* ids[3] = {"btn-speed-slow", "btn-speed-normal", "btn-speed-fast"};
        segmented(ry, gameRowH, 3, labels, sel, ids);
    }
    divider(y + stakeH + gameRowH);
    {
        // AI difficulty for every computer seat (moved here from the lobby)
        float ry = y + stakeH + gameRowH;
        i18n::drawRaw(i18n::t("lobby_ai"), panelX + padX, ry + gameRowH * 0.5f - 11.0f, 18, cream);
        const std::string labels[2] = {i18n::t("ai_default"), i18n::t("ai_montecarlo")};
        const bool sel[2] = {settings_.aiLevel != 1, settings_.aiLevel == 1};
        const char* ids[2] = {"btn-ailevel-0", "btn-ailevel-1"};
        segmented(ry, gameRowH, 2, labels, sel, ids);
    }
    y += stakeH + 2.0f * gameRowH + groupGap;

    // ---- right: sound (volume sliders, 0..100, saved on release) ----------
    panel(y, rowH * 2.0f);
    {
        auto volumeSlider = [&](float ry, int& value, bool& drag, const char* id) {
            const float boxW = 200.0f, boxX = ctrlRight - boxW;
            const std::string val = std::to_string(value) + "%";
            const float vw = i18n::widthRaw(val, 20);
            i18n::drawRaw(val, ctrlRight - vw, ry + 6.0f, 20, goldHi);
            const float trackY = ry + 30.0f;
            const Vector2 m = mouse;
            const bool inside = !modal && m.x >= boxX - 8.0f && m.x <= boxX + boxW + 8.0f &&
                                m.y >= trackY - 12.0f && m.y <= trackY + 16.0f;
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && inside) drag = true;
            if (drag) {
                // Following the pointer even off the thin track is the point:
                // a drag that drifts vertically keeps sliding.
                const float p = std::clamp((m.x - boxX) / boxW, 0.0f, 1.0f);
                const int v = static_cast<int>(std::lround(p * 100.0f));
                if (v != value) {
                    value = v;
                    sound::setSfxVolume(settings_.sfx / 100.0f);
                    sound::setMusicVolume(settings_.music / 100.0f);
                }
                if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                    drag = false;
                    saveSettings();
                    showToast(i18n::t("set_saved"));
                }
            }
            const float prop = value / 100.0f;
            px::rounded(Rectangle{boxX, trackY, boxW, 6.0f}, 3.0f, Color{243, 232, 207, 34});
            for (int k = 0; k <= 4; ++k) {
                const float tx = boxX + boxW * static_cast<float>(k) / 4.0f;
                DrawRectangleRec(Rectangle{tx - 0.5f, trackY + 11.0f, 1.0f, 4.0f},
                                 Color{cream.r, cream.g, cream.b, 60});
            }
            if (prop > 0.0f) px::rounded(Rectangle{boxX, trackY, boxW * prop, 6.0f}, 3.0f, gold);
            const float thumbX = boxX + boxW * prop;
            const bool thumbHot = inside || drag;
            const float tr = thumbHot ? 12.5f : 11.0f;
            const Vector2 tc{thumbX, trackY + 3.0f};
            DrawCircleV(Vector2{tc.x, tc.y + 2.0f}, tr, Color{0, 0, 0, 80});
            DrawCircleV(tc, tr, goldHi);
            DrawCircleV(tc, 4.0f, px::goldDark());
            const Color endTone{cream.r, cream.g, cream.b, 110};
            i18n::drawRaw("0", boxX, trackY + 17.0f, 12, endTone);
            const float ew = i18n::widthRaw("100", 12);
            i18n::drawRaw("100", boxX + boxW - ew, trackY + 17.0f, 12, endTone);
            // The percentage label is the mute toggle (keyboard/click); the
            // track below stays a pure drag so the two never fight.
            hits_.add(id, px::Rect{ctrlRight - 90.0f, ry + 1.0f, 90.0f, 22.0f});
        };
        rowLabels(y, rowH, "music", "set_music_sub");
        volumeSlider(y + 12.0f, settings_.music, musicDrag_, "btn-music");
        divider(y + rowH);
        rowLabels(y + rowH, rowH, "sfx", "set_sfx_sub");
        volumeSlider(y + rowH + 12.0f, settings_.sfx, sfxDrag_, "btn-sfx");
    }
    y += rowH * 2.0f + 34.0f;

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
    drawSuitGhost("\xe2\x99\xa3", layout::canvasRight() + 26.0f - i18n::widthRaw("\xe2\x99\xa3", 300),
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
        int kind = 0;          // 0 draw, 1 won, 2 lost
        int historyIdx = -1;   // index into stats_.history (expansion toggle)
        std::vector<int> roundWinners;
    };
    std::vector<RowData> rows;
    for (int idx = static_cast<int>(stats_.history.size()) - 1; idx >= 0; --idx) {
        const MatchRecord& r = stats_.history[static_cast<size_t>(idx)];
        RowData rd;
        rd.historyIdx = idx;
        rd.roundWinners = r.roundWinners;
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
    // A clicked row expands to show its round-by-round winners (10 Mahra #5).
    const int expandedIdx = (expandedStatsIdx_ >= 0 &&
                             expandedStatsIdx_ < static_cast<int>(stats_.history.size()))
                                ? expandedStatsIdx_
                                : -1;
    const float detailH = 52.0f;
    auto blockH = [&](const RowData& rd) {
        return rowH + (rd.historyIdx == expandedIdx && !rd.roundWinners.empty() ? detailH : 0.0f);
    };
    float tableH = emptyH;
    if (!rows.empty()) {
        tableH = headerRowH;
        for (const RowData& rd : rows) tableH += blockH(rd);
    }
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
        static const char kSeatDots[4] = {'S', 'W', 'N', 'E'};
        const Color seatCols[4] = {gold, good, bad, cream};
        size_t rowCount = rows.size();
        float cursorY = tableY + headerRowH;
        for (size_t i = 0; i < rowCount; ++i) {
            const RowData& rd = rows[i];
            const float ry = cursorY;
            const float bh = blockH(rd);
            const bool expanded = rd.historyIdx == expandedIdx && !rd.roundWinners.empty();
            if (i + 1 < rowCount) {
                DrawRectangleRec(Rectangle{boxX + cellPad, ry + bh,
                                           boxW - 2.0f * cellPad, 1.0f},
                                 Color{gold.r, gold.g, gold.b, 28});
            }
            if (!rd.roundWinners.empty()) {
                const Vector2 tc{boxX + 11.0f, ry + rowH * 0.5f};
                if (expanded) {
                    DrawTriangle(Vector2{tc.x - 5.0f, tc.y - 3.0f}, Vector2{tc.x + 5.0f, tc.y - 3.0f},
                                 Vector2{tc.x, tc.y + 4.0f}, gold);
                } else {
                    DrawTriangle(Vector2{tc.x - 3.0f, tc.y - 5.0f}, Vector2{tc.x - 3.0f, tc.y + 5.0f},
                                 Vector2{tc.x + 4.0f, tc.y}, dimCream);
                }
                if (ry + bh > view.y && ry < view.y + view.height)
                    hits_.add("btn-statrow-" + std::to_string(rd.historyIdx),
                              px::Rect{boxX, ry, boxW, bh});
            }
            float ty = ry + 13.0f;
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

            if (expanded) {
                // Round-by-round winners: R1..R4 captions, one seat dot each
                // (the letter is the seat initial, S/W/N/E in seat order).
                const float dy = ry + rowH;
                DrawRectangleRec(Rectangle{boxX + cellPad, dy,
                                           boxW - 2.0f * cellPad, 1.0f},
                                 Color{gold.r, gold.g, gold.b, 28});
                const std::string label = i18n::t("st_round_winners");
                i18n::drawRaw(label, colX(0), dy + 19.0f, 14, dimCream);
                float ix = colX(0) + i18n::widthRaw(label, 14) + 28.0f;
                const int rounds = std::min<int>(static_cast<int>(rd.roundWinners.size()), 4);
                for (int r = 0; r < rounds; ++r) {
                    const int seat = rd.roundWinners[static_cast<size_t>(r)] & 3;
                    const std::string cap = "R" + numberText(r + 1);
                    i18n::drawRaw(cap, ix, dy + 19.0f, 13, dimCream);
                    ix += i18n::widthRaw(cap, 13) + 8.0f;
                    const Vector2 dot{ix + 10.0f, dy + detailH * 0.5f};
                    DrawCircleV(dot, 10.0f, seatCols[seat]);
                    DrawCircleLines(static_cast<int>(dot.x), static_cast<int>(dot.y), 10.0f, gold);
                    drawCentered(std::string(1, kSeatDots[seat]), dot.x, dot.y - 7.0f, 13,
                                 px::ink());
                    ix += 20.0f + 24.0f;
                }
            }
            cursorY += bh;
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
    drawSuitGhost("\xe2\x99\xa0", layout::canvasLeft() - 26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 5.0f);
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
    drawSuitGhost("\xe2\x99\xa5", layout::canvasLeft() - 26.0f, 43.0f, 300.0f, 0.0f);
    {
        float w = i18n::widthRaw("\xe2\x99\xa0", 300);
        drawSuitGhost("\xe2\x99\xa0", layout::canvasRight() + 26.0f - w, 720.0f - 29.0f - 300.0f, 300.0f, 14.0f);
    }
    drawScreenHeader("howto_title", false, true);   // centred, like Settings/Stats

    Color gold = px::gold();
    Color cream = px::cream();
    Color paraTone = cream;  // full-opacity cream: body copy reads clearly on the felt

    // 936 wide, still centred: leaves a gutter right of the cards for the scrollbar
    const Rectangle view{172.0f, 88.0f, 936.0f, 592.0f};
    const float cardX = 184.0f, cardW = 912.0f, inX = 216.0f, inW = 848.0f;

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
    const float headH = 74.0f;  // badge row + divider + margin
    float ruleH[6];
    ruleH[0] = headH + paraH("howto_r1_p") + 18.0f +
               layoutExamples(ex1, inX, 0.0f, inW, false) + 10.0f;
    ruleH[1] = headH + paraH("howto_r2_p") + 18.0f;
    ruleH[2] = headH + paraH("howto_r3_p") + 10.0f +
               layoutExamples(ex3, inX, inX, inW, false) + 10.0f + callH("howto_r3_call") +
               10.0f;
    ruleH[3] = headH + paraH("howto_r4_p1") + 6.0f + paraH("howto_r4_p2") + 10.0f +
               layoutExamples(ex4, inX, 0.0f, inW, false) + 10.0f + callH("howto_r4_call") +
               10.0f;
    ruleH[4] = headH + paraH("howto_r5_p") + 18.0f;
    ruleH[5] = headH + paraH("howto_r6_p") + 8.0f + tableH + 10.0f;

    float relY[6];
    float cursor = 4.0f;
    for (int i = 0; i < 6; ++i) {
        relY[i] = cursor;
        ruleH[i] += 8.0f;  // breathing room under the content
        cursor += ruleH[i] + 16.0f;
    }
    // A coached game can be replayed any time (it also runs by itself in a
    // brand-new player's first game).
    const float coachBtnH = 54.0f;
    const float coachBtnRel = cursor + 4.0f;
    float contentH = coachBtnRel + coachBtnH + 10.0f;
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
        px::rounded(Rectangle{card.x + 3.0f, card.y + 6.0f, card.width - 6.0f, card.height}, 18.0f,
                    Color{0, 0, 0, 65});
        px::rounded(card, 18.0f, Color{5, 22, 22, 215});
        px::roundedOutline(card, 18.0f, 1.0f, Color{gold.r, gold.g, gold.b, 80});
        // rule number in a gold badge beside the heading
        const Vector2 badge{inX + 20.0f, cy + 32.0f};
        DrawCircleV(badge, 20.0f, gold);
        DrawRing(badge, 22.0f, 23.5f, 0.0f, 360.0f, 40, Color{gold.r, gold.g, gold.b, 90});
        float numW = i18n::widthRaw(kNums[i], 24);
        i18n::drawRaw(kNums[i], badge.x - numW * 0.5f, badge.y - 14.0f, 24, px::ink());
        i18n::drawRaw(i18n::t(kHeadKeys[i]), inX + 58.0f, cy + 19.0f, 24, px::goldHi());
        DrawRectangleRec(Rectangle{inX, cy + 62.0f, inW, 1.0f},
                         Color{gold.r, gold.g, gold.b, 45});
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
    {   // coached game replay
        Rectangle b{inX, view.y + coachBtnRel - howtoScroll_, inW, coachBtnH};
        const bool visible = b.y + b.height > view.y && b.y < view.y + view.height;
        px::rounded(Rectangle{b.x + 2.0f, b.y + 4.0f, b.width - 4.0f, b.height}, 14.0f,
                    Color{0, 0, 0, 70});
        px::rounded(b, 14.0f, px::gold());
        px::roundedOutline(b, 14.0f, 1.0f, px::goldHi());
        const std::string label = i18n::t("howto_coach");
        i18n::drawRaw(label, b.x + (b.width - i18n::widthRaw(label, 22)) * 0.5f,
                      b.y + 15.0f, 22, px::ink());
        if (visible) hits_.add("btn-howto-coach", px::Rect{b.x, b.y, b.width, b.height});
    }
    EndScissorMode();
    drawScrollbar(view, howtoScroll_, contentH, true);
}

// ----------------------------------------------------------------- lobby --

// ---------------------------------------------------------- lobby chrome --
// Shared by the local, host and joined lobbies so both match the local Lobby /
// Settings look: soft-shadowed dark panels with a hairline gold edge, a
// segmented track for choices, numbered seat badges instead of bare dots.

namespace {

void lobbyPanel(Rectangle r) {
    const Color gold = px::gold();
    px::rounded(Rectangle{r.x + 2.0f, r.y + 5.0f, r.width - 4.0f, r.height}, 16.0f,
                Color{0, 0, 0, 55});
    px::rounded(r, 16.0f, Color{5, 22, 22, 175});
    px::roundedOutline(r, 16.0f, 1.0f, Color{gold.r, gold.g, gold.b, 90});
}

// Small all-caps section label, e.g. "PLAYERS".
void lobbyCaption(const std::string& text, float x, float y) {
    const Color cream = px::cream();
    drawTrackedLeft(upperAscii(text), x, y, 14, Color{cream.r, cream.g, cream.b, 140}, 1.5f);
}

struct SeatRow {
    std::string label;
    bool occupied = false;
    bool you = false;
    std::string tag;  // small pill after the name: "HOST", "AI", or empty
    int wallet = -1;  // -1 = unknown
};

// Seat list inside an already-drawn panel. Returns nothing; rows are 44px.
void drawSeatRows(const std::vector<SeatRow>& rows, float x, float y, float w) {
    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const Color ink = px::ink();
    const Color ok = px::ok();
    const float rowH = 44.0f;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const SeatRow& r = rows[i];
        const float ry = y + static_cast<float>(i) * rowH;
        const float cy = ry + rowH * 0.5f;
        if (i > 0)
            DrawRectangleRec(Rectangle{x, ry, w, 1.0f}, Color{gold.r, gold.g, gold.b, 32});

        // numbered seat badge: green when taken, a dashed-looking ring when open
        const Vector2 bc{x + 15.0f, cy};
        const std::string num = numberText(static_cast<int>(i) + 1);
        if (r.occupied) {
            DrawCircleV(bc, 14.0f, r.you ? goldHi : ok);
            drawCentered(num, bc.x, cy - 9.0f, 15, ink);
        } else {
            for (int k = 0; k < 12; ++k) {
                float a0 = static_cast<float>(k) * 30.0f;
                DrawRing(bc, 12.5f, 14.0f, a0, a0 + 17.0f, 6,
                         Color{cream.r, cream.g, cream.b, 90});
            }
            drawCentered(num, bc.x, cy - 9.0f, 15, Color{cream.r, cream.g, cream.b, 110});
        }

        const int ls = 18;
        const Color fg = r.you ? goldHi
                       : r.occupied ? cream
                                    : Color{cream.r, cream.g, cream.b, 130};
        float pen = x + 44.0f;
        const float ty = cy - ls * 0.62f + (hasNonAscii(r.label) ? 2.0f : 0.0f);
        i18n::drawRaw(r.label, pen, ty, ls, fg);
        pen += i18n::widthRaw(r.label, ls) + 10.0f;

        if (!r.tag.empty()) {  // small gold tag instead of " · HOST" glued to the name
            const std::string& tag = r.tag;
            const float tw = i18n::widthRaw(tag, 11);
            Rectangle pill{pen, cy - 10.0f, tw + 14.0f, 20.0f};
            px::rounded(pill, 10.0f, Color{gold.r, gold.g, gold.b, 45});
            px::roundedOutline(pill, 10.0f, 1.0f, Color{gold.r, gold.g, gold.b, 150});
            i18n::drawRaw(tag, pill.x + 7.0f, pill.y + 3.0f, 11, goldHi);
        }

        if (r.wallet >= 0) {
            const std::string wt = coinText(r.wallet) + " \xe2\x82\xa8";
            i18n::drawRaw(wt, x + w - i18n::widthRaw(wt, 16), cy - 10.0f, 16,
                          Color{cream.r, cream.g, cream.b, 170});
        }
    }
}

// Pulsing status dot + text, used for "Hosting on this device" and the
// joined lobby's waiting / reconnecting line.
float drawStatusLine(const std::string& text, float x, float y, int size, Color dotColor,
                     Color textColor) {
    const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(GetTime()) * 3.0f);
    const Vector2 c{x + 5.0f, y + static_cast<float>(size) * 0.55f};
    DrawCircleV(c, 9.0f * pulse,
                Color{dotColor.r, dotColor.g, dotColor.b,
                      static_cast<unsigned char>(70.0f * (1.0f - pulse) + 10.0f)});
    DrawCircleV(c, 5.0f, dotColor);
    i18n::drawRaw(text, x + 18.0f, y, size, textColor);
    return 18.0f + i18n::widthRaw(text, size);
}

// ---- in-game sheets (declare / round over / leave) --------------------------
// Same language as the Home multiplayer sheet and drawConfirmModal: a dark
// backdrop, a deep-teal gradient card with a hairline gold edge.

void drawSheet(Rectangle sheet) {
    DrawRectangleRec(layout::canvasRect(), Color{3, 10, 10, 190});
    px::rounded(Rectangle{sheet.x + 6.0f, sheet.y + 14.0f, sheet.width - 12.0f, sheet.height},
                22.0f, Color{0, 0, 0, 90});
    gradientRounded(sheet, 20.0f, Color{20, 68, 65, 255}, Color{16, 58, 56, 255},
                    Color{9, 38, 39, 255});
    px::roundedOutline(sheet, 20.0f, 1.0f, px::goldDark());
    DrawRectangleRec(Rectangle{sheet.x + 20.0f, sheet.y + 1.0f, sheet.width - 40.0f, 1.0f},
                     Color{255, 255, 255, 28});
}

// kind: 0 primary (gold), 1 ghost (outline), 2 danger (wine outline)
void sheetButton(px::HitMap& hits, const std::string& id, Rectangle b,
                 const std::string& label, int kind) {
    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const bool h = CheckCollisionPointRec(uiMouse(), b);
    const bool down = h && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    Rectangle face{b.x, b.y + (down ? 1.5f : 0.0f), b.width, b.height};
    Color fg = cream;
    if (kind == 0) {
        px::rounded(Rectangle{b.x + 3.0f, b.y + 6.0f, b.width - 6.0f, b.height}, 14.0f,
                    Color{0, 0, 0, static_cast<unsigned char>(h ? 110 : 80)});
        gradientRounded(face, 14.0f, h ? px::mix(goldHi, WHITE, 0.18f) : goldHi,
                        h ? px::mix(gold, goldHi, 0.35f) : gold, px::goldDark());
        px::roundedOutline(face, 14.0f, 1.0f, h ? WHITE : goldHi);
        fg = px::ink();
    } else if (kind == 1) {
        px::rounded(face, 14.0f, h ? Color{18, 58, 56, 230} : Color{5, 20, 20, 160});
        px::roundedOutline(face, 14.0f, 1.0f, h ? goldHi : Color{gold.r, gold.g, gold.b, 130});
        fg = h ? goldHi : Color{cream.r, cream.g, cream.b, 220};
    } else {
        px::rounded(face, 14.0f, h ? Color{90, 26, 20, 170} : Color{60, 18, 14, 115});
        px::roundedOutline(face, 14.0f, 1.0f, Color{201, 106, 90, 255});
        fg = Color{241, 185, 171, 255};
    }
    const int ls = 18;
    drawCentered(label, face.x + face.width * 0.5f,
                 face.y + (face.height - static_cast<float>(ls)) * 0.5f - 2.0f +
                     (hasNonAscii(label) ? 2.0f : 0.0f),
                 ls, fg);
    hits.add(id, px::Rect{b.x, b.y, b.width, b.height});
}

}  // namespace

// Lobby in the Settings style: centred header (the header owns Back), grouped
// panels (table size, stake), one big gold Start button. AI level is not
// offered here; every computer seat keeps its default level.
void App::drawLobby() {
    if (mode_ == NetMode::Host) { drawLobbyHost(); return; }
    if (mode_ == NetMode::JoinTcp || mode_ == NetMode::JoinBt) { drawLobbyJoin(); return; }
    drawSuitGhost("\xe2\x99\xa6", layout::canvasLeft() - 26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 0.0f);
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
    y += rowH + groupGap;

    // ---- who you're playing: the same seat list as the network lobbies -------
    {
        std::vector<SeatRow> rows;
        for (int s = 0; s < lobbySeats_; ++s) {
            SeatRow r;
            r.occupied = true;
            r.you = s == 0;
            if (s == 0) {
                r.label = settings_.playerName.empty() ? i18n::t("seatYou") : settings_.playerName;
                r.wallet = stats_.coins;
            } else {
                r.label = aiSeatLabel(s);  // the edited AI name, else the seat label
                r.tag = "AI";
            }
            rows.push_back(r);
        }
        const float headH = 46.0f;
        const float panelH = headH + static_cast<float>(lobbySeats_) * 44.0f + 10.0f;
        lobbyPanel(Rectangle{panelX, y, panelW, panelH});
        lobbyCaption(i18n::t("players"), panelX + padX, y + 18.0f);
        drawSeatRows(rows, panelX + padX, y + headH, panelW - 2.0f * padX);
        y += panelH + 22.0f;
    }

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


// Host lobby (10 Mahra's Host screen merged into the Lobby, DashPatti
// colours): table size, then one connection card (address, QR, copy, live
// hosting status), then the seats. Start always works: AI fills open seats.
void App::drawLobbyHost() {
    drawSuitGhost("\xe2\x99\xa6", layout::canvasLeft() - 26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 0.0f);
    drawScreenHeader("lobby_title", false, true);

    const LobbySnap snap = host_ ? host_->snapshot() : LobbySnap{};
    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color goldDark = px::goldDark();
    const Color cream = px::cream();
    const Color ink = px::ink();
    const Color dim{cream.r, cream.g, cream.b, 150};
    const Color ok = px::ok();
    const Vector2 mouse = uiMouse();
    const bool mouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    auto hot = [&](Rectangle r) { return CheckCollisionPointRec(mouse, r); };

    const float panelX = 320.0f, panelW = 640.0f, padX = 26.0f;
    const float ctrlRight = panelX + panelW - padX;
    const float gap = 14.0f;
    float y = 104.0f;

    // ---- table size: same segmented track as the local lobby ---------------
    {
        const float rowH = 64.0f;
        lobbyPanel(Rectangle{panelX, y, panelW, rowH});
        const std::string lt = i18n::t("lobby_table");
        i18n::drawRaw(lt, panelX + padX, y + rowH * 0.5f - 20.0f * 0.62f, 20, cream);

        const float segW = 64.0f, ch = 44.0f, pad = 4.0f;
        const float total = 3.0f * segW + 2.0f * pad;
        Rectangle track{ctrlRight - total, y + (rowH - ch) * 0.5f, total, ch};
        px::rounded(track, ch * 0.5f, Color{0, 0, 0, 80});
        px::roundedOutline(track, ch * 0.5f, 1.0f, Color{gold.r, gold.g, gold.b, 110});
        const char* ids[3] = {"btn-table-2", "btn-table-3", "btn-table-4"};
        for (int i = 0; i < 3; ++i) {
            Rectangle seg{track.x + pad + static_cast<float>(i) * segW, track.y + pad, segW,
                          ch - 2.0f * pad};
            const std::string lbl = numberText(i + 2);
            const float ty = seg.y + (seg.height - 18.0f) * 0.5f - 2.0f;
            if (lobbySeats_ - 2 == i) {
                gradientRounded(seg, seg.height * 0.5f, goldHi, gold, gold);
                drawCentered(lbl, seg.x + segW * 0.5f, ty, 18, ink);
            } else {
                bool h = hot(seg);
                if (h) px::rounded(seg, seg.height * 0.5f, Color{243, 232, 207, 28});
                drawCentered(lbl, seg.x + segW * 0.5f, ty, 18, h ? goldHi : cream);
            }
            hits_.add(ids[i], px::Rect{seg.x, seg.y, seg.width, seg.height});
        }
        y += rowH + gap;
    }

    // ---- connection card ------------------------------------------------------
    if (!hostUseBt_) {
        const float cardH = 148.0f;
        lobbyPanel(Rectangle{panelX, y, panelW, cardH});
        const float lx = panelX + padX;

        lobbyCaption(i18n::t("hostingOn"), lx, y + 20.0f);
        if (snap.ip.empty()) {
            i18n::drawRaw(i18n::t("noLan"), lx, y + 46.0f, 22, dim);
        } else {
            const std::string addr = snap.ip + ":" + numberText(snap.tcpPort);
            drawTrackedLeft(addr, lx, y + 42.0f, 32, goldHi, 1.0f);
        }

        // bottom row: copy pill + live status (or the port error)
        const float rowY = y + cardH - 22.0f - 36.0f;
        float pen = lx;
        if (!snap.ip.empty()) {
            const std::string cl = i18n::t("copyIp");
            const float iconW = 14.0f, bw = i18n::widthRaw(cl, 15) + iconW + 8.0f + 30.0f;
            Rectangle b{lx, rowY, bw, 36.0f};
            bool h = hot(b);
            Rectangle face{b.x, b.y + (h && mouseDown ? 1.0f : 0.0f), b.width, b.height};
            px::rounded(face, 18.0f, h ? Color{18, 58, 56, 230} : Color{0, 0, 0, 70});
            px::roundedOutline(face, 18.0f, 1.0f,
                               h ? goldHi : Color{gold.r, gold.g, gold.b, 140});
            // two overlapping sheets = copy
            const Color ic = h ? goldHi : gold;
            const float ix = face.x + 15.0f, iy = face.y + 10.0f;
            px::roundedOutline(Rectangle{ix + 4.0f, iy, 10.0f, 13.0f}, 2.0f, 1.5f, ic);
            px::rounded(Rectangle{ix - 1.0f, iy + 3.0f, 12.0f, 15.0f}, 2.5f,
                        h ? Color{18, 58, 56, 255} : Color{6, 24, 24, 255});
            px::roundedOutline(Rectangle{ix, iy + 4.0f, 10.0f, 13.0f}, 2.0f, 1.5f, ic);
            i18n::drawRaw(cl, face.x + 15.0f + iconW + 8.0f, face.y + 9.0f, 15,
                          h ? goldHi : cream);
            hits_.add("btn-copy-ip", px::Rect{b.x, b.y, b.width, b.height});
            pen += bw + 16.0f;
        }
        if (snap.tcpFailed) {
            drawStatusLine(i18n::t("hostPortFailed"), pen, rowY + 9.0f, 15, theme::red(),
                           theme::red());
        } else if (!snap.ip.empty()) {
            drawStatusLine(i18n::t("qrScanToJoin"), pen, rowY + 9.0f, 15, ok, dim);
        }

        // QR on a cream card with a gold rim, vertically centred in the panel
        if (!snap.ip.empty()) {
            const std::string payload = "dashpatti://join?ip=" + snap.ip +
                                        "&port=" + numberText(snap.tcpPort);
            static std::string qrCache;
            static QrCode qr;
            if (qrCache != payload) {
                qrCache = payload;
                encodeQr(payload, qr);
            }
            if (qr.size > 0) {
                const float cardS = 120.0f;
                const float cx0 = ctrlRight - cardS;
                const float cy0 = y + (cardH - cardS) * 0.5f;
                px::rounded(Rectangle{cx0 - 3.0f, cy0 - 3.0f, cardS + 6.0f, cardS + 6.0f},
                            12.0f, Color{gold.r, gold.g, gold.b, 120});
                px::rounded(Rectangle{cx0, cy0, cardS, cardS}, 10.0f, theme::cardFace());
                const float quiet = 2.5f;
                const float cell = cardS / (static_cast<float>(qr.size) + 2.0f * quiet);
                const float ox = cx0 + (cardS - cell * static_cast<float>(qr.size)) * 0.5f;
                const float oy = cy0 + (cardS - cell * static_cast<float>(qr.size)) * 0.5f;
                for (int qy = 0; qy < qr.size; ++qy)
                    for (int qx = 0; qx < qr.size; ++qx)
                        if (qr.dark(qx, qy))
                            DrawRectangleRec(Rectangle{ox + static_cast<float>(qx) * cell,
                                                       oy + static_cast<float>(qy) * cell,
                                                       cell + 0.5f, cell + 0.5f},
                                             theme::cardEdge());
            }
        }
        y += cardH + gap;
    } else {
        const float cardH = 92.0f;
        lobbyPanel(Rectangle{panelX, y, panelW, cardH});
        const float lx = panelX + padX;
        drawStatusLine(i18n::t("btHosting"), lx, y + 20.0f, 21,
                       snap.btFailed ? theme::red() : ok, goldHi);
        i18n::drawRaw(i18n::t(snap.btFailed ? "btUnavailable" : "hintBt"), lx + 18.0f,
                      y + 54.0f, 15, snap.btFailed ? theme::red() : dim);
        y += cardH + gap;
    }

    // ---- seats ----------------------------------------------------------------
    {
        const int rows = std::max(1, snap.seatCount);
        int filled = 0;
        std::vector<SeatRow> seatRows;
        for (int s = 0; s < rows; ++s) {
            const auto su = static_cast<std::size_t>(s);
            SeatRow r;
            r.occupied = s == 0 || (su < snap.occupied.size() && snap.occupied[su] != 0);
            r.you = s == 0;
            if (s == 0) r.tag = "HOST";
            const bool named = su < snap.names.size() && !snap.names[su].empty();
            r.label = named ? snap.names[su]
                            : (s == 0 ? i18n::t("seatYou")
                                      : r.occupied ? i18n::t("seatFriend") : i18n::t("seatOpen"));
            if (su < snap.wallets.size()) r.wallet = snap.wallets[su];
            if (r.occupied) ++filled;
            seatRows.push_back(r);
        }
        const float headH = 46.0f;
        const float listH = static_cast<float>(rows) * 44.0f;
        const float panelH = headH + listH + 10.0f;
        lobbyPanel(Rectangle{panelX, y, panelW, panelH});
        lobbyCaption(i18n::t("players"), panelX + padX, y + 18.0f);
        {
            std::string count = numberText(filled) + " / " + numberText(rows);
            if (snap.spectators > 0)
                count = i18n::t("spectating") + " \xc2\xb7 " + numberText(snap.spectators) +
                        "   " + count;
            i18n::drawRaw(count, ctrlRight - i18n::widthRaw(count, 15), y + 16.0f, 15, dim);
        }
        drawSeatRows(seatRows, panelX + padX, y + headH, panelW - 2.0f * padX);
        y += panelH + 18.0f;
    }

    // ---- start ----------------------------------------------------------------
    {
        Rectangle b{panelX, y, panelW, 60.0f};
        const bool h = hot(b);
        Rectangle face{b.x, b.y + (h && mouseDown ? 2.0f : 0.0f), b.width, b.height};
        px::rounded(Rectangle{b.x + 4.0f, b.y + 7.0f, b.width - 8.0f, b.height}, 16.0f,
                    Color{0, 0, 0, static_cast<unsigned char>(h ? 110 : 80)});
        gradientRounded(face, 16.0f, h ? px::mix(goldHi, WHITE, 0.18f) : goldHi,
                        h ? px::mix(gold, goldHi, 0.35f) : gold, goldDark);
        px::roundedOutline(face, 16.0f, 1.0f, h ? WHITE : goldHi);
        const std::string label = i18n::t("lobby_start");
        const float ty = face.y + (face.height - 24.0f) * 0.5f - 2.0f +
                         (hasNonAscii(label) ? 2.0f : 0.0f);
        drawTrackedCentered(label, 640.0f, ty, 24, ink, 2.0f);
        hits_.add("btn-lobby-start", px::Rect{b.x, b.y, b.width, b.height});
    }
}

// Joined player's waiting lobby: seats from the host broadcast, no Start —
// the host begins the match for everyone.
void App::drawLobbyJoin() {
    drawSuitGhost("\xe2\x99\xa6", layout::canvasLeft() - 26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 0.0f);
    drawScreenHeader("lobby_title", false, true);

    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const Color dim{cream.r, cream.g, cream.b, 150};
    const Vector2 mouse = uiMouse();
    const float panelX = 320.0f, panelW = 640.0f, padX = 26.0f;

    const int rows = std::max(1, remoteSeatCount_ > 0 ? remoteSeatCount_ : state_.seatCount);
    std::vector<SeatRow> seatRows;
    int filled = 0;
    for (int s = 0; s < rows; ++s) {
        const auto su = static_cast<std::size_t>(s);
        SeatRow r;
        r.occupied = su < remoteOccupied_.size() && remoteOccupied_[su] != 0;
        r.you = s == state_.localSeat;
        if (s == 0) r.tag = "HOST";
        const bool named = su < seatNames_.size() && !seatNames_[su].empty();
        r.label = named ? seatNames_[su]
                        : (r.you ? i18n::t("seatYou")
                                 : r.occupied ? i18n::t("seatFriend") : i18n::t("seatOpen"));
        if (r.occupied) ++filled;
        seatRows.push_back(r);
    }

    const float headH = 46.0f;
    const float panelH = headH + static_cast<float>(rows) * 44.0f + 10.0f;
    const float y = 120.0f;
    lobbyPanel(Rectangle{panelX, y, panelW, panelH});
    lobbyCaption(i18n::t("players"), panelX + padX, y + 18.0f);
    {
        const std::string count = numberText(filled) + " / " + numberText(rows);
        i18n::drawRaw(count, panelX + panelW - padX - i18n::widthRaw(count, 15), y + 16.0f, 15,
                      dim);
    }
    drawSeatRows(seatRows, panelX + padX, y + headH, panelW - 2.0f * padX);

    const bool connected =
        mode_ == NetMode::JoinTcp ? (joinTcp_ && joinTcp_->connected())
#ifdef PLATFORM_ANDROID
                                  : (joinBt_ && joinBt_->connected());
#else
                                  : false;
#endif
    float msgY = y + panelH + 28.0f;
    if (state_.spectating()) {
        const std::string sp = i18n::t("spectating");
        const float tw = i18n::widthRaw(sp, 15);
        Rectangle pill{640.0f - (tw + 28.0f) * 0.5f, msgY, tw + 28.0f, 28.0f};
        px::rounded(pill, 14.0f, Color{gold.r, gold.g, gold.b, 40});
        px::roundedOutline(pill, 14.0f, 1.0f, Color{gold.r, gold.g, gold.b, 150});
        i18n::drawRaw(sp, pill.x + 14.0f, pill.y + 6.0f, 15, goldHi);
        msgY += 42.0f;
    }
    {
        const std::string msg = i18n::t(connected ? "lobbyWaitingHost" : "reconnecting");
        const float w = 18.0f + i18n::widthRaw(msg, 17);
        drawStatusLine(msg, 640.0f - w * 0.5f, msgY, 17, connected ? px::ok() : theme::red(),
                       connected ? dim : theme::red());
    }

    // quiet ghost Leave, the same treatment as the modal's Back
    {
        Rectangle b{460.0f, msgY + 44.0f, 360.0f, 50.0f};
        const bool h = CheckCollisionPointRec(mouse, b);
        px::rounded(b, 14.0f, h ? Color{18, 58, 56, 220} : Color{5, 20, 20, 150});
        px::roundedOutline(b, 14.0f, 1.0f, h ? goldHi : Color{gold.r, gold.g, gold.b, 110});
        drawCentered(i18n::t("game_leave"), 640.0f, b.y + 15.0f, 17,
                     h ? goldHi : Color{cream.r, cream.g, cream.b, 210});
        hits_.add("btn-leave-lobby", px::Rect{b.x, b.y, b.width, b.height});
    }
}

// One reusable single-line field: dark rounded box, focus ring, blinking
// caret and (while focused) paste/clear buttons.  The owner feeds typed input
// through handleTextFieldKeys.
void App::drawTextField(const std::string& idPrefix, px::Rect r,
                        const std::string& placeholder, std::string& text, bool& focus,
                        bool compact) {
    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const float now = static_cast<float>(GetTime());
    const Vector2 mouse = uiMouse();
    const Rectangle field{r.x, r.y, r.w, r.h};
    const bool fieldHot = CheckCollisionPointRec(mouse, field);
    const int ts = compact ? 15 : (field.height >= 50.0f ? 24 : 18);
    const float inset = compact ? 10.0f : (field.height >= 50.0f ? 22.0f : 14.0f);

    // inset well: darker fill, faint inner top shadow, soft gold halo on focus
    if (focus)
        px::rounded(Rectangle{field.x - 3.0f, field.y - 3.0f, field.width + 6.0f,
                              field.height + 6.0f},
                    16.0f, Color{gold.r, gold.g, gold.b, 40});
    px::rounded(field, 13.0f, Color{2, 14, 14, 215});
    DrawRectangleRec(Rectangle{field.x + 12.0f, field.y + 1.5f, field.width - 24.0f, 2.0f},
                     Color{0, 0, 0, 70});
    px::roundedOutline(field, 13.0f, focus ? 1.5f : 1.0f,
                       focus ? goldHi
                             : Color{gold.r, gold.g, gold.b,
                                     static_cast<unsigned char>(fieldHot ? 170 : 100)});

    const std::string shown = text.empty() ? placeholder : text;
    const Color shownColor = text.empty() ? Color{cream.r, cream.g, cream.b, 90} : cream;
    const float ty = field.y + field.height * 0.5f - static_cast<float>(ts) * 0.56f;
    if (text.empty()) {
        i18n::drawRaw(shown, field.x + inset, ty, ts, shownColor);
    } else {
        drawTrackedLeft(shown, field.x + inset, ty, ts, shownColor, 0.6f);
    }
    if (focus && static_cast<int>(now * 2.0f) % 2 == 0) {
        const float tw = text.empty() ? 0.0f : trackedWidth(text, ts, 0.6f);
        const float cx = field.x + inset + tw + 2.0f;
        DrawRectangleRec(Rectangle{cx, field.y + field.height * 0.24f, 2.0f,
                                   field.height * 0.52f},
                         goldHi);
    }
    hits_.add(idPrefix + "-field", r);

    // paste / clear: small outlined pills tucked against the right edge
    if (focus && !compact) {
        const float ph = std::min(32.0f, field.height - 16.0f);
        const float py = field.y + (field.height - ph) * 0.5f;
        float right = field.x + field.width - 10.0f;
        if (!text.empty()) {
            Rectangle c{right - ph, py, ph, ph};
            const bool h = CheckCollisionPointRec(mouse, c);
            px::rounded(c, ph * 0.5f, h ? Color{18, 58, 56, 255} : Color{255, 255, 255, 14});
            const Color xc = h ? goldHi : Color{cream.r, cream.g, cream.b, 170};
            const Vector2 cc{c.x + ph * 0.5f, c.y + ph * 0.5f};
            DrawLineEx(Vector2{cc.x - 5.0f, cc.y - 5.0f}, Vector2{cc.x + 5.0f, cc.y + 5.0f}, 2.0f, xc);
            DrawLineEx(Vector2{cc.x - 5.0f, cc.y + 5.0f}, Vector2{cc.x + 5.0f, cc.y - 5.0f}, 2.0f, xc);
            hits_.add(idPrefix + "-clear", px::Rect{c.x, c.y, c.width, c.height});
            right -= ph + 8.0f;
        }
        const std::string pl = i18n::t("paste");
        const float pw = i18n::widthRaw(pl, 14) + 26.0f;
        Rectangle p{right - pw, py, pw, ph};
        const bool h = CheckCollisionPointRec(mouse, p);
        px::rounded(p, ph * 0.5f, h ? Color{18, 58, 56, 255} : Color{0, 0, 0, 60});
        px::roundedOutline(p, ph * 0.5f, 1.0f, h ? goldHi : Color{gold.r, gold.g, gold.b, 140});
        i18n::drawRaw(pl, p.x + 13.0f, p.y + ph * 0.5f - 8.5f + (hasNonAscii(pl) ? 2.0f : 0.0f),
                      14, h ? goldHi : cream);
        hits_.add(idPrefix + "-paste", px::Rect{p.x, p.y, p.width, p.height});
    }
}

bool App::handleTextFieldKeys(std::string& text, std::size_t maxLen) {
    for (int iter = 0; iter < 32; ++iter) {
        const int cp = nextTypedChar();
        if (cp == 0) break;
        if (cp == '\b' || cp == 127) {
            if (!text.empty()) text.pop_back();
        } else if (cp == '\n' || cp == '\r') {
            return true;
        } else if (cp >= 32 && cp < 127 && text.size() < maxLen) {
            text.push_back(static_cast<char>(cp));
        }
    }
    return false;
}

std::string App::aiSeatLabel(int seat) const {
    if (seat > 0) {
        const auto k = static_cast<std::size_t>(seat - 1);
        if (k < settings_.aiNames.size() && !settings_.aiNames[k].empty())
            return settings_.aiNames[k];
    }
    return i18n::t(kSeatKeys[seat & 3]);
}

void App::commitNames() {
    bool changed = false;
    if (nameFocus_) {
        nameFocus_ = false;
        const std::string clean = sanitizePlayerName(nameText_);
        nameText_ = clean;
        if (settings_.playerName != clean) {
            settings_.playerName = clean;
            changed = true;
        }
    }
    if (aiNameFocus_ >= 0) {
        const auto k = static_cast<size_t>(aiNameFocus_);
        aiNameFocus_ = -1;
        aiNameText_[k] = sanitizePlayerName(aiNameText_[k]);
        if (settings_.aiNames.size() <= k) settings_.aiNames.resize(k + 1);
        if (settings_.aiNames[k] != aiNameText_[k]) {
            settings_.aiNames[k] = aiNameText_[k];
            changed = true;
        }
    }
    if (changed) {
        saveSettings();
        showToast(i18n::t("set_saved"));
    }
}

// Join screen (local only — nothing is sent until CONNECT): address field,
// LAN tables from UDP discovery, Bluetooth paired devices (Android), QR scan.
// Same chrome as the lobbies: captioned panels, gold primary, ghost secondary.
void App::drawJoin() {
    drawSuitGhost("\xe2\x99\xa5", layout::canvasLeft() - 26.0f, 720.0f - 43.0f - 300.0f, 300.0f, 13.0f);
    drawScreenHeader("joinTitle", false, true);

    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color goldDark = px::goldDark();
    const Color cream = px::cream();
    const Color ink = px::ink();
    const Color dim{cream.r, cream.g, cream.b, 150};
    const float panelX = 320.0f, panelW = 640.0f, padX = 26.0f;
    const float now = static_cast<float>(GetTime());
    const Vector2 mouse = uiMouse();
    const bool mouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    auto hot = [&](Rectangle r) { return CheckCollisionPointRec(mouse, r); };

    // small rotating arc, for "still looking"
    auto spinner = [&](Vector2 c, float rad, Color col) {
        const float a0 = std::fmod(now * 300.0f, 360.0f);
        DrawRing(c, rad - 2.0f, rad, 0.0f, 360.0f, 24, Color{col.r, col.g, col.b, 40});
        DrawRing(c, rad - 2.0f, rad, a0, a0 + 100.0f, 12, col);
    };

    // one tappable list row: icon badge, title, right-aligned detail, chevron
    auto listRow = [&](const std::string& id, float ry, const std::string& title,
                       const std::string& detail, int icon) {
        Rectangle row{panelX + 10.0f, ry, panelW - 20.0f, 48.0f};
        const bool h = hot(row);
        if (h) px::rounded(row, 12.0f, Color{243, 232, 207, 20});
        const Vector2 bc{row.x + 16.0f + 16.0f, ry + 24.0f};
        DrawCircleV(bc, 16.0f, Color{gold.r, gold.g, gold.b, 32});
        const Color ic = h ? goldHi : gold;
        if (icon == 0) {  // table: a felt oval with two seats
            DrawEllipseLines(static_cast<int>(bc.x), static_cast<int>(bc.y), 8.0f, 5.0f, ic);
            DrawCircleV(Vector2{bc.x - 11.0f, bc.y}, 2.0f, ic);
            DrawCircleV(Vector2{bc.x + 11.0f, bc.y}, 2.0f, ic);
        } else {  // bluetooth rune
            const float w = 1.8f;
            DrawLineEx(Vector2{bc.x, bc.y - 8.0f}, Vector2{bc.x, bc.y + 8.0f}, w, ic);
            DrawLineEx(Vector2{bc.x, bc.y - 8.0f}, Vector2{bc.x + 5.0f, bc.y - 4.0f}, w, ic);
            DrawLineEx(Vector2{bc.x + 5.0f, bc.y - 4.0f}, Vector2{bc.x - 5.0f, bc.y + 4.0f}, w, ic);
            DrawLineEx(Vector2{bc.x, bc.y + 8.0f}, Vector2{bc.x + 5.0f, bc.y + 4.0f}, w, ic);
            DrawLineEx(Vector2{bc.x + 5.0f, bc.y + 4.0f}, Vector2{bc.x - 5.0f, bc.y - 4.0f}, w, ic);
        }
        i18n::drawRaw(title, bc.x + 30.0f,
                      ry + 24.0f - 18.0f * 0.6f + (hasNonAscii(title) ? 2.0f : 0.0f), 18,
                      h ? goldHi : cream);
        const float chevX = row.x + row.width - 22.0f;
        i18n::drawRaw(detail, chevX - 18.0f - i18n::widthRaw(detail, 15), ry + 15.0f, 15, dim);
        const Color cc = h ? goldHi : Color{gold.r, gold.g, gold.b, 150};
        const float n = h ? 2.0f : 0.0f;
        DrawLineEx(Vector2{chevX - 3.0f + n, ry + 17.0f}, Vector2{chevX + 3.0f + n, ry + 24.0f}, 2.0f, cc);
        DrawLineEx(Vector2{chevX + 3.0f + n, ry + 24.0f}, Vector2{chevX - 3.0f + n, ry + 31.0f}, 2.0f, cc);
        hits_.add(id, px::Rect{row.x, row.y, row.width, row.height});
    };

    // ---- address card ----------------------------------------------------------
    float y = 104.0f;
    const float fieldH = 56.0f, btnH = 54.0f;
    const float cardH = 46.0f + fieldH + 14.0f + btnH + 24.0f;
    lobbyPanel(Rectangle{panelX, y, panelW, cardH});
    lobbyCaption(i18n::t("joinAddress"), panelX + padX, y + 20.0f);
    const float fieldY = y + 46.0f;
    drawTextField("btn-join", px::Rect{panelX + padX, fieldY, panelW - 2.0f * padX, fieldH},
                  "192.168.1.4", joinText_, joinFocus_);

    const float btnY = fieldY + fieldH + 14.0f;
    float connectX = panelX + padX, connectW = panelW - 2.0f * padX;
#ifdef PLATFORM_ANDROID
    {  // secondary: scan the host's QR
        const float sw = 210.0f;
        Rectangle b{panelX + padX, btnY, sw, btnH};
        const bool h = hot(b);
        px::rounded(b, 14.0f, h ? Color{18, 58, 56, 230} : Color{0, 0, 0, 60});
        px::roundedOutline(b, 14.0f, 1.0f, h ? goldHi : Color{gold.r, gold.g, gold.b, 140});
        // corner brackets = scanner
        const Color ic = h ? goldHi : gold;
        const std::string sl = i18n::t("joinScan");
        const float tw = i18n::widthRaw(sl, 17);
        const float x0 = b.x + (sw - (18.0f + 10.0f + tw)) * 0.5f, cy = b.y + btnH * 0.5f;
        for (int k = 0; k < 4; ++k) {
            const float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f;
            const Vector2 c{x0 + 9.0f + sx * 9.0f, cy + sy * 9.0f};
            DrawLineEx(c, Vector2{c.x - sx * 5.0f, c.y}, 2.0f, ic);
            DrawLineEx(c, Vector2{c.x, c.y - sy * 5.0f}, 2.0f, ic);
        }
        i18n::drawRaw(sl, x0 + 28.0f, cy - 17.0f * 0.6f, 17, h ? goldHi : cream);
        hits_.add("btn-join-scan", px::Rect{b.x, b.y, b.width, b.height});
        connectX += sw + 12.0f;
        connectW -= sw + 12.0f;
    }
#endif
    {  // primary: connect
        Rectangle b{connectX, btnY, connectW, btnH};
        const bool h = hot(b);
        Rectangle face{b.x, b.y + (h && mouseDown ? 2.0f : 0.0f), b.width, b.height};
        px::rounded(Rectangle{b.x + 3.0f, b.y + 6.0f, b.width - 6.0f, b.height}, 14.0f,
                    Color{0, 0, 0, static_cast<unsigned char>(h ? 110 : 80)});
        gradientRounded(face, 14.0f, h ? px::mix(goldHi, WHITE, 0.18f) : goldHi,
                        h ? px::mix(gold, goldHi, 0.35f) : gold, goldDark);
        px::roundedOutline(face, 14.0f, 1.0f, h ? WHITE : goldHi);
        const std::string cl = i18n::t("joinConnect");
        drawTrackedCentered(cl, b.x + b.width * 0.5f,
                            face.y + (btnH - 21.0f) * 0.5f - 2.0f +
                                (hasNonAscii(cl) ? 2.0f : 0.0f),
                            21, ink, 1.5f);
        hits_.add("btn-join-connect", px::Rect{b.x, b.y, b.width, b.height});
    }
    y += cardH;

    // ---- status (only while there is something to say) ----------------------------
    if (!joinStatus_.empty() || mode_ != NetMode::Local) {
        const std::string msg = !joinStatus_.empty() ? joinStatus_ : i18n::t("joinConnecting");
        const float w = 18.0f + i18n::widthRaw(msg, 16);
        drawStatusLine(msg, 640.0f - w * 0.5f, y + 14.0f, 16,
                       joinStatus_.empty() ? px::ok() : gold,
                       joinStatus_.empty() ? dim : goldHi);
        y += 44.0f;
    } else {
        y += 16.0f;
    }

    // ---- LAN tables ---------------------------------------------------------------
    {
        const std::size_t n = std::min<std::size_t>(joinTables_.size(), 3);
        const float headH = 48.0f;
        const float bodyH = n == 0 ? 56.0f : static_cast<float>(n) * 50.0f + 8.0f;
        lobbyPanel(Rectangle{panelX, y, panelW, headH + bodyH});
        lobbyCaption(i18n::t("tablesTitle"), panelX + padX, y + 20.0f);
        spinner(Vector2{panelX + panelW - padX - 8.0f, y + 27.0f}, 8.0f, gold);
        if (n == 0) {
            const int dots = 1 + static_cast<int>(now * 2.0f) % 3;
            i18n::drawRaw(i18n::t("scanning") + std::string(static_cast<std::size_t>(dots), '.'),
                          panelX + padX, y + headH + 12.0f, 16, dim);
        } else {
            for (std::size_t i = 0; i < n; ++i) {
                const DiscoveredTable& t = joinTables_[i];
                const float ry = y + headH + static_cast<float>(i) * 50.0f;
                if (i > 0)
                    DrawRectangleRec(Rectangle{panelX + padX, ry - 1.0f, panelW - 2.0f * padX, 1.0f},
                                     Color{gold.r, gold.g, gold.b, 32});
                listRow("join-table-" + std::to_string(i), ry,
                        t.name.empty() ? i18n::t("tablesTitle") : t.name,
                        t.host + ":" + numberText(t.port), 0);
            }
        }
        y += headH + bodyH + 14.0f;
    }

#ifdef PLATFORM_ANDROID
    // ---- Bluetooth paired devices ---------------------------------------------------
    {
        const std::size_t n = std::min<std::size_t>(btDevices_.size(), 3);
        const float headH = 48.0f;
        const float bodyH = n == 0 ? 56.0f : static_cast<float>(n) * 50.0f + 8.0f;
        if (y + headH + bodyH <= 712.0f) {
            lobbyPanel(Rectangle{panelX, y, panelW, headH + bodyH});
            lobbyCaption(i18n::t("btDevices"), panelX + padX, y + 20.0f);
            if (n == 0) {
                i18n::drawRaw(i18n::t("btNone"), panelX + padX, y + headH + 12.0f, 16, dim);
            } else {
                for (std::size_t i = 0; i < n; ++i) {
                    const float ry = y + headH + static_cast<float>(i) * 50.0f;
                    if (i > 0)
                        DrawRectangleRec(Rectangle{panelX + padX, ry - 1.0f,
                                                   panelW - 2.0f * padX, 1.0f},
                                         Color{gold.r, gold.g, gold.b, 32});
                    listRow("join-bt-" + std::to_string(i), ry, btDevices_[i].first,
                            btDevices_[i].second, 1);
                }
            }
        }
    }
#endif

    // ---- typed input (desktop keyboard + Android IME queue) -------------------------
    if (joinFocus_ && handleTextFieldKeys(joinText_, 40)) connectJoinText();
}


// --------------------------------------------------------------- gameplay --

void App::drawGameplay() {
    // ---- the mockup table --------------------------------------------
    px::GameplayView view;
    const bool spectating = state_.spectating();
    // Rotation anchor: a spectator (seat -1) has no seat of their own, so
    // seat 0 sits at the bottom and every plate is read from counts.
    const int mine = spectating ? 0 : state_.localSeat;
    const int seatTotal = std::max(1, state_.seatCount);
    auto mineAt = [&](const std::vector<int>& v) {
        return (mine >= 0 && mine < static_cast<int>(v.size()))
                   ? v[static_cast<size_t>(mine)]
                   : 0;
    };
    view.roundNo = state_.roundNo;
    view.roundsTotal = kRoundsPerMatch;
    view.wins = spectating ? 0 : mineAt(state_.roundWins);
    view.stake = state_.stake;
    view.coins = spectating ? stats_.coins : mineAt(state_.coins);
    view.seatCount = state_.seatCount;

    // View slots rotate so the local seat is always at the bottom (slot 0);
    // slot i shows absolute seat (mine + i) % seatCount.
    static const char kAvatars[4] = {'Y', 'W', 'N', 'E'};
    for (int slot = 0; slot < 4; ++slot) {
        const int seat = (mine + slot) % seatTotal;
        px::SeatView& s = view.seats[slot];
        const bool named = seat < static_cast<int>(seatNames_.size()) &&
                           !seatNames_[static_cast<size_t>(seat)].empty();
        s.name = named ? seatNames_[static_cast<size_t>(seat)]
                       : (slot == 0 && !spectating   ? i18n::t("seat_you")
                          : spectating && seat == 0 ? i18n::t("seat_south_plain")
                                                    : i18n::t(kSeatKeys[seat & 3]));
        s.initial = kAvatars[seat & 3];
        s.cards = (slot == 0 && !spectating)
                      ? static_cast<int>(state_.hand.size())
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
    view.spectating = spectating;
    view.turnRemaining =
        (state_.ourTurn() &&
         (state_.phase == Phase::AwaitDraw || state_.phase == Phase::AwaitDiscard))
            ? std::max(0.0f, kHumanTurnTimeout - state_.turnElapsed)
            : -1.0f;
    // A spectator's phase never reaches Await*, but keep the action flags
    // (and their click hits) explicitly off regardless.
    view.canDeclare = !spectating && state_.canDeclare && state_.phase == Phase::AwaitDiscard;
    view.canDraw = !spectating && state_.phase == Phase::AwaitDraw;
    view.canPickDiscard =
        !spectating && state_.phase == Phase::AwaitDraw && !state_.discardPile.empty();
    view.showDeclareHint = state_.canDeclare && !spectating;
    view.canHint = !spectating && state_.ourTurn() && state_.phase == Phase::AwaitDiscard;
    view.hintCard =
        (state_.hintIndex >= 0 && state_.hintIndex < static_cast<int>(state_.hostHand.size()))
            ? state_.indexOf(state_.hostHand[static_cast<size_t>(state_.hintIndex)])
            : -1;
    view.message = state_.message;
    if (coachActive_ && coachTip_.situation != CoachSituation::None) {
        view.coachOn = true;
        view.coachTitle = coachTip_.title;
        view.coachDo = coachTip_.doText;
        view.coachDont = coachTip_.dontText;
        view.coachStats = coachTip_.stats;
    }
    if (dragActive_) {
        Vector2 mouse = uiMouse();
        view.draggingCard = dragIndex_;
        view.dragPos = Vector2{mouse.x + dragOffset_.x, mouse.y + dragOffset_.y};
    }
    if (fly_.active && flyIsDraw_) flyIndex_ = state_.indexOf(flyCard_);  // may be re-arranged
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

    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const Color dim{cream.r, cream.g, cream.b, 150};

    // ---- the declaration sheet ----------------------------------------------
    // Melds side by side, each underlined by a gold bracket; the faltu card
    // stands apart behind a divider. Plan counter + next arrow top right.
    if (showDeclare_ && !state_.plans.empty()) {
        const float sw = 860.0f, sh = 318.0f;
        const Rectangle sheet{(1280.0f - sw) * 0.5f, (720.0f - sh) * 0.5f, sw, sh};
        drawSheet(sheet);
        // A backdrop so focus stays inside the sheet and an outside click
        // closes it.
        hits_.add("btn-declare-cancel",
                  px::Rect{layout::canvasLeft(), 0.0f, layout::canvasRight() - layout::canvasLeft(), 720.0f});
        const float pad = 34.0f;
        drawTrackedLeft(i18n::t("game_declare"), sheet.x + pad, sheet.y + 26.0f, 28, gold, 0.5f);

        // plan counter: "1 / 2" with a round next button
        {
            const std::string cnt = numberText(declarePlan_ + 1) + " / " +
                                    numberText(static_cast<int>(state_.plans.size()));
            const bool several = state_.plans.size() > 1;
            const float right = sheet.x + sw - pad;
            float x = right;
            if (several) {
                const Vector2 c{right - 18.0f, sheet.y + 42.0f};
                const bool h = CheckCollisionPointCircle(uiMouse(), c, 20.0f);
                DrawCircleV(c, 18.0f, h ? Color{18, 58, 56, 255} : Color{5, 20, 20, 160});
                DrawRing(c, 17.0f, 18.0f, 0.0f, 360.0f, 36,
                         h ? goldHi : Color{gold.r, gold.g, gold.b, 130});
                const Color cc = h ? goldHi : cream;
                DrawLineEx(Vector2{c.x - 3.0f, c.y - 7.0f}, Vector2{c.x + 4.0f, c.y}, 2.2f, cc);
                DrawLineEx(Vector2{c.x + 4.0f, c.y}, Vector2{c.x - 3.0f, c.y + 7.0f}, 2.2f, cc);
                hits_.add("btn-declare-next", px::Rect{c.x - 20.0f, c.y - 20.0f, 40.0f, 40.0f});
                x -= 36.0f + 12.0f;
            }
            i18n::drawRaw(cnt, x - i18n::widthRaw(cnt, 16), sheet.y + 33.0f, 16, dim);
        }
        DrawRectangleRec(Rectangle{sheet.x + pad, sheet.y + 76.0f, sw - 2.0f * pad, 1.0f},
                         Color{gold.r, gold.g, gold.b, 60});

        const MeldPlan& plan = state_.plans[static_cast<size_t>(declarePlan_)];
        const MeldGroup* groups[3] = {&plan.four, &plan.threeA, &plan.threeB};
        const float cw = 60.0f, ch = 86.0f, step = 64.0f, groupGap = 28.0f;
        const bool hasFaltu =
            plan.faltu >= 0 && plan.faltu < static_cast<int>(state_.hostHand.size());
        float total = 0.0f;
        for (int g = 0; g < 3; ++g) {
            const float n = static_cast<float>(groups[g]->cards.size());
            if (n > 0.0f) total += (n - 1.0f) * step + cw + groupGap;
        }
        total -= groupGap;
        if (hasFaltu) total += 40.0f + cw;
        float gx = 640.0f - total * 0.5f;
        const float cy = sheet.y + 96.0f + ch * 0.5f;
        for (int g = 0; g < 3; ++g) {
            const std::size_t n = groups[g]->cards.size();
            if (n == 0) continue;
            for (std::size_t i = 0; i < n; ++i) {
                const int idx = groups[g]->cards[i];
                if (idx < 0 || idx >= static_cast<int>(state_.hostHand.size())) continue;
                px::card(Vector2{gx + cw * 0.5f + static_cast<float>(i) * step, cy}, cw, ch,
                         state_.hostHand[static_cast<size_t>(idx)], state_.maalRank);
            }
            const float gw = static_cast<float>(n - 1) * step + cw;
            // bracket under the meld
            const float by = cy + ch * 0.5f + 12.0f;
            const Color bc{gold.r, gold.g, gold.b, 170};
            DrawLineEx(Vector2{gx + 4.0f, by}, Vector2{gx + gw - 4.0f, by}, 2.0f, bc);
            DrawLineEx(Vector2{gx + 4.0f, by - 6.0f}, Vector2{gx + 4.0f, by}, 2.0f, bc);
            DrawLineEx(Vector2{gx + gw - 4.0f, by - 6.0f}, Vector2{gx + gw - 4.0f, by}, 2.0f, bc);
            gx += gw + groupGap;
        }
        if (hasFaltu) {
            gx += 20.0f - groupGap;
            DrawRectangleRec(Rectangle{gx, cy - ch * 0.5f, 1.0f, ch},
                             Color{gold.r, gold.g, gold.b, 70});
            gx += 20.0f;
            px::card(Vector2{gx + cw * 0.5f, cy}, cw, ch,
                     state_.hostHand[static_cast<size_t>(plan.faltu)], state_.maalRank, true);
            drawCentered(i18n::t("game_faltu"), gx + cw * 0.5f, cy + ch * 0.5f + 6.0f, 14, dim);
        }

        const float by = sheet.y + sh - 28.0f - 52.0f;
        const float bw = (sw - 2.0f * pad - 14.0f) * 0.5f;
        sheetButton(hits_, "btn-declare-cancel", Rectangle{sheet.x + pad, by, bw, 52.0f},
                    i18n::t("set_cancel"), 1);
        sheetButton(hits_, "btn-declare-confirm",
                    Rectangle{sheet.x + pad + bw + 14.0f, by, bw, 52.0f},
                    i18n::t("game_declare"), 0);
    }

    // ---- the round over sheet -------------------------------------------------
    // Winner first, then everyone's progress toward the match as pips, the
    // winner's column lit.
    if (state_.phase == Phase::AwaitRoundNext) {
        auto seatName = [&](int seat) {
            const auto su = static_cast<std::size_t>(seat);
            if (su < seatNames_.size() && !seatNames_[su].empty()) return seatNames_[su];
            if (seat == state_.localSeat && !state_.spectating()) return i18n::t("seat_you");
            return i18n::t(kSeatKeys[seat & 3]);
        };
        const int seats = std::clamp(state_.seatCount, 1, 4);
        // The winner's declared cards. Absent after a mid-round rejoin, and
        // then the sheet keeps its compact size.
        const bool showCards = !state_.shownGroups.empty();
        const float cardsH = showCards ? 124.0f : 0.0f;
        const float sw = showCards ? 860.0f : 580.0f, sh = 300.0f + cardsH;
        const Rectangle sheet{(1280.0f - sw) * 0.5f, (720.0f - sh) * 0.5f, sw, sh};
        drawSheet(sheet);
        drawCentered(upperAscii(i18n::t("game_round_over")), 640.0f, sheet.y + 26.0f, 15,
                     Color{cream.r, cream.g, cream.b, 150});
        if (state_.roundWinner >= 0) {
            const std::string w = seatName(state_.roundWinner);
            const bool me = state_.roundWinner == state_.localSeat && !state_.spectating();
            // a small crown over the winner's name
            const float tw = i18n::widthRaw(w, 32);
            const float cx = 640.0f - tw * 0.5f - 26.0f, cy = sheet.y + 72.0f;
            const Color crown = goldHi;
            DrawTriangle(Vector2{cx - 11.0f, cy + 6.0f}, Vector2{cx + 11.0f, cy + 6.0f},
                         Vector2{cx, cy - 8.0f}, crown);
            DrawTriangle(Vector2{cx - 11.0f, cy + 6.0f}, Vector2{cx - 5.0f, cy + 6.0f},
                         Vector2{cx - 11.0f, cy - 6.0f}, crown);
            DrawTriangle(Vector2{cx + 5.0f, cy + 6.0f}, Vector2{cx + 11.0f, cy + 6.0f},
                         Vector2{cx + 11.0f, cy - 6.0f}, crown);
            DrawRectangleRec(Rectangle{cx - 11.0f, cy + 7.0f, 22.0f, 4.0f}, crown);
            drawTrackedCentered(w, 640.0f + 14.0f, sheet.y + 50.0f, 32, me ? goldHi : cream, 1.0f);
        }

        if (showCards) {
            const float cw = 60.0f, ch = 86.0f, step = 64.0f, groupGap = 28.0f;
            float total = -groupGap;
            for (const auto& g : state_.shownGroups)
                if (!g.empty())
                    total += static_cast<float>(g.size() - 1) * step + cw + groupGap;
            if (state_.hasFaltu) total += 40.0f + cw;
            float gx = 640.0f - total * 0.5f;
            const float cy = sheet.y + 108.0f + ch * 0.5f;
            for (const auto& g : state_.shownGroups) {
                if (g.empty()) continue;
                for (std::size_t i = 0; i < g.size(); ++i)
                    px::card(Vector2{gx + cw * 0.5f + static_cast<float>(i) * step, cy}, cw, ch,
                             g[i], state_.maalRank);
                const float gw = static_cast<float>(g.size() - 1) * step + cw;
                // bracket under the meld
                const float ly = cy + ch * 0.5f + 12.0f;
                const Color bc{gold.r, gold.g, gold.b, 170};
                DrawLineEx(Vector2{gx + 4.0f, ly}, Vector2{gx + gw - 4.0f, ly}, 2.0f, bc);
                DrawLineEx(Vector2{gx + 4.0f, ly - 6.0f}, Vector2{gx + 4.0f, ly}, 2.0f, bc);
                DrawLineEx(Vector2{gx + gw - 4.0f, ly - 6.0f}, Vector2{gx + gw - 4.0f, ly}, 2.0f, bc);
                gx += gw + groupGap;
            }
            if (state_.hasFaltu) {
                gx += 20.0f - groupGap;
                DrawRectangleRec(Rectangle{gx, cy - ch * 0.5f, 1.0f, ch},
                                 Color{gold.r, gold.g, gold.b, 70});
                gx += 20.0f;
                px::card(Vector2{gx + cw * 0.5f, cy}, cw, ch, state_.faltu, state_.maalRank, true);
                drawCentered(i18n::t("game_faltu"), gx + cw * 0.5f, cy + ch * 0.5f + 6.0f, 14, dim);
            }
        }

        // progress columns
        {
            const float colW = (sw - 68.0f) / static_cast<float>(seats);
            const float top = sheet.y + 112.0f + cardsH;
            for (int seat = 0; seat < seats; ++seat) {
                const float x = sheet.x + 34.0f + colW * static_cast<float>(seat);
                const bool won = seat == state_.roundWinner;
                Rectangle col{x + 6.0f, top, colW - 12.0f, 74.0f};
                px::rounded(col, 12.0f, won ? Color{gold.r, gold.g, gold.b, 38} : Color{0, 0, 0, 50});
                px::roundedOutline(col, 12.0f, 1.0f,
                                   won ? Color{gold.r, gold.g, gold.b, 170}
                                       : Color{gold.r, gold.g, gold.b, 50});
                const std::string nm = seatName(seat);
                drawCentered(nm, col.x + col.width * 0.5f, col.y + 12.0f, 15,
                             won ? goldHi : cream);
                const int wins = seat < static_cast<int>(state_.roundWins.size())
                                     ? state_.roundWins[static_cast<size_t>(seat)]
                                     : 0;
                const float pr = 7.0f, pg = 8.0f;
                const float pw = static_cast<float>(kWinsToCollect) * 2.0f * pr +
                                 static_cast<float>(kWinsToCollect - 1) * pg;
                float px0 = col.x + (col.width - pw) * 0.5f + pr;
                for (int p = 0; p < kWinsToCollect; ++p) {
                    const Vector2 c{px0, col.y + 52.0f};
                    if (p < wins) {
                        DrawCircleV(c, pr, gold);
                    } else {
                        DrawRing(c, pr - 1.5f, pr, 0.0f, 360.0f, 24,
                                 Color{cream.r, cream.g, cream.b, 90});
                    }
                    px0 += 2.0f * pr + pg;
                }
            }
        }

        const float by = sheet.y + sh - 28.0f - 54.0f;
        if (mode_ == NetMode::Local || mode_ == NetMode::Host) {
            sheetButton(hits_, "btn-nextround", Rectangle{640.0f - 150.0f, by, 300.0f, 54.0f},
                        i18n::t("game_next_round"), 0);
        } else {
            const std::string msg = i18n::t("lobbyWaitingHost");
            const float w = 18.0f + i18n::widthRaw(msg, 16);
            drawStatusLine(msg, 640.0f - w * 0.5f, by + 18.0f, 16, px::ok(), dim);
        }
    }

    // ---- the leave sheet ------------------------------------------------------
    if (leaveModal_) {
        const float sw = 440.0f, sh = 168.0f;
        const Rectangle sheet{(1280.0f - sw) * 0.5f, (720.0f - sh) * 0.5f, sw, sh};
        drawSheet(sheet);
        hits_.add("btn-leave-no",
                  px::Rect{layout::canvasLeft(), 0.0f, layout::canvasRight() - layout::canvasLeft(), 720.0f});
        i18n::drawRaw(i18n::t("game_leave_confirm"), sheet.x + 30.0f, sheet.y + 28.0f, 26, gold);
        const float by = sheet.y + sh - 28.0f - 52.0f;
        const float bw = (sw - 60.0f - 12.0f) * 0.5f;
        sheetButton(hits_, "btn-leave-no", Rectangle{sheet.x + 30.0f, by, bw, 52.0f},
                    i18n::t("set_cancel"), 1);
        sheetButton(hits_, "btn-leave-yes", Rectangle{sheet.x + 30.0f + bw + 12.0f, by, bw, 52.0f},
                    i18n::t("game_leave"), 2);
    }
}

// -------------------------------------------------------------- match over --

void App::drawMatchOver() {
    const Color gold = px::gold();
    const Color goldHi = px::goldHi();
    const Color cream = px::cream();
    const Color dim{cream.r, cream.g, cream.b, 150};

    auto seatName = [&](int seat) {
        const auto su = static_cast<std::size_t>(seat);
        if (su < seatNames_.size() && !seatNames_[su].empty()) return seatNames_[su];
        if (seat == state_.localSeat && !state_.spectating()) return i18n::t("seat_you");
        return i18n::t(kSeatKeys[seat & 3]);
    };

    const float sw = 680.0f, sh = 320.0f, pad = 34.0f;
    const Rectangle sheet{(1280.0f - sw) * 0.5f, (720.0f - sh) * 0.5f, sw, sh};
    drawSheet(sheet);

    drawCentered(upperAscii(i18n::t("game_match_over")), 640.0f, sheet.y + 24.0f, 15, dim);
    if (state_.matchWinners.empty()) {
        drawCentered(i18n::t("game_no_winner"), 640.0f, sheet.y + 66.0f, 28, dim);
    } else {
        drawCentered(upperAscii(i18n::t("game_winner")), 640.0f, sheet.y + 50.0f, 15,
                     Color{gold.r, gold.g, gold.b, 170});
        std::string names;
        bool meWon = false;
        for (std::size_t i = 0; i < state_.matchWinners.size(); ++i) {
            const int seat = state_.matchWinners[i];
            if (i > 0) names += " \xc2\xb7 ";
            names += seatName(seat);
            if (seat == state_.localSeat && !state_.spectating()) meWon = true;
        }
        // a small crown at the left of the winner names, as on the round sheet
        const float tw = i18n::widthRaw(names, 32);
        const float cx = 640.0f - tw * 0.5f - 26.0f, cy = sheet.y + 94.0f;
        DrawTriangle(Vector2{cx - 11.0f, cy + 6.0f}, Vector2{cx + 11.0f, cy + 6.0f},
                     Vector2{cx, cy - 8.0f}, goldHi);
        DrawTriangle(Vector2{cx - 11.0f, cy + 6.0f}, Vector2{cx - 5.0f, cy + 6.0f},
                     Vector2{cx - 11.0f, cy - 6.0f}, goldHi);
        DrawTriangle(Vector2{cx + 5.0f, cy + 6.0f}, Vector2{cx + 11.0f, cy + 6.0f},
                     Vector2{cx + 11.0f, cy - 6.0f}, goldHi);
        DrawRectangleRec(Rectangle{cx - 11.0f, cy + 7.0f, 22.0f, 4.0f}, goldHi);
        drawTrackedCentered(names, 640.0f + 14.0f, sheet.y + 72.0f, 32,
                            meWon ? goldHi : cream, 1.0f);
    }
    DrawRectangleRec(Rectangle{sheet.x + pad, sheet.y + 118.0f, sw - 2.0f * pad, 1.0f},
                     Color{gold.r, gold.g, gold.b, 60});

    const int mine = state_.localSeat;
    int wallet = (mine >= 0 && mine < static_cast<int>(state_.coins.size()))
                     ? state_.coins[static_cast<size_t>(mine)]
                     : stats_.coins;  // spectator: own wallet, untouched by the match
    drawCentered(upperAscii(i18n::t("game_coins")), 640.0f - 150.0f, sheet.y + 140.0f, 13, dim);
    drawCentered(numberText(wallet), 640.0f - 150.0f, sheet.y + 162.0f, 28, goldHi);
    drawCentered(upperAscii(i18n::t("game_points")), 640.0f + 150.0f, sheet.y + 140.0f, 13, dim);
    drawCentered(numberText(stats_.wins), 640.0f + 150.0f, sheet.y + 162.0f, 28, cream);

    const float by = sheet.y + sh - 28.0f - 54.0f;
    const float bw = (sw - 2.0f * pad - 24.0f) / 3.0f;
    const float x0 = sheet.x + pad;
    if (mode_ == NetMode::JoinTcp || mode_ == NetMode::JoinBt) {
        const std::string msg = i18n::t("lobbyWaitingHost");
        const float w = 18.0f + i18n::widthRaw(msg, 15);
        drawStatusLine(msg, x0 + (bw - w) * 0.5f, by + 18.0f, 15, px::ok(), dim);
    } else {
        sheetButton(hits_, "btn-newmatch", Rectangle{x0, by, bw, 54.0f},
                    i18n::t("game_new_match"), 0);
    }
    sheetButton(hits_, "btn-stats", Rectangle{x0 + (bw + 12.0f), by, bw, 54.0f},
                i18n::t("home_stats"), 1);
    sheetButton(hits_, "btn-home", Rectangle{x0 + 2.0f * (bw + 12.0f), by, bw, 54.0f},
                i18n::t("game_home"), 1);
}

// ----------------------------------------------------------------- actions --

// Every transport (local room, host worker, TCP/Bluetooth join) funnels
// the local seat's events here, on the render thread: mirror update,
// sounds, fly animation and stats persistence.
void App::onRoomEvent(const Event& ev) {
    const int me = state_.localSeat;
    const bool wasMyTurn = state_.ourTurn();
    state_.apply(ev);
    // #19: game log — record the public match events (deal, discard,
    // declare, round_over, match_over). Private card draws are not
    // logged, matching "public host events only".
    if (ev.type == "deal") {
        gameLogRound_ = ev.number;
        pushGameLog(logLineFmt("log_deal", ev.number));
    } else if (ev.type == "card_discarded") {
        std::string cardText;
        if (!ev.cards.empty())
            cardText = cardName(Card{ev.cards.front().rank, ev.cards.front().suit});
        pushGameLog(logLineFmt("log_discard", ev.seat, cardText));
    } else if (ev.type == "declared") {
        pushGameLog(logLineFmt("log_declare", ev.seat));
    } else if (ev.type == "round_over") {
        pushGameLog(logLineFmt("log_round", gameLogRound_));
    } else if (ev.type == "match_over") {
        pushGameLog(i18n::t("log_match"));
    }
    if (ev.type == "deal") sound::playVariation("card_deal", 3);
    else if (ev.type == "maal_set") sound::play("trump_picked");
    else if (ev.type == "turn_start") {
        // The room re-emits turn_start while waiting: only react to the
        // moment the turn actually becomes ours.
        if (ev.number == me && !wasMyTurn) {
            sound::play("your_turn");
#ifdef PLATFORM_ANDROID
            android::vibrate(12);
#endif
        }
    }
    else if (ev.type == "card_drawn") sound::playVariation("card_deal", 3);
    else if (ev.type == "card_discarded") sound::playVariation("card_play", 3);
    else if (ev.type == "stock_reshuffled") sound::play("shuffle");
    else if (ev.type == "declared") sound::play("trick_win");
    else if (ev.type == "round_over") {
        if (ev.number >= 0) sound::play(ev.number == me ? "round_win" : "round_lose");
    }
    else if (ev.type == "match_over") {
        if (!ev.seats.empty()) {
            const bool won =
                std::find(ev.seats.begin(), ev.seats.end(), me) != ev.seats.end();
            sound::play(won ? "match_win" : "match_lose");
#ifdef PLATFORM_ANDROID
            if (won) android::vibrate(70);
#endif
        }
    }
    else if (ev.type == "coins") sound::play("ten_captured");
    else if (ev.type == "error") sound::play("error");

    if (ev.type == "match_start") {
        matchOverPending_ = false;
        matchRoundWinners_.clear();
        if (mode_ == NetMode::JoinTcp || mode_ == NetMode::JoinBt)
            walletBeforeMatch_ = stats_.coins;
        scene_ = Scene::Gameplay;
    }
    // The exact round sequence for the Stats history record (10 Mahra #5):
    // a mid-match joiner simply starts collecting from the next round.
    if (ev.type == "round_over" && me >= 0 && ev.number >= 0 &&
        static_cast<int>(matchRoundWinners_.size()) < kRoundsPerMatch)
        matchRoundWinners_.push_back(ev.number);
    if (ev.type == "match_over") {
        scene_ = Scene::MatchOver;
        // A spectator never receives a coins event and must not leave a
        // pending record behind for a later match.
        matchOverPending_ = me >= 0;  // the record is written on the coins event
    }
    if (ev.type == "coins" && me >= 0) {
        // `number` is this seat's final wallet (per-seat coins events).
        stats_.coins = ev.number;
        statsStore_.save(stats_);
        if (matchOverPending_) {
            matchOverPending_ = false;
            stats_.matches += 1;
            stats_.rounds += kRoundsPerMatch;
            const int wins =
                (me >= 0 && me < static_cast<int>(state_.roundWins.size()))
                    ? state_.roundWins[static_cast<size_t>(me)]
                    : 0;
            stats_.wins += wins;
            MatchRecord rec;
            rec.result = state_.matchWinners.empty()
                             ? "none"
                             : (std::find(state_.matchWinners.begin(), state_.matchWinners.end(),
                                          me) != state_.matchWinners.end()
                                    ? "win"
                                    : "lose");
            rec.stake = state_.stake;
            rec.roundWins = wins;
            rec.coins = stats_.coins;
            rec.seats = state_.seatCount;
            rec.tally = state_.roundWins;
            rec.roundWinners = matchRoundWinners_;
            rec.coinsDelta = stats_.coins - walletBeforeMatch_;
            if (rec.coinsDelta > 0) stats_.coinsWon += rec.coinsDelta;
            else stats_.coinsLost += -rec.coinsDelta;
            if (rec.result == "win") stats_.matchWins += 1;
            stats_.bestWins = std::max(stats_.bestWins, wins);
            stats_.history.push_back(rec);
            if (stats_.history.size() > 20) stats_.history.erase(stats_.history.begin());
            statsStore_.save(stats_);
        }
    }
    if (ev.type == "card_drawn" && ev.seat == me && !ev.cards.empty() && !state_.hand.empty()) {
        // the new card flies from the stock into the fan
        flyIndex_ = static_cast<int>(state_.hand.size()) - 1;  // appended at the right
        flyCard_ = state_.hand.back();
        flyIsDraw_ = true;
        flyFrom_ = Vector2{342.0f, 374.0f};
        fly_.start(0.0f, 1.0f, 0.32f / std::max(0.25f, settings_.speed));
    }
    if (ev.type == "card_discarded" && ev.seat == me && !ev.cards.empty()) {
        // the discarded card flies onto the discard pile; flyFrom_ was
        // captured by discardCard() before the card left the hand
        flyIndex_ = -1;
        flyCard_ = Card{ev.cards.back().rank, ev.cards.back().suit};
        flyIsDraw_ = false;
        fly_.start(0.0f, 1.0f, 0.26f / std::max(0.25f, settings_.speed));
    }
}

void App::sendCommand(const Command& cmd) {
    if (state_.spectating()) return;  // spectators send no commands, ever
    switch (mode_) {
        case NetMode::Local: transport_.send(cmd); break;
        case NetMode::Host:
            if (host_) host_->submit(cmd);
            break;
        case NetMode::JoinTcp:
            if (joinTcp_) joinTcp_->sendCommand(cmd);
            break;
        case NetMode::JoinBt:
#ifdef PLATFORM_ANDROID
            if (joinBt_) joinBt_->sendCommand(cmd);
#endif
            break;
    }
}

void App::startHosting(bool useBt) {
    disconnectJoin();
    stopHosting();
#ifdef PLATFORM_ANDROID
    if (useBt) {
        if (!android::bluetoothAvailable()) {
            showToast(i18n::t("btUnavailable"));
            return;
        }
        if (!android::bluetoothPermissionsGranted()) {
            android::requestBluetoothPermissions();
            showToast(i18n::t("btPermHint"));
            return;
        }
    }
#else
    if (useBt) {
        showToast(i18n::t("btUnavailable"));
        return;
    }
#endif
    hostUseBt_ = useBt;
    host_ = std::make_unique<HostLink>();
    host_->setSnapshotPath(kSnapshotFileName);
    const int playouts = std::max(30, static_cast<int>(kMcPlayouts * settings_.speed));
    host_->start(lobbySeats_, settings_.stake, playouts, settings_.speed, verbose_,
                 stats_.coins, !useBt, hostTcpPort_, useBt, settings_.playerName);
    mode_ = NetMode::Host;
    seatNames_.assign(static_cast<size_t>(lobbySeats_), std::string());
    seatNames_[0] = settings_.playerName;
    state_.localSeat = 0;
    state_.reset();
    scene_ = Scene::Lobby;
#ifdef PLATFORM_ANDROID
    if (!notifAsked_) {
        notifAsked_ = true;
        android::requestNotificationPermission();
    }
    android::startHostService();
#endif
    if (!useBt && host_->snapshot().tcpFailed) showToast(i18n::t("hostPortFailed"));
}

void App::stopHosting() {
    host_.reset();  // ~HostLink stops its worker thread and transports
    if (mode_ == NetMode::Host) mode_ = NetMode::Local;
#ifdef PLATFORM_ANDROID
    android::stopHostService();
#endif
}

void App::connectJoin(const std::string& host, int port) {
    stopHosting();
    disconnectJoin();
    mode_ = NetMode::JoinTcp;
    joinHost_ = host;
    joinPort_ = port;
    joinTcp_ = std::make_unique<TcpJoinLink>(host, port);
    joinTcp_->start();
    joinStatus_ = i18n::t("joinConnecting");
    reconnectT_ = 0.0f;
}

void App::connectJoinText() {
    const std::string cleaned = cleanJoinAddress(joinText_);
    JoinTarget target;
    if (!parseJoinTarget(cleaned, 8081, localJoinIp(), target)) {
        showToast(i18n::t("joinBad"));
        return;
    }
    scene_ = Scene::Join;
    connectJoin(target.ip, target.port);
}

void App::disconnectJoin() {
    joinTcp_.reset();
#ifdef PLATFORM_ANDROID
    joinBt_.reset();
#endif
    if (mode_ == NetMode::JoinTcp || mode_ == NetMode::JoinBt) mode_ = NetMode::Local;
    remoteOccupied_.clear();
    remoteSeatCount_ = 0;
    remoteStarted_ = false;
    seatNames_.clear();
    state_.localSeat = 0;
    state_.reset();
}

void App::handleJoinPayload(const std::string& text) {
    const std::string type = messageType(text);
    if (type == "welcome") {
        const json::Value root = json::parse(text);
        const int seat = root.get("seat").asInt(-1);
        // Seat -1 is a spectator (10 Mahra #8): the table was full, so this
        // client watches instead of playing.  Everything below already
        // tolerates localSeat < 0 (no wallet seeding, no hand, no turn);
        // Lobby shows "Spectating" and Gameplay renders counts only.
        remoteSeatCount_ = root.get("seatCount").asInt(state_.seatCount);
        state_.reset();
        state_.localSeat = seat;
        state_.seatCount = remoteSeatCount_;
        state_.coins.assign(static_cast<size_t>(std::max(0, remoteSeatCount_)), 0);
        if (seat >= 0 && seat < static_cast<int>(state_.coins.size()))
            state_.coins[static_cast<size_t>(seat)] = stats_.coins;
        state_.stake = root.get("stake").asInt(state_.stake);
        seatNames_.assign(static_cast<size_t>(std::max(0, remoteSeatCount_)), std::string());
        {
            const json::Array& names = root.get("names").asArray();
            for (size_t i = 0; i < names.size() && i < seatNames_.size(); ++i)
                seatNames_[i] = names[i].asString();
        }
        walletBeforeMatch_ = stats_.coins;
        matchOverPending_ = false;
        joinStatus_.clear();
        scene_ = Scene::Lobby;
        return;
    }
    if (type == "seats") {
        const json::Value root = json::parse(text);
        remoteOccupied_.clear();
        for (const json::Value& v : root.get("occupied").asArray())
            remoteOccupied_.push_back(v.asInt(0));
        remoteSeatCount_ = root.get("seatCount").asInt(remoteSeatCount_);
        remoteStarted_ = root.get("started").asInt(0) != 0;
        if (remoteSeatCount_ > 0) state_.seatCount = remoteSeatCount_;
        if (seatNames_.size() != static_cast<size_t>(std::max(0, remoteSeatCount_)))
            seatNames_.assign(static_cast<size_t>(std::max(0, remoteSeatCount_)), std::string());
        {
            const json::Array& names = root.get("names").asArray();
            for (size_t i = 0; i < names.size() && i < seatNames_.size(); ++i)
                seatNames_[i] = names[i].asString();
        }
        return;
    }
    if (type == "state") {
        std::string snap;
        if (parseSnapshotMessage(text, snap)) {
            state_.applySnapshot(snap);
            if (state_.localSeat >= 0 &&
                state_.localSeat < static_cast<int>(state_.coins.size()))
                walletBeforeMatch_ = state_.coins[static_cast<size_t>(state_.localSeat)];
            scene_ = Scene::Gameplay;
        }
        return;
    }
    Event ev;
    if (parseEventMessage(text, ev)) onRoomEvent(ev);
}

void App::pollJoin(float dt) {
    std::vector<TransportEvent> events;
    bool connected = false;
    if (mode_ == NetMode::JoinTcp && joinTcp_) {
        events = joinTcp_->drain();
        connected = joinTcp_->connected();
    }
#ifdef PLATFORM_ANDROID
    else if (mode_ == NetMode::JoinBt && joinBt_) {
        events = joinBt_->drain();
        connected = joinBt_->connected();
    }
#endif
    for (auto& ev : events) {
        if (ev.kind == TransportEventKind::Connected) {
            joinStatus_ = i18n::t("joinConnecting");
            reconnectT_ = 0.0f;
            if (mode_ == NetMode::JoinTcp && joinTcp_)
                joinTcp_->sendText(helloMessage(stats_.coins, settings_.playerName));
#ifdef PLATFORM_ANDROID
            else if (mode_ == NetMode::JoinBt && joinBt_)
                joinBt_->sendText(helloMessage(stats_.coins, settings_.playerName));
#endif
        } else if (ev.kind == TransportEventKind::Message) {
            handleJoinPayload(ev.text);
        }
    }
    if (!connected) {
        reconnectT_ -= dt;
        if (reconnectT_ <= 0.0f) {
            reconnectT_ = 1.5f;
            if (mode_ == NetMode::JoinTcp && joinTcp_) {
                joinTcp_->stop();
                joinTcp_->start();
            }
        }
    } else {
        reconnectT_ = 0.0f;
    }
}

void App::startMatch() {
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    for (int i = 1; i < lobbySeats_; ++i) {
        AiLevel level = settings_.aiLevel == 1 ? AiLevel::MonteCarlo : AiLevel::Default;
        seats.push_back(SeatConfig{false, level});
    }
    room_.setSeats(seats);
    room_.setHostSeat(0);
    room_.setHandler(0, [this](const Event& ev) { onRoomEvent(ev); });
    room_.setStake(settings_.stake);
    walletBeforeMatch_ = stats_.coins;
    room_.setHumanCoins(stats_.coins);
    state_.localSeat = 0;
    state_.reset();
    state_.coins.assign(seats.size(), 0);
    state_.coins[0] = stats_.coins;
    seatNames_.assign(seats.size(), std::string());
    seatNames_[0] = settings_.playerName;
    for (int i = 1; i < lobbySeats_; ++i) seatNames_[static_cast<size_t>(i)] = aiSeatLabel(i);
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
    cmd.seat = state_.localSeat;
    sendCommand(cmd);
}

void App::declareWithPlan(int index) {
    if (index < 0 || index >= static_cast<int>(state_.plans.size())) return;
    Command cmd;
    cmd.type = "declare";
    cmd.seat = state_.localSeat;
    cmd.plan = state_.plans[static_cast<size_t>(index)];
    sendCommand(cmd);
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
    cmd.seat = state_.localSeat;
    cmd.cardIndex = state_.hostIndex(index);
    sendCommand(cmd);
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

// ------------------------------------------------- keyboard/gamepad focus --

// An item is focusable when it is a real control of the topmost layer: modal
// backdrops (full-screen hits) are skipped, and so is everything drawn under
// the last backdrop (the screen behind an open sheet).
bool App::focusableAt(std::size_t index) const {
    const auto& items = hits_.items();
    if (index >= items.size()) return false;
    const px::Rect& r = items[index].second;
    if (r.w * r.h >= 1280.0f * 720.0f * 0.5f) return false;
    for (std::size_t i = index + 1; i < items.size(); ++i) {
        const px::Rect& o = items[i].second;
        if (o.w * o.h >= 1280.0f * 720.0f * 0.5f) return false;
    }
    return true;
}

int App::firstFocusable() const {
    const int n = static_cast<int>(hits_.items().size());
    for (int i = 0; i < n; ++i)
        if (focusableAt(static_cast<std::size_t>(i))) return i;
    return -1;
}

// Spatial neighbour: among the items lying in the asked direction, the one
// closest along it (with a small penalty for the sideways offset).
int App::moveFocus(int from, const UiInput& in) const {
    const auto& items = hits_.items();
    if (from < 0 || from >= static_cast<int>(items.size())) return firstFocusable();
    const px::Rect& cur = items[static_cast<std::size_t>(from)].second;
    const float cx = cur.x + cur.w * 0.5f;
    const float cy = cur.y + cur.h * 0.5f;
    int best = -1;
    float bestScore = 1e9f;
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        if (i == from || !focusableAt(static_cast<std::size_t>(i))) continue;
        const px::Rect& r = items[static_cast<std::size_t>(i)].second;
        const float x = r.x + r.w * 0.5f;
        const float y = r.y + r.h * 0.5f;
        const float dx = x - cx;
        const float dy = y - cy;
        float primary = 0.0f, secondary = 0.0f;
        if (in.right) {
            if (dx <= 1.0f) continue;
            primary = dx;
            secondary = std::fabs(dy);
        } else if (in.left) {
            if (dx >= -1.0f) continue;
            primary = -dx;
            secondary = std::fabs(dy);
        } else if (in.down) {
            if (dy <= 1.0f) continue;
            primary = dy;
            secondary = std::fabs(dx);
        } else if (in.up) {
            if (dy >= -1.0f) continue;
            primary = -dy;
            secondary = std::fabs(dx);
        } else {
            continue;
        }
        const float score = primary + secondary * 0.75f;
        if (score < bestScore) {
            bestScore = score;
            best = i;
        }
    }
    return best >= 0 ? best : from;
}

// The hit list changes as buttons come and go (Draw disappears after a
// draw, a scene swaps everything): keep the focus by id, not by index.
bool App::resolveFocus() {
    if (!focusActive_ || focusId_.empty()) return focusActive_;
    const auto& items = hits_.items();
    focusIndex_ = -1;
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        if (items[static_cast<std::size_t>(i)].first == focusId_ &&
            focusableAt(static_cast<std::size_t>(i))) {
            focusIndex_ = i;
            break;
        }
    }
    if (focusIndex_ < 0) {
        focusActive_ = false;
        focusId_.clear();
    }
    return focusActive_;
}

bool App::navigateHits(const UiInput& in) {
    const auto& items = hits_.items();
    const int n = static_cast<int>(items.size());
    resolveFocus();

    if (in.anyDirection()) {
        focusActive_ = true;
        if (focusIndex_ < 0 || focusIndex_ >= n ||
            !focusableAt(static_cast<std::size_t>(focusIndex_)))
            focusIndex_ = firstFocusable();
        else
            focusIndex_ = moveFocus(focusIndex_, in);
        focusId_ = (focusIndex_ >= 0 && focusIndex_ < n)
                       ? items[static_cast<std::size_t>(focusIndex_)].first
                       : std::string();
    } else if (in.confirm && focusActive_ && focusIndex_ >= 0 && focusIndex_ < n) {
        onClick(items[static_cast<std::size_t>(focusIndex_)].first);
    }
    return focusActive_;
}

// Gameplay: the hand is the primary focus.  Left/right (shoulders jump by
// three) walk it and Enter discards the raised card; up moves into the action
// buttons (draw/declare/hint/leave) and down returns to the hand.
void App::gameplayFocus(const UiInput& in) {
    if (focusActive_) {
        if (in.down) {
            focusActive_ = false;
            focusIndex_ = -1;
            focusId_.clear();
            return;
        }
        if (resolveFocus()) {
            navigateHits(in);
            return;
        }
        // The focused button vanished (e.g. Draw after drawing): the same
        // key press continues on the hand.
    }
    if (in.left || in.right || in.prev || in.next) {
        const int n = static_cast<int>(state_.hand.size());
        if (n > 0) {
            const int step = in.prev ? -3 : in.next ? 3 : in.right ? 1 : -1;
            const int cur = state_.selected < 0 ? (step > 0 ? -1 : n) : state_.selected;
            state_.selected = std::max(0, std::min(n - 1, cur + step));
        }
        return;
    }
    if (in.up) {
        focusActive_ = true;
        focusIndex_ = firstFocusable();
        focusId_ = focusIndex_ >= 0 ? hits_.items()[static_cast<std::size_t>(focusIndex_)].first
                                   : std::string();
        return;
    }
    if (in.confirm) {
        if (state_.selected >= 0)
            onCardClick(state_.selected);  // a second confirm on the raised card discards
        else if (state_.mustDraw())
            onClick("btn-draw");
    }
}

void App::updateFocus(float dt, const std::vector<int>& keys) {
    const UiInput in = input_.poll(dt, keys);
    // The mouse keeps working exactly as before: a click hides the ring.
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) focusActive_ = false;
    if (scene_ != focusScene_) {
        focusScene_ = scene_;
        focusActive_ = false;
        focusIndex_ = -1;
        focusId_.clear();
    }

    // A focused text field owns the keys; cancel just blurs it.
    if ((scene_ == Scene::Join && joinFocus_) ||
        (scene_ == Scene::Settings && (nameFocus_ || aiNameFocus_ >= 0))) {
        if (in.cancel) {
            if (scene_ == Scene::Join)
                joinFocus_ = false;
            else
                commitNames();
        }
        return;
    }

    if (in.cancel) {
        focusActive_ = false;
        focusIndex_ = -1;
        focusId_.clear();
        return;
    }

    // Scroll views keep their up/down scrolling.
    if (scene_ == Scene::HowTo || scene_ == Scene::Stats) return;

    if (scene_ == Scene::Gameplay && !showDeclare_ && !leaveModal_) {
        gameplayFocus(in);
        return;
    }
    navigateHits(in);
}

void App::onClick(const std::string& id) {
    // Clicking away from the Join address field drops its focus (the IME
    // keyboard follows via the wantKeyboard sync in update()).
    if (joinFocus_ && id != "btn-join-field" && id != "btn-join-clear" &&
        id != "btn-join-paste")
        joinFocus_ = false;
    if ((nameFocus_ && id != "btn-name-field" && id != "btn-name-clear" &&
         id != "btn-name-paste") ||
        (aiNameFocus_ >= 0 && id.rfind("btn-ai", 0) != 0))
        commitNames();

    if (id == "btn-back" || id == "btn-home" || id == "btn-coach-end") sound::play("ui_back");
    else if (id == "btn-music" || id == "btn-sfx" ||
             id.rfind("btn-language", 0) == 0 || id.rfind("btn-speed-", 0) == 0 ||
             id.rfind("btn-table-", 0) == 0 || id.rfind("btn-ailevel-", 0) == 0 ||
             id.rfind("btn-theme-", 0) == 0) {
        sound::play("ui_toggle");
    } else {
        sound::play("ui_click");
    }
    if (id == "btn-start") {
        if (resumePending_) {
            resumeOpen_ = true;  // "Continue previous game / New game"
            return;
        }
        scene_ = Scene::Lobby;
        return;
    }
    if (id == "btn-settings") { scene_ = Scene::Settings; return; }
    if (id == "btn-stats") { scene_ = Scene::Stats; statsScroll_ = 0.0f; return; }
    if (id == "btn-howto") { scene_ = Scene::HowTo; howtoScroll_ = 0.0f; return; }
    if (id == "btn-coach-end") {
        coachActive_ = false;
        coachTip_ = CoachTip{};
        return;
    }
    if (id == "btn-howto-coach") {
        // Replay the coached first game: on with the next match.
        coachActive_ = true;
        coachSeen_ = true;
        scene_ = Scene::Lobby;
        return;
    }
    if (id == "btn-quit") { quit_ = true; return; }
    if (id == "btn-profile") {
        profileReturn_ = scene_;
        scene_ = Scene::Profile;
        return;
    }
    if (id == "btn-back") {
        if (scene_ == Scene::Lobby && mode_ == NetMode::Host) {
            stopHosting();
            scene_ = Scene::Home;
        } else if (scene_ == Scene::Lobby &&
                   (mode_ == NetMode::JoinTcp ||
                    mode_ == NetMode::JoinBt)) {
            disconnectJoin();
            scene_ = Scene::Join;
        } else if (scene_ == Scene::Join) {
            disconnectJoin();
            scene_ = Scene::Home;
        } else {
            scene_ = scene_ == Scene::Profile ? profileReturn_ : Scene::Home;
        }
        return;
    }

    // ---- multiplayer entry points -------------------------------------------
    if (id == "btn-multi") {
        mpOpen_ = true;
        mpOpenAt_ = static_cast<float>(GetTime());
        return;
    }
    if (id == "btn-mp-back") { mpOpen_ = false; return; }
    if (id == "resume-backdrop") { resumeOpen_ = false; return; }
    if (id == "btn-log") { gameLogOpen_ = true; return; }
    if (id == "btn-log-close") { gameLogOpen_ = false; return; }
    if (id == "log-backdrop") { gameLogOpen_ = false; return; }
    if (id == "btn-resume-continue") { resumeGame(); return; }
    if (id == "btn-resume-home") {
        refreshResume();  // the save may have changed since Home was drawn
        if (resumePending_) resumeGame();
        return;
    }
    if (id == "btn-resume-new") {
        resumePending_ = false;
        resumeOpen_ = false;
        startMatch();
        return;
    }
    if (id == "btn-host") { mpOpen_ = false; startHosting(false); return; }
    if (id == "btn-bt-host") { mpOpen_ = false; startHosting(true); return; }
    if (id == "btn-join-open") {
        mpOpen_ = false;
        mode_ = NetMode::Local;
        scene_ = Scene::Join;
        joinFocus_ = true;
        return;
    }
    if (id == "btn-join-connect") { connectJoinText(); return; }
    if (id == "btn-name-field") { nameFocus_ = true; return; }
    if (id.rfind("btn-ai", 0) == 0 && id.size() >= 7 && id[6] >= '1' && id[6] <= '3') {
        const int k = id[6] - '1';
        if (aiNameFocus_ != k) {
            commitNames();  // persist the field left behind
            aiNameFocus_ = k;
        }
        nameFocus_ = false;
        return;
    }
    if (id == "btn-name-clear") { nameText_.clear(); return; }
    if (id == "btn-name-paste") {
        std::string pasted;
#ifdef PLATFORM_ANDROID
        android::getClipboardText(pasted);
#else
        if (const char* clip = GetClipboardText()) pasted = clip;
#endif
        nameText_ = sanitizePlayerName(pasted);
        return;
    }
    if (id == "btn-join-field") { joinFocus_ = true; return; }
    if (id == "btn-join-clear") { joinText_.clear(); return; }
    if (id == "btn-join-paste") {
        std::string pasted;
#ifdef PLATFORM_ANDROID
        android::getClipboardText(pasted);
#else
        if (const char* clip = GetClipboardText()) pasted = clip;
#endif
        if (!pasted.empty()) {
            joinText_ = cleanJoinAddress(pasted);
            if (joinText_.size() > 40) joinText_.resize(40);
        }
        return;
    }
#ifdef PLATFORM_ANDROID
    if (id == "btn-join-scan") {
        if (!android::startQrScan()) showToast(i18n::t("scanUnsupported"));
        return;
    }
    if (id.rfind("join-bt-", 0) == 0) {
        const int idx = std::atoi(id.c_str() + 8);
        if (idx < 0 || idx >= static_cast<int>(btDevices_.size())) return;
        if (!android::bluetoothPermissionsGranted()) {
            android::requestBluetoothPermissions();
            showToast(i18n::t("btPermHint"));
            return;
        }
        const std::string addr = btDevices_[static_cast<size_t>(idx)].second;
        stopHosting();
        disconnectJoin();
        mode_ = NetMode::JoinBt;
        joinBt_ = std::make_unique<BtJoinLink>(addr);
        if (!joinBt_->start()) {
            showToast(i18n::t("joinBad"));
            joinBt_.reset();
            mode_ = NetMode::Local;
            return;
        }
        joinStatus_ = i18n::t("joinConnecting");
        return;
    }
#endif
    if (id.rfind("join-table-", 0) == 0) {
        const int idx = std::atoi(id.c_str() + 11);
        if (idx >= 0 && idx < static_cast<int>(joinTables_.size())) {
            const DiscoveredTable& t = joinTables_[static_cast<size_t>(idx)];
            connectJoin(t.host, t.port);
        }
        return;
    }
    if (id == "btn-copy-ip") {
        const std::string ip = host_ ? host_->ip() : std::string();
        if (!ip.empty()) {
#ifdef PLATFORM_ANDROID
            android::setClipboardText(ip);
#else
            SetClipboardText(ip.c_str());
#endif
            showToast(i18n::t("copied"));
        }
        return;
    }
    if (id == "btn-leave-lobby") {
        disconnectJoin();
        scene_ = Scene::Join;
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
    if (id == "btn-music" || id == "btn-sfx") {
        // The percentage label is the mute toggle: 0 <-> the last volume.
        const bool music = id == "btn-music";
        int& v = music ? settings_.music : settings_.sfx;
        int& last = music ? musicLast_ : sfxLast_;
        if (v > 0) {
            last = v;
            v = 0;
        } else {
            v = last > 0 ? last : 100;
        }
        sound::setSfxVolume(settings_.sfx / 100.0f);
        sound::setMusicVolume(settings_.music / 100.0f);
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
    if (id.rfind("btn-theme-", 0) == 0) {
        settings_.theme = std::atoi(id.c_str() + 10);
        px::applyTheme(settings_.theme);
        saveSettings();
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
        settings_.music = 100;
        settings_.sfx = 100;
        settings_.aiNames.clear();
        aiNameText_ = {};
        aiNameFocus_ = -1;
        settings_.speed = 1.0f;  // language is kept, as in the mockup
        room_.setStake(settings_.stake);
        sound::setMusicVolume(1.0f);
        sound::setSfxVolume(1.0f);
        room_.setAnimationSpeed(1.0f);
        room_.setAiPlayouts(std::max(30, static_cast<int>(kMcPlayouts)));
        saveSettings();
        resetSettingsModal_ = false;
        showToast(i18n::t("set_reset_done"));
        return;
    }
    if (id.rfind("btn-statrow-", 0) == 0) {
        const int idx = std::atoi(id.c_str() + 12);
        if (idx >= 0 && idx < static_cast<int>(stats_.history.size()))
            expandedStatsIdx_ = expandedStatsIdx_ == idx ? -1 : idx;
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
        expandedStatsIdx_ = -1;
        room_.setHumanCoins(1000);
        resetStatsModal_ = false;
        showToast(i18n::t("st_reset_done"));
        return;
    }

    if (id.rfind("btn-table-", 0) == 0) {
        lobbySeats_ = std::max(2, std::min(4, std::atoi(id.c_str() + 10)));
        if (mode_ == NetMode::Host && host_) {
            // Resizing a hosted table restarts the listener — only safe
            // before anyone joined and before the match starts.
            const LobbySnap snap = host_->snapshot();
            int joined = 0;
            for (int o : snap.occupied) joined += o;
            if (snap.started || joined > 1)
                lobbySeats_ = snap.seatCount;
            else
                startHosting(hostUseBt_);
        }
        return;
    }
    if (id == "btn-lobby-start") {
        if (mode_ == NetMode::Host) {
            if (host_) {
                state_.coins.assign(static_cast<size_t>(std::max(0, lobbySeats_)), 0);
                state_.coins[0] = stats_.coins;
                walletBeforeMatch_ = stats_.coins;
                host_->startMatch(seed_, settings_.aiLevel, stats_.coins);
            }
        } else if (mode_ == NetMode::Local) {
            startMatch();
        }
        return;
    }

    if (id == "btn-draw") {
        if (state_.phase != Phase::AwaitDraw) return;
        Command cmd;
        cmd.type = "draw";
        cmd.seat = state_.localSeat;
        cmd.fromDiscard = false;
        sendCommand(cmd);
        return;
    }
    if (id == "btn-take-discard") {
        if (state_.phase != Phase::AwaitDraw) return;
        Command cmd;
        cmd.type = "draw";
        cmd.seat = state_.localSeat;
        cmd.fromDiscard = true;
        sendCommand(cmd);
        return;
    }
    if (id == "btn-hint") {
        Command cmd;
        cmd.type = "hint";
        cmd.seat = state_.localSeat;
        sendCommand(cmd);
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
    if (id == "btn-leave-yes") {
        leaveModal_ = false;
        if (mode_ == NetMode::JoinTcp || mode_ == NetMode::JoinBt)
            disconnectJoin();
        else if (mode_ == NetMode::Host)
            stopHosting();
        scene_ = Scene::Home;
        return;
    }
    if (id == "btn-leave-no") { leaveModal_ = false; return; }
    if (id == "btn-nextround") { nextRound(); return; }
    if (id == "btn-newmatch") {
        if (mode_ == NetMode::Host) {
            if (host_) host_->startMatch(seed_, settings_.aiLevel, stats_.coins);
        } else if (mode_ == NetMode::Local) {
            startMatch();
        }
        return;
    }
    if (id == "btn-home") {
        if (mode_ == NetMode::JoinTcp || mode_ == NetMode::JoinBt)
            disconnectJoin();
        else if (mode_ == NetMode::Host)
            stopHosting();
        scene_ = Scene::Home;
        return;
    }
}

// ---------------------------------------------------------------- resume --

// The "Continue previous game / New game" prompt shown when a snapshot was
// found at startup (10 Mahra #15).
void App::drawResumeModal() {
    const Rectangle canvas = layout::canvasRect();
    DrawRectangleRec(canvas, Color{0, 0, 0, 140});
    // Clicking outside the sheet dismisses it (the prompt returns on PLAY).
    hits_.add("resume-backdrop", px::Rect{canvas.x, canvas.y, canvas.width, canvas.height});
    px::panel(px::Rect{440, 280, 400, 180}, theme::panel(), theme::gold());
    px::label("resume_title", px::Rect{440, 300, 400, 30}, 24, theme::textMain(),
              px::Align::Center);
    px::label("resume_body", px::Rect{440, 336, 400, 24}, 16, theme::textDim(),
              px::Align::Center);
    px::button(hits_, "btn-resume-continue", px::Rect{470, 360, 150, 50},
               "resume_continue", true, 20);
    px::button(hits_, "btn-resume-new", px::Rect{660, 360, 150, 50},
               "resume_new", true, 20);
}

// Game log (#19): record one public event line (bounded at 200) and draw
// the "Game Log" modal (list is newest first, capped at 5 rows).
void App::pushGameLog(const std::string& line) {
    gameLogLines_.push_back(line);
    if (gameLogLines_.size() > 200) gameLogLines_.erase(gameLogLines_.begin());
}

void App::drawGameLogModal() {
    const Rectangle canvas = layout::canvasRect();
    DrawRectangleRec(canvas, Color{0, 0, 0, 140});
    // Clicking outside the sheet dismisses it.
    hits_.add("log-backdrop", px::Rect{canvas.x, canvas.y, canvas.width, canvas.height});
    const float pw = 560.0f, ph = 210.0f;
    const float mx = (1280.0f - pw) * 0.5f;
    px::panel(px::Rect{mx, 260.0f, pw, ph}, theme::panel(), theme::gold());
    px::label("game_log", px::Rect{mx, 280.0f, pw, 30}, 24, theme::textMain(),
              px::Align::Center);
    if (gameLogLines_.empty()) {
        px::label("log_empty", px::Rect{mx + 30.0f, 330.0f, pw - 60.0f, 24}, 16,
                  theme::textDim(), px::Align::Center);
    } else {
        // newest first; cap the rows shown in the fixed-height panel
        const int maxRows = 5;
        float y = 330.0f;
        for (int i = 0; i < maxRows && i < static_cast<int>(gameLogLines_.size()); ++i) {
            const std::string& line = gameLogLines_[gameLogLines_.size() - 1 - i];
            px::rawLabel(line, px::Rect{mx + 30.0f, y, pw - 60.0f, 22}, 16,
                          theme::textDim(), px::Align::Left);
            y += 24.0f;
        }
    }
    px::button(hits_, "btn-log-close", px::Rect{mx + pw * 0.25f, 260.0f + ph - 54.0f,
                                                  pw * 0.5f, 50},
               "log_close", true, 20);
}

// Re-reads the snapshot file. Called at startup and each time Home becomes
// visible; sets resumePending_ (PLAY's prompt and Home's Continue strip) and
// the strip's round info. Only solo matches are offered: a hosted table's
// save has other human seats that a local restore would leave idle.
void App::refreshResume() {
    resumePending_ = false;
    SnapshotStore loader(kSnapshotFileName);
    json::Value snap;
    if (!loader.load(snap) || !snap.has("version") || snap.get("version").asInt(0) != 1) return;
    int humans = 0;
    for (const json::Value& s : snap.get("seats").asArray()) {
        if (s.get("human").asBool(false)) ++humans;
    }
    if (humans != 1) return;
    resumeInfo_.roundsTotal = kRoundsPerMatch;
    resumeInfo_.round = std::clamp(snap.get("session").get("roundNo").asInt(1), 1, kRoundsPerMatch);
    resumeInfo_.roundEnded = snap.get("roundEnded").asBool(false);
    resumeSnapshot_ = snap;
    resumePending_ = true;
}

// Restores the saved room and rebuilds the client mirror from the
// restored session's per-seat catch-up snapshot (net/wire.cpp
// snapshotValue).  The match continues where it was (or shows MatchOver
// if it had already ended).
void App::resumeGame() {
    if (!room_.restoreSnapshot(resumeSnapshot_)) {
        showToast(i18n::t("resume_invalid"));
        resumePending_ = false;
        resumeOpen_ = false;
        return;
    }
    // The restored room already carries the seat configs; wire the event
    // handlers for the human seats (local play: the first human seat).
    std::vector<SeatConfig> seats;
    const json::Array& sa = resumeSnapshot_.get("seats").asArray();
    for (const json::Value& s : sa) {
        SeatConfig sc;
        sc.human = s.get("human").asBool(false);
        sc.level = s.get("level").asInt(0) == 1 ? AiLevel::MonteCarlo : AiLevel::Default;
        seats.push_back(sc);
    }
    int localSeat = -1;
    for (size_t i = 0; i < seats.size(); ++i) {
        if (seats[i].human) {
            localSeat = static_cast<int>(i);
            break;
        }
    }
    if (localSeat < 0) localSeat = 0;
    for (size_t i = 0; i < seats.size(); ++i) {
        if (seats[i].human)
            room_.setHandler(static_cast<int>(i),
                              [this](const Event& ev) { onRoomEvent(ev); });
    }
    seatNames_.assign(seats.size(), std::string());
    if (localSeat >= 0 && localSeat < static_cast<int>(seatNames_.size()))
        seatNames_[static_cast<size_t>(localSeat)] = settings_.playerName;
    for (size_t i = 0; i < seats.size(); ++i) {
        if (!seats[i].human) seatNames_[i] = aiSeatLabel(static_cast<int>(i));
    }

    // Rebuild the client mirror from the restored session's snapshot for
    // the local seat.
    const GameSession& sess = room_.session();
    state_.reset();
    if (localSeat >= 0 && localSeat < sess.seatCount()) {
        state_.localSeat = localSeat;
        const std::string snapText = json::dump(snapshotValue(sess, localSeat));
        state_.applySnapshot(snapText);
    }
    mode_ = NetMode::Local;
    resumePending_ = false;
    resumeOpen_ = false;
    scene_ = state_.matchOver ? Scene::MatchOver : Scene::Gameplay;
}

}  // namespace dash
