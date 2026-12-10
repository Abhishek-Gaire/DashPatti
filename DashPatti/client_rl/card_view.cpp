#include "card_view.hpp"

#include <algorithm>
#include <cmath>

#include "card_art.hpp"
#include "i18n.hpp"
#include "rlgl.h"
#include "theme.hpp"

namespace dash {
namespace {

const char* kSuitGlyphs[4] = {"\xe2\x99\xa5", "\xe2\x99\xa6", "\xe2\x99\xa0", "\xe2\x99\xa3"};

Vector2 rotate(Vector2 v, float angle) {
    float c = std::cos(angle);
    float s = std::sin(angle);
    return Vector2{v.x * c - v.y * s, v.x * s + v.y * c};
}

}  // namespace

void CardFan::layout(const std::vector<Card>& hand, float centerX, float baseY, float cardW, float cardH) {
    slots_.clear();
    int n = static_cast<int>(hand.size());
    if (n == 0) return;
    float step = n > 1 ? std::min(cardW * 0.55f, 620.0f / static_cast<float>(n - 1)) : 0.0f;
    float totalW = cardW + step * static_cast<float>(n - 1);
    float startX = centerX - totalW * 0.5f;
    float mid = (n - 1) * 0.5f;
    for (int i = 0; i < n; ++i) {
        CardSlot slot;
        float t = i - mid;
        slot.angle = static_cast<float>(t) * 0.035f;
        slot.center = Vector2{startX + cardW * 0.5f + step * static_cast<float>(i),
                              baseY - 0.012f * static_cast<float>(n) * static_cast<float>(n) * 0.02f -
                                  std::fabs(t) * 1.6f};
        slot.rect = Rectangle{slot.center.x - cardW * 0.5f, slot.center.y - cardH * 0.5f, cardW, cardH};
        slots_.push_back(slot);
    }
}

int CardFan::hitTest(Vector2 mouse) const {
    for (int i = static_cast<int>(slots_.size()) - 1; i >= 0; --i) {
        const CardSlot& slot = slots_[static_cast<size_t>(i)];
        Vector2 delta{mouse.x - slot.center.x, mouse.y - slot.center.y};
        Vector2 local = rotate(delta, -slot.angle);
        if (std::fabs(local.x) <= slot.rect.width * 0.5f && std::fabs(local.y) <= slot.rect.height * 0.5f) {
            return i;
        }
    }
    return -1;
}

void CardFan::draw(const std::vector<Card>& hand, int selected, int maalRank, int skipIndex) const {
    for (size_t i = 0; i < hand.size() && i < slots_.size(); ++i) {
        if (static_cast<int>(i) == skipIndex) continue;
        const CardSlot& slot = slots_[i];
        const Card& card = hand[i];
        bool maal = card.rank == maalRank;
        float lift = (static_cast<int>(i) == selected) ? 22.0f : 0.0f;

        rlPushMatrix();
        rlTranslatef(slot.center.x, slot.center.y - lift, 0.0f);
        rlRotatef(slot.angle * 57.2958f, 0.0f, 0.0f, 1.0f);

        Rectangle r{-slot.rect.width * 0.5f, -slot.rect.height * 0.5f, slot.rect.width, slot.rect.height};
        if (maal) {
            // Maal cards glow: a golden frame around the card.
            DrawRectangleRounded(Rectangle{r.x - 5, r.y - 5, r.width + 10, r.height + 10}, 0.12f, 8,
                                 theme::gold());
        }
        if (!card_art::draw(card, r)) {
            DrawRectangleRounded(r, 0.10f, 8, theme::cardFace());
            DrawRectangleRoundedLines(r, 0.10f, 8, theme::cardEdge());

            std::string rank(1, rankChar(card.rank));
            Color sc = theme::suitChar(card.suit);
            i18n::drawRaw(rank, r.x + 8, r.y + 26, 22, sc);
            i18n::drawRaw(kSuitGlyphs[card.suit & 3], r.x + r.width * 0.5f - 16,
                          r.y + r.height * 0.5f + 22, 34, sc);
            i18n::drawRaw(kSuitGlyphs[card.suit & 3], r.x + r.width - 26, r.y + r.height - 12, 20, sc);
        }
        if (static_cast<int>(i) == selected) {
            DrawRectangleRoundedLines(Rectangle{r.x - 6, r.y - 6, r.width + 12, r.height + 12}, 0.12f, 8,
                                      theme::accent());
        }
        rlPopMatrix();
    }
}

}  // namespace dash
