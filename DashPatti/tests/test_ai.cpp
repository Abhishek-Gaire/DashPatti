#include <doctest/doctest.h>

#include <vector>

#include "core/ai.hpp"
#include "core/card.hpp"
#include "core/game_core.hpp"
#include "core/melds.hpp"

using namespace dash;

namespace {

Card C(int rank, int suit) { return Card{rank, suit}; }

bool sameAction(const AiAction& a, const AiAction& b) {
    return a.type == b.type && a.fromDiscard == b.fromDiscard &&
           a.cardIndex == b.cardIndex;
}

}  // namespace

TEST_CASE("ai: scoreHand golden values on the tutorial worked hands") {
    // The four worked examples from the tutorial §2.5 (maal = 6s).
    // score = pureCovered*10000 + covered*100 + runPotential*10; each of
    // these 11-card hands melds 10 cards with a pure run, so the first
    // two components are 100000 + 1000 and only runPotential varies.
    const std::vector<Card> h1{C(13, S_Spade), C(13, S_Heart), C(13, S_Diamond),
                               C(13, S_Club),  C(3, S_Heart),  C(4, S_Heart),
                               C(5, S_Heart),  C(9, S_Spade),  C(10, S_Spade),
                               C(11, S_Spade), C(2, S_Diamond)};
    const std::vector<Card> h2{C(3, S_Heart),  C(4, S_Heart),  C(5, S_Heart),
                               C(6, S_Heart),  C(7, S_Diamond), C(8, S_Diamond),
                               C(9, S_Diamond), C(10, S_Spade), C(11, S_Spade),
                               C(12, S_Spade), C(4, S_Club)};
    // Ace-low pure run (A♥2♥3♥) carrying the declaration, maals wilding
    // in the other groups (tutorial §2.5 third row).
    const std::vector<Card> h3{C(1, S_Heart),  C(2, S_Heart), C(3, S_Heart),
                               C(8, S_Spade),  C(8, S_Heart), C(8, S_Diamond),
                               C(6, S_Spade),  C(6, S_Heart), C(9, S_Spade),
                               C(10, S_Spade), C(4, S_Club)};
    const std::vector<Card> h4{C(1, S_Heart),  C(2, S_Heart), C(3, S_Heart), C(4, S_Heart),
                               C(7, S_Spade),  C(7, S_Heart), C(7, S_Diamond),
                               C(9, S_Diamond), C(9, S_Club), C(9, S_Heart),
                               C(2, S_Spade)};

    CHECK(handValue(h1, 6) == 101060);
    CHECK(handValue(h2, 6) == 101100);
    CHECK(handValue(h3, 6) == 101060);
    CHECK(handValue(h4, 6) == 101040);
    CHECK(canDeclare(h1, 6));
    CHECK(canDeclare(h2, 6));
    CHECK(canDeclare(h3, 6));
    CHECK(canDeclare(h4, 6));
}

TEST_CASE("ai: runPotential counts an ace at both ends of a run") {
    // A-2 (ace low) and A-K (ace high) are both legal run material, and
    // the heuristic pair potential must count both. The junk tails are
    // identical (no pairs or groups among themselves beyond one maal
    // club group both hands share), so the totals must match exactly.
    const std::vector<Card> aceLow{C(1, S_Heart), C(2, S_Heart), C(5, S_Spade),
                                   C(7, S_Diamond), C(9, S_Club), C(13, S_Spade),
                                   C(4, S_Diamond), C(12, S_Diamond), C(6, S_Club),
                                   C(11, S_Club)};
    const std::vector<Card> aceHigh{C(1, S_Heart), C(13, S_Heart), C(5, S_Spade),
                                    C(7, S_Diamond), C(9, S_Club), C(13, S_Spade),
                                    C(4, S_Diamond), C(12, S_Diamond), C(6, S_Club),
                                    C(11, S_Club)};
    CHECK(handValue(aceLow, 6) == handValue(aceHigh, 6));
    CHECK(handValue(aceLow, 6) == 320);  // covered 300 (one maal group) + pair 20

    // A♥2♥3♥ also melds ace-low: the three hearts are a pure covered run.
    const std::vector<Card> aceRun{C(1, S_Heart), C(2, S_Heart), C(3, S_Heart),
                                   C(5, S_Spade), C(7, S_Diamond), C(9, S_Club),
                                   C(13, S_Spade), C(4, S_Diamond), C(12, S_Diamond),
                                   C(6, S_Club)};
    CHECK(handValue(aceRun, 6) == 30430);  // pure 3 + covered 3 + pair potential 5
}

TEST_CASE("ai: the just-picked discard is never the chosen discard") {
    bool tested = false;
    for (uint64_t seed = 1; seed <= 200 && !tested; ++seed) {
        GameSession s;
        s.newMatch(seed, 2, 100);
        const int first = s.currentSeat();
        const int second = 1 - first;
        if (!s.draw(first, DrawSource::Stock)) continue;
        if (!s.discard(first, 0)) continue;
        if (s.currentSeat() != second) continue;
        if (!s.draw(second, DrawSource::Discard)) continue;
        const int picked = s.pickupCardId();
        REQUIRE(picked >= 0);
        REQUIRE(static_cast<int>(s.hand(second).size()) == 11);

        auto policy = makeAi(AiLevel::Default, 999);
        const int hint = policy->hintDiscard(s, second);
        REQUIRE(hint >= 0);
        CHECK(cardId(s.hand(second)[static_cast<size_t>(hint)]) != picked);

        const AiAction a = policy->chooseAction(s, second);
        if (a.type == AiAction::Type::Discard) {
            CHECK(a.cardIndex >= 0);
            CHECK(cardId(s.hand(second)[static_cast<size_t>(a.cardIndex)]) != picked);
            tested = true;
        }
        // Declare is also acceptable here (pickup completed the hand);
        // keep searching seeds for a plain discard decision.
    }
    CHECK(tested);
}

TEST_CASE("ai: Default is deterministic and a hint does not perturb it") {
    GameSession s;
    s.newMatch(777, 4, 100);
    const int seat = s.currentSeat();

    auto p1 = makeAi(AiLevel::Default, 123);
    const AiAction a1 = p1->chooseAction(s, seat);
    const AiAction a2 = p1->chooseAction(s, seat);
    CHECK(sameAction(a1, a2));

    // Asking for a hint must not change the policy's next action.
    (void)p1->hintDiscard(s, seat);
    const AiAction a3 = p1->chooseAction(s, seat);
    CHECK(sameAction(a1, a3));

    // A fresh policy with the same seed makes the same decision.
    auto p2 = makeAi(AiLevel::Default, 123);
    CHECK(sameAction(a1, p2->chooseAction(s, seat)));
}

TEST_CASE("ai: Monte-Carlo is deterministic for a fixed seed") {
    GameSession s;
    s.newMatch(4242, 4, 100);
    const int seat = s.currentSeat();
    GameSession copy = s;

    auto m1 = makeAi(AiLevel::MonteCarlo, 555, 30);
    auto m2 = makeAi(AiLevel::MonteCarlo, 555, 30);
    const AiAction a1 = m1->chooseAction(s, seat);
    const AiAction a2 = m2->chooseAction(copy, seat);
    CHECK(sameAction(a1, a2));
}
