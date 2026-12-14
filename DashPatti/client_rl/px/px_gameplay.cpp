// Pixel-perfect port of the gameplay mockup (gameplay.html) to the raylib
// pixel UI.  Everything is laid out in the mockup's fixed 1280x720 space.
#include "px_gameplay.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "client_rl/card_art.hpp"
#include "client_rl/i18n.hpp"
#include "client_rl/layout.hpp"
#include "client_rl/px/px_style.hpp"
#include "client_rl/theme.hpp"
#include "rlgl.h"

namespace dash::px {
namespace {

// ------------------------------------------------------------ metrics --
constexpr float kCardW = 100.0f;
constexpr float kCardH = 142.0f;
constexpr float kHandY = 630.0f;     // nominal top of an unselected hand card (lifted in handSlots)
constexpr float kHandStep = 66.0f;   // horizontal distance between cards
constexpr float kHandTilt = 3.2f;    // degrees per step
constexpr float kOriginY = 2.4f * kCardH;  // transform-origin: 50% 240%

float textW(const std::string& s, int size) { return i18n::widthRaw(s, size); }
float keyW(const std::string& k, int size) { return i18n::width(k, size); }
std::string tr(const std::string& key) { return i18n::t(key); }

void text(const std::string& s, float x, float y, int size, Color c) {
    i18n::drawRaw(s, x, y, size, c);
}
void keyText(const std::string& k, float x, float y, int size, Color c) {
    i18n::draw(k, x, y, size, c);
}
void textCenter(const std::string& s, float cx, float y, int size, Color c) {
    text(s, cx - textW(s, size) * 0.5f, y, size, c);
}
void keyCenter(const std::string& k, float cx, float y, int size, Color c) {
    keyText(k, cx - keyW(k, size) * 0.5f, y, size, c);
}

// ------------------------------------------------------------ cards ----
void cardFace(const Card& c, Rectangle dst, Color tint = WHITE) {
    if (card_art::draw(c, dst, tint)) return;
    // fallback: the old vector card
    rounded(dst, 6.0f, theme::cardFace());
    roundedOutline(dst, 6.0f, 1.0f, theme::cardEdge());
    std::string rank(1, rankChar(c.rank));
    text(rank, dst.x + 8.0f, dst.y + 10.0f, 22, theme::suitChar(c.suit));
}

void cardBack(Rectangle dst, Color tint = WHITE) {
    if (card_art::drawBack(dst, tint)) return;
    rounded(dst, 6.0f, theme::cardBack());
    roundedOutline(dst, 6.0f, 1.0f, theme::accent());
}

void rotatedCard(const Card* c, Rectangle local, Vector2 pivot, float angleDeg) {
    rlPushMatrix();
    rlTranslatef(pivot.x, pivot.y, 0.0f);
    rlRotatef(angleDeg, 0.0f, 0.0f, 1.0f);
    if (c) cardFace(*c, local);
    else cardBack(local);
    rlPopMatrix();
}

// ----------------------------------------------------------- plates ----
std::string plateSub(const SeatView& s) { return tr("game_pips") + " " + std::to_string(s.roundWins); }

float plateWidth(const SeatView& s) {
    float nameW = textW(s.name, 15);
    float subW = textW(plateSub(s), 12);
    float badgeW = textW(std::to_string(s.cards), 13) + 18.0f;
    return 5.0f + 34.0f + 10.0f + std::max(nameW, subW) + 6.0f + badgeW + 16.0f + 2.0f;
}

void plate(const SeatView& s, float x, float y) {
    const float w = plateWidth(s);
    const float h = 46.0f;
    Rectangle r{x, y, w, h};

    if (s.turn) glow(r, 23.0f);
    rounded(r, 23.0f, s.turn ? Color{14, 46, 44, 225} : Color{5, 20, 20, 190});
    roundedOutline(r, 23.0f, s.turn ? 1.5f : 1.0f,
                   s.turn ? goldHi() : Color{gold().r, gold().g, gold().b, 90});

    // avatar
    Vector2 av{x + 5.0f + 17.0f, y + h * 0.5f};
    DrawCircleV(av, 17.0f, wine());
    DrawCircleLines(static_cast<int>(av.x), static_cast<int>(av.y), 17.0f, gold());
    std::string letter(1, s.initial);
    float lw = textW(letter, 15);
    text(letter, av.x - lw * 0.5f, av.y - 8.0f, 15, cream());

    // name + round wins
    float tx = x + 5.0f + 34.0f + 10.0f;
    text(s.name, tx, y + 8.0f, 15, cream());
    text(plateSub(s), tx, y + 25.0f, 12, Color{cream().r, cream().g, cream().b, 180});

    // card count badge
    std::string cnt = std::to_string(s.cards);
    float bw = textW(cnt, 13) + 18.0f;
    Rectangle badge{x + w - 16.0f - bw, y + (h - 19.0f) * 0.5f, bw, 19.0f};
    rounded(badge, 9.5f, gold());
    float cw = textW(cnt, 13);
    text(cnt, badge.x + (bw - cw) * 0.5f, badge.y + 3.0f, 13, ink());
}

// ------------------------------------------------------- opponent fan --
void opponentFan(Vector2 center, int count, int mode) {
    // mode: 0 = north (horizontal), 1 = west, 2 = east
    const float w = 62.0f, h = 88.0f;
    int n = std::min(count, 10);
    if (mode != 0 && n > 0) {
        // West/East cards rotate ~90deg, so their bounding box reaches
        // ~44-51px past the fan centre horizontally. Clamping only the
        // centre (callers use a 30px margin) let the outer card bleed off
        // the canvas edge when the safe inset on that side is ~0 (east on
        // phones without a right cutout). Clamp by the true extents.
        float needL = 0.0f, needR = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float t = static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f;
            const float rot = (mode == 1 ? 90.0f : -90.0f) + t * 4.0f;
            const float cxOff = (mode == 1 ? 1.0f : -1.0f) * std::fabs(t) * 2.0f;
            const float hw = std::fabs(std::cos(rot * DEG2RAD)) * w * 0.5f +
                             std::fabs(std::sin(rot * DEG2RAD)) * h * 0.5f;
            needL = std::max(needL, -(cxOff - hw));
            needR = std::max(needR, cxOff + hw);
        }
        const Rectangle canvas = layout::canvasRect();
        const float lo = canvas.x + layout::safeInsets().left + needL + 12.0f;
        const float hi = canvas.x + canvas.width - layout::safeInsets().right - needR - 12.0f;
        center.x = (lo <= hi) ? std::clamp(center.x, lo, hi) : (lo + hi) * 0.5f;
    }
    for (int i = 0; i < n; ++i) {
        float t = static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f;
        float x = center.x - w * 0.5f;
        float y = center.y - h * 0.5f;
        float rot = 0.0f;
        if (mode == 0) {
            x += t * 26.0f;
            y += std::fabs(t) * 2.0f;
            rot = t * 4.0f;
        } else if (mode == 1) {
            x += std::fabs(t) * 2.0f;
            y += t * 22.0f;
            rot = 90.0f + t * 4.0f;
        } else {
            x -= std::fabs(t) * 2.0f;
            y += t * 22.0f;
            rot = -90.0f + t * 4.0f;
        }
        rlPushMatrix();
        rlTranslatef(x + w * 0.5f, y + h * 0.5f, 0.0f);
        rlRotatef(rot, 0.0f, 0.0f, 1.0f);
        cardBack(Rectangle{-w * 0.5f, -h * 0.5f, w, h});
        rlPopMatrix();
    }
}

// -------------------------------------------------------- table centre --
float hash01(int i, int salt) {
    uint32_t h = static_cast<uint32_t>(i) * 374761393u + static_cast<uint32_t>(salt) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0xffffffu) / static_cast<float>(0xffffffu);
}

void stockPile(const GameplayView& v, HitMap& hits) {
    // Original row, aligned with the discard pile (y0=300). The hand is
    // constrained to stay below this pile instead (see handSlots).
    const float x0 = 290.0f, y0 = 300.0f;
    Rectangle pile{x0, y0, 104.0f, 148.0f};

    // the face-up maal card peeks out sideways underneath the stock
    if (v.faceUp) {
        rlPushMatrix();
        rlTranslatef(x0 + 52.0f, y0 + 148.0f, 0.0f);
        rlRotatef(90.0f, 0.0f, 0.0f, 1.0f);
        cardFace(*v.faceUp, Rectangle{-52.0f, -74.0f, 104.0f, 148.0f});
        rlPopMatrix();
    }
    cardBack(Rectangle{x0 + 4.0f, y0 + 4.0f, 104.0f, 148.0f});
    cardBack(Rectangle{x0 + 2.0f, y0 + 2.0f, 104.0f, 148.0f});
    if (v.canDraw) glow(pile, 6.0f);
    cardBack(pile);
    if (v.canDraw) hits.add("btn-draw", Rect{x0, y0, 104.0f, 148.0f});
    // No caption/count under the pile (removed): face-up peek card only.
}

void discardPile(const GameplayView& v, HitMap& hits) {
    const float x0 = 648.0f, y0 = 300.0f;
    Rectangle pile{x0, y0, 104.0f, 148.0f};
    if (!v.discard || v.discard->empty()) {
        // a dashed card-shaped slot with its name, so it reads as "drop here"
        const Color c{gold().r, gold().g, gold().b, 85};
        rounded(pile, 8.0f, Color{0, 0, 0, 40});
        const float rad = 8.0f;
        for (float x = pile.x + rad; x < pile.x + pile.width - rad; x += 10.0f) {
            const float len = std::min(5.0f, pile.x + pile.width - rad - x);
            DrawLineEx(Vector2{x, pile.y}, Vector2{x + len, pile.y}, 1.5f, c);
            DrawLineEx(Vector2{x, pile.y + pile.height}, Vector2{x + len, pile.y + pile.height}, 1.5f, c);
        }
        for (float y = pile.y + rad; y < pile.y + pile.height - rad; y += 10.0f) {
            const float len = std::min(5.0f, pile.y + pile.height - rad - y);
            DrawLineEx(Vector2{pile.x, y}, Vector2{pile.x, y + len}, 1.5f, c);
            DrawLineEx(Vector2{pile.x + pile.width, y}, Vector2{pile.x + pile.width, y + len}, 1.5f, c);
        }
        const Vector2 corners[4] = {{pile.x + rad, pile.y + rad},
                                    {pile.x + pile.width - rad, pile.y + rad},
                                    {pile.x + pile.width - rad, pile.y + pile.height - rad},
                                    {pile.x + rad, pile.y + pile.height - rad}};
        for (int k = 0; k < 4; ++k) {
            const float a0 = 180.0f + 90.0f * static_cast<float>(k);
            DrawRing(corners[k], rad - 0.75f, rad + 0.75f, a0 + 20.0f, a0 + 70.0f, 6, c);
        }
        keyCenter("game_discard", pile.x + pile.width * 0.5f, pile.y + pile.height * 0.5f - 8.0f,
                  14, Color{cream().r, cream().g, cream().b, 110});
        return;
    }

    const int n = static_cast<int>(v.discard->size());
    // Draw from the oldest card to the newest; the scatter of a card only
    // depends on its age, so the pile stays stable while it grows.
    for (int i = n - 1; i >= 0; --i) {
        int age = n - 1 - i;
        float ox = (hash01(age, 1) - 0.5f) * 300.0f;
        float oy = (hash01(age, 2) - 0.5f) * 110.0f;
        float rot = (hash01(age, 3) - 0.5f) * 240.0f;
        Vector2 c{x0 + 52.0f + ox, y0 + 74.0f + oy};
        rlPushMatrix();
        rlTranslatef(c.x, c.y, 0.0f);
        rlRotatef(rot, 0.0f, 0.0f, 1.0f);
        const Rectangle face{-52.0f, -74.0f, 104.0f, 148.0f};
        cardFace((*v.discard)[static_cast<size_t>(i)], face);
        // Only the top card can be taken: the gold box sits on it, and its
        // click area is the upright box around the tilted card.
        const bool takeable = i == 0 && v.canPickDiscard;
        if (takeable) glow(face, 6.0f);
        rlPopMatrix();
        if (takeable) {
            const float cs = std::fabs(std::cos(rot * DEG2RAD));
            const float sn = std::fabs(std::sin(rot * DEG2RAD));
            const float hw = cs * 52.0f + sn * 74.0f;
            const float hh = sn * 52.0f + cs * 74.0f;
            hits.add("btn-take-discard", Rect{c.x - hw, c.y - hh, 2.0f * hw, 2.0f * hh});
        }
    }
}

// the dashed pill that appears while a card is dragged onto the table
void dropZone() {
    Rectangle r{430.0f, 215.0f, 560.0f, 300.0f};
    Color c{gold().r, gold().g, gold().b, 140};
    float radius = 150.0f;
    float x0 = r.x + radius, x1 = r.x + r.width - radius;
    for (float x = x0; x < x1; x += 16.0f) {
        float len = std::min(8.0f, x1 - x);
        DrawLineEx(Vector2{x, r.y}, Vector2{x + len, r.y}, 2.0f, c);
        DrawLineEx(Vector2{x, r.y + r.height}, Vector2{x + len, r.y + r.height}, 2.0f, c);
    }
    Vector2 left{r.x + radius, r.y + r.height * 0.5f};
    Vector2 right{r.x + r.width - radius, r.y + r.height * 0.5f};
    for (int i = 0; i < 60; i += 2) {
        float a0 = 90.0f + static_cast<float>(i) * 3.0f;
        DrawRing(left, radius - 1.0f, radius + 1.0f, a0, a0 + 3.0f, 6, c);
        float b0 = 270.0f + static_cast<float>(i) * 3.0f;
        DrawRing(right, radius - 1.0f, radius + 1.0f, b0, b0 + 3.0f, 6, c);
    }
}

// -------------------------------------------------------------- hand ---
void drawHandCard(const Card& c, const HandSlot& slot, bool selected, bool maal,
                  bool hinted = false) {
    rlPushMatrix();
    rlTranslatef(slot.pivot.x, slot.pivot.y, 0.0f);
    rlRotatef(slot.angleDeg, 0.0f, 0.0f, 1.0f);
    Rectangle dst{-kCardW * 0.5f, -kOriginY, kCardW, kCardH};
    cardFace(c, dst);
    if (maal) roundedOutline(Rectangle{dst.x - 2, dst.y - 2, dst.width + 4, dst.height + 4}, 7.0f,
                             2.0f, gold());
    if (hinted) glow(Rectangle{dst.x - 4, dst.y - 4, dst.width + 8, dst.height + 8}, 8.0f);
    if (selected) roundedOutline(Rectangle{dst.x - 3, dst.y - 3, dst.width + 6, dst.height + 6}, 8.0f,
                                 3.0f, WHITE);
    rlPopMatrix();
}

void drawHand(const GameplayView& v) {
    if (!v.hand) return;
    std::vector<HandSlot> slots = handSlots(v.hand->size(), v.selected);
    for (size_t i = 0; i < v.hand->size(); ++i) {
        if (static_cast<int>(i) == v.draggingCard || static_cast<int>(i) == v.hiddenCard) continue;
        const Card& c = (*v.hand)[i];
        drawHandCard(c, slots[i], static_cast<int>(i) == v.selected, c.rank == v.maalRank,
                     static_cast<int>(i) == v.hintCard);
    }
    if (v.draggingCard >= 0 && v.draggingCard < static_cast<int>(v.hand->size())) {
        Rectangle dst{v.dragPos.x - kCardW * 0.5f, v.dragPos.y - kCardH * 0.5f, kCardW, kCardH};
        cardFace((*v.hand)[static_cast<size_t>(v.draggingCard)], dst);
    }
}

// ------------------------------------------------------------ prompt ---
void prompt(const GameplayView& v) {
    std::string key = v.spectating ? "spectating"
                                     : (v.yourTurn ? "game_your_turn" : "game_waiting");
    // A pill under the north fan: gold-edged with a live dot on your turn,
    // quiet otherwise, so "is it me?" is answered at a glance.
    const bool mineNow = v.yourTurn && !v.spectating;
    float w = keyW(key, 17);
    const float dotW = mineNow ? 16.0f : 0.0f;
    Rectangle pill{640.0f - (w + dotW + 36.0f) * 0.5f, 188.0f, w + dotW + 36.0f, 32.0f};
    rounded(pill, 16.0f, mineNow ? Color{14, 46, 44, 230} : Color{5, 20, 20, 170});
    roundedOutline(pill, 16.0f, 1.0f,
                   mineNow ? goldHi() : Color{gold().r, gold().g, gold().b, 80});
    float x = pill.x + 18.0f;
    if (mineNow) {
        const float pulse = 0.6f + 0.4f * std::sin(static_cast<float>(GetTime()) * 3.0f);
        const Vector2 dc{x + 4.0f, pill.y + 16.0f};
        DrawCircleV(dc, 8.0f * pulse, Color{ok().r, ok().g, ok().b,
                                           static_cast<unsigned char>(60.0f * (1.0f - pulse) + 10.0f)});
        DrawCircleV(dc, 4.0f, ok());
        x += dotW;
    }
    keyText(key, x, pill.y + 6.0f, 17, mineNow ? goldHi() : Color{cream().r, cream().g, cream().b, 200});

    // Idle-turn countdown (10 Mahra #2): the last 10 s before the host's AI
    // finishes our turn.  Informational only - the host enforces it.
    if (v.yourTurn && v.turnRemaining > 0.0f && v.turnRemaining <= 10.0f) {
        const float cx = pill.x + pill.width + 22.0f;
        const float cy = 196.0f + 9.0f;
        const float frac = std::min(1.0f, v.turnRemaining / 10.0f);
        const Color ring = v.turnRemaining < 4.0f ? Color{226, 106, 106, 255} : gold();
        DrawRing(Vector2{cx, cy}, 8.0f, 10.5f, 0.0f, 360.0f, 32, Color{0, 0, 0, 90});
        DrawRing(Vector2{cx, cy}, 8.0f, 10.5f, -90.0f, -90.0f + 360.0f * frac, 32, ring);
        const std::string secs =
            std::to_string(static_cast<int>(std::ceil(v.turnRemaining))) + "s";
        text(secs, cx + 16.0f, cy - 8.0f, 15, ring);
    }

    float y = 228.0f;
    if (v.showDeclareHint) {
        keyCenter("game_you_can_declare", 640.0f, y, 16, ok());
        y += 24.0f;
    }
    if (!v.message.empty()) {
        textCenter(v.message, 640.0f, y, 15, Color{226, 106, 106, 255});
    }
}

// ----------------------------------------------------------- actions ---
void declareButton(const GameplayView& v, HitMap& hits) {
    // Ride the widened canvas right, but stay clear of the right inset.
    const Rectangle canvas = layout::canvasRect();
    const float rightEdge = canvas.x + canvas.width - layout::safeInsets().right;
    const float x = std::min(1074.0f + layout::tableSideShift(), rightEdge - 170.0f - 16.0f);
    Rectangle r{x, 26.0f, 170.0f, 48.0f};
    if (v.canDeclare) {
        // the one moment worth shouting about: solid gold, breathing halo
        glow(r, 12.0f);
        rounded(r, 12.0f, mix(gold(), goldHi(), 0.4f));
        DrawRectangleRec(Rectangle{r.x + 12.0f, r.y + 1.0f, r.width - 24.0f, 1.0f},
                         Color{255, 255, 255, 140});  // top sheen, like PLAY
        roundedOutline(r, 12.0f, 1.0f, Color{255, 240, 200, 255});
    } else {
        // disabled reads as a quiet outline, not as a muddy gold slab
        rounded(r, 12.0f, Color{5, 20, 20, 150});
        roundedOutline(r, 12.0f, 1.0f, Color{gold().r, gold().g, gold().b, 70});
    }
    float w = keyW("game_declare", 19);
    keyText("game_declare", r.x + (r.width - w) * 0.5f, r.y + 14.0f, 19,
            v.canDeclare ? ink() : Color{cream().r, cream().g, cream().b, 95});
    if (v.canDeclare) hits.add("btn-declare", Rect{r.x, r.y, r.width, r.height});
}

// The hint that sits left of Declare during the discard phase.
void hintButton(const GameplayView& v, HitMap& hits) {
    if (!v.canHint) return;
    const Rectangle canvas = layout::canvasRect();
    const float rightEdge = canvas.x + canvas.width - layout::safeInsets().right;
    const float declareX = std::min(1074.0f + layout::tableSideShift(), rightEdge - 170.0f - 16.0f);
    Rectangle r{declareX - 120.0f - 10.0f, 26.0f, 120.0f, 48.0f};
    rounded(r, 12.0f, Color{5, 20, 20, 170});
    roundedOutline(r, 12.0f, 2.0f, Color{gold().r, gold().g, gold().b, 160});
    float w = keyW("game_hint", 19);
    keyText("game_hint", r.x + (r.width - w) * 0.5f, r.y + 14.0f, 19, goldHi());
    hits.add("btn-hint", Rect{r.x, r.y, r.width, r.height});
}

// --------------------------------------------------------------- coach --
std::vector<std::string> wrapText(const std::string& s, int size, float maxW) {
    std::vector<std::string> lines;
    std::string line, word;
    auto flush = [&] {
        if (word.empty()) return;
        const std::string cand = line.empty() ? word : line + " " + word;
        if (!line.empty() && textW(cand, size) > maxW) {
            lines.push_back(line);
            line = word;
        } else {
            line = cand;
        }
        word.clear();
    };
    for (char c : s) {
        if (c == ' ') flush();
        else word.push_back(c);
    }
    flush();
    if (!line.empty()) lines.push_back(line);
    if (lines.empty()) lines.push_back(s);
    return lines;
}

// First-game coach: a small non-blocking card on the felt, to the left of the
// East stack and under the East plate, so it covers neither the piles nor the
// hands. What to do now, what not to do, and a live maal/goal line.
void coachPanel(const GameplayView& v, HitMap& hits) {
    if (!v.coachOn) return;
    const int titleSize = 16, bodySize = 13, chipSize = 11, statSize = 11, btnSize = 12;
    const float pad = 12.0f, pw = 304.0f;
    const std::string doLab = tr("coach_do"), dontLab = tr("coach_dont");
    const std::string endLab = tr("coach_end");
    const float chipW = std::max(textW(doLab, chipSize), textW(dontLab, chipSize)) + 12.0f;
    const float tw = pw - 2.0f * pad - chipW - 8.0f;
    const std::vector<std::string> doLines = wrapText(v.coachDo, bodySize, tw);
    const std::vector<std::string> dontLines =
        v.coachDont.empty() ? std::vector<std::string>{}
                            : wrapText(v.coachDont, bodySize, tw);
    const std::vector<std::string> statLines = wrapText(v.coachStats, statSize, pw - 2.0f * pad);
    const float lineH = 17.0f, titleH = 20.0f;
    const float bh = 26.0f, bw = textW(endLab, btnSize) + 24.0f;
    float h = pad + titleH + 6.0f + static_cast<float>(doLines.size()) * lineH;
    if (!dontLines.empty()) h += 8.0f + static_cast<float>(dontLines.size()) * lineH;
    h += 8.0f + 1.0f + 6.0f + static_cast<float>(statLines.size()) * 14.0f;
    h += 8.0f + bh + pad;

    // Right of the table, left of the East stack, under the East plate.
    const Rectangle canvas = layout::canvasRect();
    const float rightEdge = canvas.x + canvas.width - layout::safeInsets().right;
    const float fanX = std::min(1234.0f + layout::tableSideShift(), rightEdge - 30.0f);
    const float x = std::max(canvas.x + layout::safeInsets().left + 8.0f,
                             fanX - 44.0f - 12.0f - pw);
    const float y = 250.0f;
    const Rectangle r{x, y, pw, h};
    rounded(Rectangle{r.x + 2.0f, r.y + 4.0f, r.width, r.height}, 12.0f, Color{0, 0, 0, 70});
    rounded(r, 12.0f, Color{5, 20, 20, 235});
    roundedOutline(r, 12.0f, 1.5f, Color{gold().r, gold().g, gold().b, 190});

    float cy = y + pad;
    text(v.coachTitle, x + pad, cy, titleSize, goldHi());
    cy += titleH + 6.0f;
    auto block = [&](const std::string& label, Color col,
                    const std::vector<std::string>& lines) {
        if (lines.empty()) return;
        const float cw = textW(label, chipSize) + 12.0f, chH = 16.0f;
        rounded(Rectangle{x + pad, cy + 1.0f, cw, chH}, chH / 2.0f,
                Color{col.r, col.g, col.b, 45});
        roundedOutline(Rectangle{x + pad, cy + 1.0f, cw, chH}, chH / 2.0f, 1.0f,
                       Color{col.r, col.g, col.b, 200});
        textCenter(label, x + pad + cw / 2.0f, cy + 3.0f, chipSize, col);
        float ty = cy;
        for (const std::string& line : lines) {
            text(line, x + pad + chipW + 8.0f, ty, bodySize, Color{cream().r, cream().g, cream().b, 240});
            ty += lineH;
        }
        cy = std::max(ty, cy + chH);
    };
    block(doLab, ok(), doLines);
    if (!dontLines.empty()) {
        cy += 8.0f;
        block(dontLab, Color{255, 138, 128, 255}, dontLines);
    }
    cy += 8.0f;
    DrawRectangle(static_cast<int>(x + pad), static_cast<int>(cy), static_cast<int>(pw - 2.0f * pad), 1,
                  Color{gold().r, gold().g, gold().b, 90});
    cy += 7.0f;
    for (const std::string& line : statLines) {
        text(line, x + pad, cy, statSize, Color{cream().r, cream().g, cream().b, 170});
        cy += 14.0f;
    }
    cy += 8.0f;
    const Rectangle b{x + pw - pad - bw, cy, bw, bh};
    rounded(b, 8.0f, Color{8, 30, 30, 220});
    roundedOutline(b, 8.0f, 1.0f, Color{gold().r, gold().g, gold().b, 160});
    textCenter(endLab, b.x + b.width / 2.0f, b.y + 6.0f, btnSize, goldHi());
    hits.add("btn-coach-end", Rect{b.x, b.y, b.width, b.height});
}

void leaveButton(HitMap& hits) {
    const Rectangle canvas = layout::canvasRect();
    const float cx = canvas.x + canvas.width - layout::safeInsets().right - 55.0f;
    Vector2 c{cx, 115.0f};
    DrawCircleV(c, 19.0f, Color{5, 20, 20, 150});
    DrawCircleLines(static_cast<int>(c.x), static_cast<int>(c.y), 19.0f, Color{gold().r, gold().g, gold().b, 120});
    std::string glyph = "\xc3\x97";  // multiplication sign
    float w = textW(glyph, 20);
    text(glyph, c.x - w * 0.5f, c.y - 11.0f, 20, cream());
    hits.add("btn-leave", Rect{c.x - 19.0f, c.y - 19.0f, 38.0f, 38.0f});
}

}  // namespace

// ----------------------------------------------------------------------
std::vector<HandSlot> handSlots(size_t count, int selected) {
    std::vector<HandSlot> slots;
    int n = static_cast<int>(count);
    slots.reserve(count);
    // The unrotated card bottom (kHandY + kCardH = 772) already hangs 52px
    // past the 720 canvas, and the outer cards' rotated bottom corners
    // reach ~19px lower still. Lift the whole hand so every rotated bottom
    // corner ends at 716: inside the canvas (4px above the screen edge;
    // bottom indices end ~708, above the gesture pill top ~710). The full
    // gesture-bar safe inset is deliberately NOT honoured here: on
    // gesture-nav phones it is ~59 design px (touch exclusion zone, not
    // the thin visible pill), and honouring it lifted the hand into the
    // stock pile (face-up card bottom at 500 at the original y0=300).
    // Bottom at 716 keeps the 10-card hand top at ~555, clear of it.
    // Draw, hit-test and drop indexing all go
    // through here, so they move together.
    float worstExtent = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f;
        const float a = std::fabs(t * kHandTilt * DEG2RAD);
        const float extent = kOriginY - (kOriginY - kCardH) * std::cos(a) +
                             kCardW * 0.5f * std::sin(a);
        worstExtent = std::max(worstExtent, extent);
    }
    const float targetBottom = 716.0f;
    const float lift = std::max(0.0f, kHandY + worstExtent - targetBottom);
    for (int i = 0; i < n; ++i) {
        float t = static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f;
        HandSlot s;
        s.topLeft.x = 640.0f - kCardW * 0.5f + t * kHandStep;
        s.topLeft.y = kHandY - lift - (i == selected ? 34.0f : 0.0f);
        s.pivot = Vector2{s.topLeft.x + kCardW * 0.5f, s.topLeft.y + kOriginY};
        s.angleDeg = t * kHandTilt;
        slots.push_back(s);
    }
    return slots;
}

int handHitTest(size_t count, int selected, Vector2 mouse) {
    std::vector<HandSlot> slots = handSlots(count, selected);
    for (int i = static_cast<int>(slots.size()) - 1; i >= 0; --i) {
        const HandSlot& s = slots[static_cast<size_t>(i)];
        float a = -s.angleDeg * DEG2RAD;
        float dx = mouse.x - s.pivot.x;
        float dy = mouse.y - s.pivot.y;
        float ux = dx * std::cos(a) - dy * std::sin(a) + s.pivot.x;
        float uy = dx * std::sin(a) + dy * std::cos(a) + s.pivot.y;
        if (ux >= s.topLeft.x && ux <= s.topLeft.x + kCardW && uy >= s.topLeft.y &&
            uy <= s.topLeft.y + kCardH) {
            return i;
        }
    }
    return -1;
}

int handDropIndex(size_t count, float x) {
    const std::vector<HandSlot> slots = handSlots(count);
    int best = 0;
    float bestDist = 1e9f;
    for (size_t i = 0; i < slots.size(); ++i) {
        const HandSlot& s = slots[i];
        const float cx =
            s.pivot.x + std::sin(s.angleDeg * DEG2RAD) * (kOriginY - kCardH * 0.5f);
        const float dist = std::fabs(x - cx);
        if (dist < bestDist) {
            bestDist = dist;
            best = static_cast<int>(i);
        }
    }
    return best;
}

void gameplay(const GameplayView& view, HitMap& hits) {
    drawTableBackground(0.16f);  // table watermark slightly stronger than menus

    // ---- top bar -------------------------------------------------------
    // Aspect-aware canvas (layout.hpp): side seats ride the extra width,
    // interactive corners honour the safe insets.
    const float shift = layout::tableSideShift();
    const Rectangle canvas = layout::canvasRect();
    const layout::SafeInsets insets = layout::safeInsets();
    const float chipX = canvas.x + 36.0f + insets.left;
    chip(chipX, 26.0f, 150.0f, "game_round",
         std::to_string(view.roundNo) + " / " + std::to_string(view.roundsTotal));
    chip(chipX + 158.0f, 26.0f, 150.0f, "stats_wins", std::to_string(view.wins));
    chip(chipX, 66.0f, 150.0f, "stake", std::to_string(view.stake));
    chip(chipX + 158.0f, 66.0f, 150.0f, "game_coins", std::to_string(view.coins));

    // ---- seats ---------------------------------------------------------
    // north
    if (view.seatCount > 2) {
        plate(view.seats[2], 640.0f - plateWidth(view.seats[2]) * 0.5f, 22.0f);
        opponentFan(Vector2{640.0f, 128.0f}, view.seats[2].cards, 0);
    }
    // west
    if (view.seatCount > 1) {
        const float westX = std::max(34.0f - shift, canvas.x + insets.left + 8.0f);
        plate(view.seats[1], westX, 190.0f);
        const float fanX = std::max(46.0f - shift, canvas.x + insets.left + 30.0f);
        opponentFan(Vector2{fanX, 412.0f}, view.seats[1].cards, 1);
    }
    // east
    if (view.seatCount > 3) {
        float w = plateWidth(view.seats[3]);
        const float eastX = std::min(1280.0f - 34.0f - w + shift,
                                     canvas.x + canvas.width - insets.right - 8.0f - w);
        plate(view.seats[3], eastX, 190.0f);
        const float fanX = std::min(1234.0f + shift,
                                    canvas.x + canvas.width - insets.right - 30.0f);
        opponentFan(Vector2{fanX, 412.0f}, view.seats[3].cards, 2);
    }
    // you
    plate(view.seats[0], canvas.x + 36.0f + insets.left, 720.0f - 30.0f - 46.0f);

    // ---- prompt --------------------------------------------------------
    prompt(view);

    // ---- table centre --------------------------------------------------
    stockPile(view, hits);
    discardPile(view, hits);

    // ---- hand ----------------------------------------------------------
    if (view.draggingCard >= 0) dropZone();
    drawHand(view);

    // ---- actions -------------------------------------------------------
    hintButton(view, hits);
    declareButton(view, hits);
    leaveButton(hits);
    coachPanel(view, hits);
}

void gameplayShutdown() { styleShutdown(); }

}  // namespace dash::px
