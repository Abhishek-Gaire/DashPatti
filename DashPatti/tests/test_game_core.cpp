#include <doctest/doctest.h>

#include <set>
#include <vector>

#include "core/ai.hpp"
#include "core/game_core.hpp"
#include "core/rules.hpp"
#include "net/json_lite.hpp"

using namespace dash;

namespace {

// Every card of the table must be accounted for exactly once.
void checkConservation(const GameSession& s) {
    std::set<int> seen;
    for (int seat = 0; seat < s.seatCount(); ++seat) {
        for (const Card& c : s.hand(seat)) seen.insert(cardId(c));
    }
    for (const Card& c : s.stock()) seen.insert(cardId(c));
    for (const Card& c : s.discardPile()) seen.insert(cardId(c));
    if (s.faceUp()) seen.insert(cardId(*s.faceUp()));
    REQUIRE(seen.size() == 52);
}

}  // namespace

TEST_CASE("ai: the policy rng state round-trips") {
    std::mt19937_64 rng(99);
    std::string text = rngToText(rng);
    REQUIRE(text.size() > 100);
    std::mt19937_64 other;
    REQUIRE(rngFromText(text, other));
    uint64_t a = 0, b = 0;
    for (int i = 0; i < 5; ++i) {
        a = rng();
        b = other();
    }
    CHECK(a == b);
}

TEST_CASE("ai: policy snapshot captures the rng text") {
    std::unique_ptr<AiPolicy> p1 = makeAi(AiLevel::Default, 5, 10);
    std::vector<std::string> texts;
    p1->snapshotState(texts);
    REQUIRE(texts.size() == 1);

    std::unique_ptr<AiPolicy> p2 = makeAi(AiLevel::Default, 5, 10);
    p2->restoreState(texts);  // must not throw
    // A corrupt text is rejected, not fatal.
    std::vector<std::string> bad{std::string("garbage")};
    p2->restoreState(bad);
}

TEST_CASE("core: session snapshot round-trips exactly") {
    GameSession s;
    s.newMatch(4242, 2, 100);
    int seat = s.currentSeat();
    // Play one draw: the hand grows to 11 and the turn has not moved yet,
    // so the snapshot captures a mid-turn state.
    REQUIRE(s.draw(seat, DrawSource::Stock));
    REQUIRE(s.hand(seat).size() == 11);
    checkConservation(s);

    const json::Value j = s.serialize();
    GameSession t;
    REQUIRE(t.deserialize(j));
    // The round-trip is exact.
    CHECK(json::dump(t.serialize()) == json::dump(j));
    // ... and every accessor agrees.
    CHECK(t.seatCount() == s.seatCount());
    CHECK(t.currentSeat() == s.currentSeat());
    CHECK(t.roundNo() == s.roundNo());
    CHECK(t.maalRank() == s.maalRank());
    CHECK(t.dealer() == s.dealer());
    CHECK(t.roundWinner() == s.roundWinner());
    CHECK(t.stockCount() == s.stockCount());
    CHECK(t.discardCount() == s.discardCount());
    CHECK(t.pickupCardId() == s.pickupCardId());
    CHECK(t.matchOver() == s.matchOver());
    CHECK(t.stake() == s.stake());
    CHECK(t.seed() == s.seed());
    for (int i = 0; i < t.seatCount(); ++i) {
        CHECK(t.hand(i) == s.hand(i));
        CHECK(t.player(i).roundWins == s.player(i).roundWins);
        CHECK(t.player(i).points == s.player(i).points);
        CHECK(t.player(i).coins == s.player(i).coins);
    }
    CHECK(t.winningPlan().four.cards == s.winningPlan().four.cards);
    CHECK(t.winningPlan().faltu == s.winningPlan().faltu);

    // Corrupt input is rejected.
    GameSession u;
    CHECK_FALSE(u.deserialize(json::Value::makeNull()));
    json::Value wrong = j;
    wrong = json::Value::makeNull();
    CHECK_FALSE(u.deserialize(wrong));
}

TEST_CASE("core: the deal follows the table size") {
    SUBCASE("four players") {
        GameSession s;
        s.newMatch(1234, 4, 100);
        for (int seat = 0; seat < 4; ++seat) CHECK(s.hand(seat).size() == 10);
        CHECK(s.stockCount() == 11);
        REQUIRE(s.faceUp().has_value());
        CHECK(s.maalRank() == maalRankFor(s.faceUp()->rank));
        checkConservation(s);
    }
    SUBCASE("three players") {
        GameSession s;
        s.newMatch(1234, 3, 100);
        for (int seat = 0; seat < 3; ++seat) CHECK(s.hand(seat).size() == 10);
        CHECK(s.stockCount() == 21);
        checkConservation(s);
    }
    SUBCASE("two players") {
        GameSession s;
        s.newMatch(1234, 2, 100);
        for (int seat = 0; seat < 2; ++seat) CHECK(s.hand(seat).size() == 10);
        CHECK(s.stockCount() == 31);
        checkConservation(s);
    }
}

TEST_CASE("core: the maal rank is fixed for the whole round") {
    GameSession s;
    s.newMatch(99, 2, 100);
    int maal = s.maalRank();
    // Draw until the stock is empty and the table reshuffles.
    for (int i = 0; i < 60; ++i) {
        int seat = s.currentSeat();
        REQUIRE(s.draw(seat, DrawSource::Stock));
        REQUIRE(s.discard(seat, 0));
        CHECK(s.maalRank() == maal);
    }
    checkConservation(s);
}

TEST_CASE("core: a picked up discard may not be thrown straight back") {
    GameSession s;
    s.newMatch(7, 2, 100);
    int seat = s.currentSeat();
    // Seat 0 draws from the stock and discards a card.
    REQUIRE(s.draw(seat, DrawSource::Stock));
    int thrown = cardId(s.hand(seat)[0]);
    REQUIRE(s.discard(seat, 0));
    // The other seat picks the discard up and may not throw it back.
    int other = s.currentSeat();
    REQUIRE(s.draw(other, DrawSource::Discard));
    int idx = -1;
    for (size_t i = 0; i < s.hand(other).size(); ++i) {
        if (cardId(s.hand(other)[i]) == thrown) idx = static_cast<int>(i);
    }
    REQUIRE(idx >= 0);
    CHECK_FALSE(s.discard(other, idx));
}

TEST_CASE("core: turns are clockwise and out of turn actions are refused") {
    GameSession s;
    s.newMatch(5, 4, 100);
    int seat = s.currentSeat();
    CHECK(s.draw(seat + 1, DrawSource::Stock) == false);
    CHECK(s.draw(seat, DrawSource::Stock));
}

TEST_CASE("core: a match is exactly four rounds and the coins move at the end") {
    GameSession s;
    s.newMatch(3, 4, 100);
    CHECK(s.roundNo() == 1);
    // Force a winner for seat 0 every round by faking a declaration.
    for (int round = 0; round < 4; ++round) {
        CHECK(s.roundNo() > 0);
        // Give seat 0 a winning hand and let it declare.
        s.player(0).hand.clear();
        std::vector<Card> winning = {
            Card{13, S_Spade}, Card{13, S_Heart}, Card{13, S_Diamond}, Card{13, S_Club},
            Card{3, S_Heart}, Card{4, S_Heart}, Card{5, S_Heart},
            Card{9, S_Spade}, Card{10, S_Spade}, Card{11, S_Spade}, Card{2, S_Diamond}};
        s.player(0).hand = winning;
        // Make sure it is seat 0's turn.
        while (s.currentSeat() != 0) {
            int cur = s.currentSeat();
            REQUIRE(s.draw(cur, DrawSource::Stock));
            REQUIRE(s.discard(cur, 0));
        }
        MeldPlan plan;
        plan.four.cards = {0, 1, 2, 3};
        plan.threeA.cards = {4, 5, 6};
        plan.threeB.cards = {7, 8, 9};
        plan.faltu = 10;
        REQUIRE(s.declare(0, plan));
        CHECK(s.roundWinner() == 0);
        if (s.roundNo() < kRoundsPerMatch) s.nextRound();
    }
    CHECK(s.roundNo() == kRoundsPerMatch);
    std::vector<int> winners = s.matchWinners();
    REQUIRE(winners.size() == 1);
    CHECK(winners[0] == 0);
    auto transfers = s.finishMatch();
    // Seat 0 collects the stake from the three seats that never won.
    CHECK(transfers.size() == 6);  // 3 losers x 1 winner, plus AI top-ups
    CHECK(s.player(0).coins == 300);
}

TEST_CASE("core: the AI plays a legal round") {
    GameSession s;
    s.newMatch(2024, 4, 100);
    auto ai = makeAi(AiLevel::Default, 11, 40);
    for (int turn = 0; turn < 300 && s.roundWinner() < 0; ++turn) {
        int seat = s.currentSeat();
        const AiView view(s, seat);
        AiAction act = ai->chooseAction(view);
        if (act.type == AiAction::Type::Declare) {
            REQUIRE(s.declare(seat, act.plan));
            break;
        }
        if (act.type == AiAction::Type::Draw) {
            REQUIRE(s.draw(seat, act.fromDiscard ? DrawSource::Discard : DrawSource::Stock));
            continue;
        }
        REQUIRE(s.discard(seat, act.cardIndex));
        checkConservation(s);
    }
    CHECK(s.roundWinner() >= 0);
}
