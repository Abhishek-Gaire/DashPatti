#include "client_state.hpp"

#include "core/rules.hpp"
#include "net/json_lite.hpp"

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
    hostHand.clear();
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
    hintIndex = -1;
    turnElapsed = 0.0f;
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
    if (static_cast<int>(hostHand.size()) != kCardsPerHand + 1) return;
    MeldPlan plan;
    std::vector<MeldPlan> alternatives;
    if (findValidDeclaration(hostHand, maalRank, plan, &alternatives)) {
        canDeclare = true;
        plans.push_back(plan);
        for (const MeldPlan& alt : alternatives) {
            if (plans.size() < 6) plans.push_back(alt);
        }
    }
}

void ClientState::moveCard(int from, int to) {
    const int n = static_cast<int>(hand.size());
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
    const Card moved = hand[static_cast<size_t>(from)];
    hand.erase(hand.begin() + from);
    hand.insert(hand.begin() + to, moved);
    // the raised card stays raised wherever it ends up
    if (selected == from) selected = to;
    else if (from < selected && selected <= to) --selected;
    else if (to <= selected && selected < from) ++selected;
}

int ClientState::indexOf(const Card& card) const {
    for (size_t i = 0; i < hand.size(); ++i)
        if (hand[i] == card) return static_cast<int>(i);
    return -1;
}

int ClientState::hostIndex(int handIndex) const {
    if (handIndex < 0 || handIndex >= static_cast<int>(hand.size())) return -1;
    for (size_t i = 0; i < hostHand.size(); ++i)
        if (hostHand[i] == hand[static_cast<size_t>(handIndex)]) return static_cast<int>(i);
    return -1;
}

void ClientState::apply(const Event& ev) {
    if (ev.type == "welcome") {
        if (!ev.seats.empty()) {
            seatCount = static_cast<int>(ev.seats.size());
            // Keep wallets the app seeded before the match (the room only
            // reports final balances in the coins event).
            if (static_cast<int>(coins.size()) != seatCount)
                coins.assign(static_cast<size_t>(seatCount), 0);
            roundWins.assign(static_cast<size_t>(seatCount), 0);
        }
        return;
    }
    if (ev.type == "deal") {
        hand.clear();
        hostHand.clear();
        discardPile.clear();
        shownGroups.clear();  // last round's winning cards
        hasFaltu = false;
        // A spectator never stores cards, even if a host sent some.
        if (localSeat >= 0) {
            for (const CardInfo& c : ev.cards) hand.push_back(Card{c.rank, c.suit});
        }
        hostHand = hand;
        counts = ev.counts;
        roundNo = ev.number > 0 ? ev.number : roundNo;
        stockCount = ev.number2 > 0 ? ev.number2 : stockCount;
        selected = -1;
        hintIndex = -1;
        justDrawn.clear();
        phase = Phase::Idle;  // a fresh deal ends any round-over wait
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
        // The room re-emits turn_start while a turn waits: only a real turn
        // change (or the first announcement) restarts the idle clock.
        const bool newTurn = ev.number != currentSeat || phase == Phase::Idle;
        currentSeat = ev.number;
        if (newTurn) {
            turnElapsed = 0.0f;
            hintIndex = -1;
        }
        if (ourTurn()) {
            phase = (static_cast<int>(hand.size()) == kCardsPerHand) ? Phase::AwaitDraw : Phase::AwaitDiscard;
        } else {
            phase = Phase::Idle;
        }
        refreshDeclaration();
        return;
    }
    if (ev.type == "card_drawn") {
        hintIndex = -1;
        counts = ev.counts;
        stockCount = ev.number;
        if (ev.text2 == "discard" && !discardPile.empty()) discardPile.erase(discardPile.begin());
        if (ev.seat == localSeat) {
            justDrawn.clear();
            for (const CardInfo& c : ev.cards) {
                hand.push_back(Card{c.rank, c.suit});
                hostHand.push_back(Card{c.rank, c.suit});
                justDrawn.push_back(Card{c.rank, c.suit});
            }
            phase = Phase::AwaitDiscard;
        }
        refreshDeclaration();
        return;
    }
    if (ev.type == "card_discarded") {
        hintIndex = -1;
        counts = ev.counts;
        if (ev.seat == localSeat && !ev.cards.empty()) {
            const CardInfo& c = ev.cards.back();
            const Card gone{c.rank, c.suit};
            for (std::vector<Card>* cards : {&hand, &hostHand}) {
                for (size_t i = 0; i < cards->size(); ++i) {
                    if ((*cards)[i] == gone) {
                        cards->erase(cards->begin() + static_cast<long>(i));
                        break;
                    }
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
    if (ev.type == "hint") {
        hintIndex = ev.number;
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
        // Each seat's coins event carries only that seat's final wallet.
        if (localSeat >= 0 && localSeat < static_cast<int>(coins.size()))
            coins[static_cast<size_t>(localSeat)] = ev.number;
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

void ClientState::applySnapshot(const std::string& text) {
    const json::Value root = json::parse(text);
    if (root.type != json::Value::Type::Object) return;
    auto cardOf = [](const json::Value& v) {
        return Card{v.get("rank").asInt(0), v.get("suit").asInt(0)};
    };

    reset();
    seatCount = root.get("seatCount").asInt(seatCount);
    if (seatCount > 0) {
        coins.assign(static_cast<size_t>(seatCount), 0);
        roundWins.assign(static_cast<size_t>(seatCount), 0);
    }
    stake = root.get("stake").asInt(stake);
    roundNo = root.get("roundNo").asInt(roundNo);
    stockCount = root.get("stock").asInt(0);
    maalRank = root.get("maalRank").asInt(0);
    currentSeat = root.get("currentSeat").asInt(0);
    roundWinner = root.get("roundWinner").asInt(-1);

    hand.clear();
    // Spectator snapshots carry an empty hand from our host; enforce it
    // here too so a spectator can never hold cards.
    if (localSeat >= 0) {
        for (const json::Value& c : root.get("hand").asArray()) hand.push_back(cardOf(c));
    }
    hostHand = hand;
    counts.clear();
    for (const json::Value& c : root.get("counts").asArray()) counts.push_back(c.asInt(0));
    // The snapshot lists the pile oldest first; the mirror keeps newest first.
    discardPile.clear();
    const json::Array pile = root.get("discardPile").asArray();
    for (auto it = pile.rbegin(); it != pile.rend(); ++it) discardPile.push_back(cardOf(*it));
    roundWins.clear();
    for (const json::Value& c : root.get("roundWins").asArray())
        roundWins.push_back(c.asInt(0));
    if (localSeat >= 0 && localSeat < static_cast<int>(coins.size()))
        coins[static_cast<size_t>(localSeat)] = root.get("myCoins").asInt(0);

    const json::Value& face = root.get("faceUp");
    if (face.type == json::Value::Type::Object) faceUp = cardOf(face);

    matchOver = root.get("matchOver").asBool(false);
    if (matchOver) {
        phase = Phase::MatchOver;
    } else if (root.get("roundOver").asBool(false)) {
        phase = Phase::AwaitRoundNext;
    } else if (ourTurn()) {
        phase = (static_cast<int>(hand.size()) == kCardsPerHand) ? Phase::AwaitDraw
                                                                  : Phase::AwaitDiscard;
    } else {
        phase = Phase::Idle;
    }
    refreshDeclaration();
}

void ClientState::tick(float dt) {
    if (messageTimer > 0.0f) {
        messageTimer -= dt;
        if (messageTimer <= 0.0f) message.clear();
    }
    if (ourTurn() && (phase == Phase::AwaitDraw || phase == Phase::AwaitDiscard))
        turnElapsed += dt;
}

}  // namespace dash
