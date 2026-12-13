#include <doctest/doctest.h>

#include <algorithm>
#include <random>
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

TEST_CASE("ai: randomly constructed declarable hands all pass the fast filter") {
    // Guards the necessary-condition prefilter in findValidDeclaration:
    // hands built to be declarable (a pure run plus wilds allowed
    // elsewhere) must never be rejected by it.
    std::mt19937_64 rng(20261211);
    for (int trial = 0; trial < 300; ++trial) {
        const int maal = 1 + static_cast<int>(rng() % 13);
        bool used[52] = {};
        std::vector<Card> hand;
        auto addCard = [&](int rank, int suit) {
            const int id = cardId(Card{rank, suit});
            if (used[id]) return false;
            used[id] = true;
            hand.push_back(Card{rank, suit});
            return true;
        };
        auto addMaal = [&]() {
            for (int s = 0; s < 4; ++s)
                if (addCard(maal, s)) return true;
            return false;
        };
        auto addRun = [&](int size, bool pure) {
            const int suit = static_cast<int>(rng() % 4);
            const int lo = 1 + static_cast<int>(rng() % static_cast<uint64_t>(15 - size));
            for (int v = lo; v < lo + size; ++v) {
                const int rank = v == 14 ? 1 : v;
                if (!pure && (rng() % 3 == 0)) {
                    if (addMaal()) continue;
                }
                if (!addCard(rank, suit)) addMaal();
            }
        };
        auto addSet = [&](int size) {
            const int rank = 1 + static_cast<int>(rng() % 13);
            int suits[4] = {0, 1, 2, 3};
            for (int i = 3; i > 0; --i) std::swap(suits[i], suits[rng() % (i + 1)]);
            int placed = 0;
            for (int s : suits) {
                if (placed == size) break;
                if (addCard(rank, s)) ++placed;
            }
            while (placed < size && addMaal()) ++placed;
        };

        const bool pureFour = (rng() % 2 == 0);
        addRun(pureFour ? 4 : 3, true);
        if (pureFour) {
            addSet(3);
            (rng() % 2 == 0) ? addRun(3, false) : addSet(3);
        } else {
            (rng() % 2 == 0) ? addSet(4) : addRun(4, false);
            (rng() % 2 == 0) ? addSet(3) : addRun(3, false);
        }
        // Faltu: any unused card.
        for (int id = 0; id < 52 && static_cast<int>(hand.size()) < 11; ++id)
            if (!used[id]) addCard(cardFromId(id).rank, cardFromId(id).suit);
        REQUIRE(static_cast<int>(hand.size()) == 11);
        std::shuffle(hand.begin(), hand.end(), rng);
        CHECK(canDeclare(hand, maal));
    }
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
        const AiView view(s, second);
        const int hint = policy->hintDiscard(view);
        REQUIRE(hint >= 0);
        CHECK(cardId(s.hand(second)[static_cast<size_t>(hint)]) != picked);

        const AiAction a = policy->chooseAction(view);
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
    const AiView view(s, seat);
    const AiAction a1 = p1->chooseAction(view);
    const AiAction a2 = p1->chooseAction(view);
    CHECK(sameAction(a1, a2));

    // Asking for a hint must not change the policy's next action.
    (void)p1->hintDiscard(view);
    const AiAction a3 = p1->chooseAction(view);
    CHECK(sameAction(a1, a3));

    // A fresh policy with the same seed makes the same decision.
    auto p2 = makeAi(AiLevel::Default, 123);
    CHECK(sameAction(a1, p2->chooseAction(view)));
}

TEST_CASE("ai: Monte-Carlo is deterministic for a fixed seed") {
    GameSession s;
    s.newMatch(4242, 4, 100);
    const int seat = s.currentSeat();
    GameSession copy = s;

    auto m1 = makeAi(AiLevel::MonteCarlo, 555, 30);
    auto m2 = makeAi(AiLevel::MonteCarlo, 555, 30);
    const AiView view1(s, seat);
    const AiView view2(copy, seat);
    const AiAction a1 = m1->chooseAction(view1);
    const AiAction a2 = m2->chooseAction(view2);
    CHECK(sameAction(a1, a2));
}

TEST_CASE("ai: the AiView carries only the restricted data") {
    GameSession s;
    s.newMatch(5, 2, 100);
    const int seat = s.currentSeat();
    AiView v(s, seat);
    CHECK(v.seat == seat);
    CHECK(v.hand == s.hand(seat));
    CHECK(v.maalRank == s.maalRank());
    CHECK(v.discardCount == s.discardCount());
    CHECK(v.topDiscard == s.topDiscard());
    CHECK(v.pickupCardId == s.pickupCardId());
    CHECK(v.seatCount == s.seatCount());
    CHECK(v.session == &s);
}
