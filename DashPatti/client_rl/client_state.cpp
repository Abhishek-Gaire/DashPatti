#include "client_state.hpp"

#include <algorithm>

#include "core/rules.hpp"

namespace dash {
namespace {

Card cardFromName(const std::string& name) {
    if (name.size() < 2) return Card{0, 0};
    int rank = 0;
    switch (name[0]) {
        case 'A': rank = 1; break;
        case 'T': rank = 10; break;
        case 'J': rank = 11; break;
        case 'Q': rank = 12; break;
        case 'K': rank = 13; break;
        default: rank = name[0] - '0'; break;
    }
    int suit = suitFromChar(name[1]);
    return Card{rank, suit};
}

}  // namespace

void ClientState::reset() {
    hand.clear();
    counts.clear();
    discardPile.clear();
    stockCount = 0;
    faceUp.reset();
    maalRank = 0;
    roundNo = 1;
    currentSeat = 0;
    roundWins.clear();
    coins.clear();
    phase = Phase::Idle;
    canDeclare = false;
    plans.clear();
    selected = -1;
    message.clear();
    messageTimer = 0.0f;
    roundWinner = -1;
    matchWinners.clear();
    matchOver = false;
    shownGroups.clear();
    hasFaltu = false;
    justDrawn.clear();
}

void ClientState::refreshDeclaration() {
    canDeclare = false;
    plans.clear();
    if (static_cast<int>(hand.size()) != kCardsPerHand + 1) return;
    MeldPlan plan;
    std::vector<MeldPlan> alternatives;
    if (findValidDeclaration(hand, maalRank, plan, &alternatives)) {
        canDeclare = true;
        plans.push_back(plan);
        for (const MeldPlan& alt : alternatives) {
            if (plans.size() < 6) plans.push_back(alt);
        }
    }
}

void ClientState::apply(const Event& ev) {
    if (ev.type == "deal") {
        hand.clear();
        for (const CardInfo& c : ev.cards) hand.push_back(Card{c.rank, c.suit});
        counts = ev.counts;
        roundNo = ev.number > 0 ? ev.number : roundNo;
        stockCount = ev.number2 > 0 ? ev.number2 : stockCount;
        selected = -1;
        justDrawn.clear();
        refreshDeclaration();
        return;
    }
    if (ev.type == "maal_set") {
        maalRank = ev.number;
        faceUp = cardFromName(ev.text);
        refreshDeclaration();
        return;
    }
    if (ev.type == "turn_start") {
        if (phase == Phase::AwaitRoundNext || phase == Phase::MatchOver) return;
        currentSeat = ev.number;
        if (currentSeat == 0) {
            phase = (static_cast<int>(hand.size()) == kCardsPerHand) ? Phase::AwaitDraw : Phase::AwaitDiscard;
        } else {
            phase = Phase::Idle;
        }
        refreshDeclaration();
        return;
    }
    if (ev.type == "card_drawn") {
        counts = ev.counts;
        stockCount = ev.number;
        if (ev.text2 == "discard" && !discardPile.empty()) discardPile.erase(discardPile.begin());
        if (ev.seat == 0) {
            justDrawn.clear();
            for (const CardInfo& c : ev.cards) {
                hand.push_back(Card{c.rank, c.suit});
                justDrawn.push_back(Card{c.rank, c.suit});
            }
            phase = Phase::AwaitDiscard;
        }
        refreshDeclaration();
        return;
    }
    if (ev.type == "card_discarded") {
        counts = ev.counts;
        if (ev.seat == 0 && !ev.cards.empty()) {
            const CardInfo& c = ev.cards.back();
            for (size_t i = 0; i < hand.size(); ++i) {
                if (hand[i].rank == c.rank && hand[i].suit == c.suit) {
                    hand.erase(hand.begin() + static_cast<long>(i));
                    break;
                }
            }
            selected = -1;
        }
        if (!ev.cards.empty()) {
            discardPile.insert(discardPile.begin(), Card{ev.cards.back().rank, ev.cards.back().suit});
        }
        refreshDeclaration();
        return;
    }
    if (ev.type == "stock_reshuffled") {
        stockCount = ev.number;
        return;
    }
    if (ev.type == "declared") {
        shownGroups.clear();
        for (const std::vector<CardInfo>& g : ev.groups) {
            std::vector<Card> cards;
            for (const CardInfo& c : g) cards.push_back(Card{c.rank, c.suit});
            shownGroups.push_back(cards);
        }
        if (!ev.cards.empty()) {
            faltu = Card{ev.cards.back().rank, ev.cards.back().suit};
            hasFaltu = true;
        }
        return;
    }
    if (ev.type == "round_over") {
        roundWinner = ev.number;
        roundWins = ev.seats;
        phase = Phase::AwaitRoundNext;
        return;
    }
    if (ev.type == "match_over") {
        matchWinners = ev.seats;
        matchOver = true;
        phase = Phase::MatchOver;
        return;
    }
    if (ev.type == "coins") {
        if (ev.number != 0 || !coins.empty()) coins[0] = ev.number;
        return;
    }
    if (ev.type == "error") {
        message = ev.text;
        messageTimer = 3.0f;
        return;
    }
    if (ev.type == "match_start") {
        roundNo = ev.number > 0 ? ev.number : 1;
        stake = ev.number2 > 0 ? ev.number2 : stake;
        return;
    }
}

void ClientState::tick(float dt) {
    if (messageTimer > 0.0f) {
        messageTimer -= dt;
        if (messageTimer <= 0.0f) message.clear();
    }
}

}  // namespace dash
