#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "core/melds.hpp"
#include "core/rules.hpp"

using namespace dash;

namespace {

Card C(const std::string& s) {
    int rank = 0;
    switch (s[0]) {
        case 'A': rank = 1; break;
        case 'T': rank = 10; break;
        case 'J': rank = 11; break;
        case 'Q': rank = 12; break;
        case 'K': rank = 13; break;
        default: rank = s[0] - '0'; break;
    }
    int suit = suitFromChar(s[1]);
    return Card{rank, suit};
}

std::vector<Card> hand(const std::vector<std::string>& cs) {
    std::vector<Card> h;
    for (const std::string& s : cs) h.push_back(C(s));
    return h;
}

// Build a plan from the hand indices.
MeldPlan planOf(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int faltu) {
    MeldPlan p;
    p.four.cards = {a, b, c, d};
    p.threeA.cards = {e, f, g};
    p.threeB.cards = {h, i, j};
    p.faltu = faltu;
    return p;
}

}  // namespace

TEST_CASE("melds: the worked examples from the rules are legal") {
    SUBCASE("four of a kind + pure heart run + spade run") {
        auto h = hand({"KS", "KH", "KD", "KC", "3H", "4H", "5H", "9S", "TS", "JS", "2D"});
        std::string reason;
        REQUIRE(validateDeclaration(h, 6, planOf(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10), &reason));
        CHECK(reason.empty());
    }

    SUBCASE("pure heart four-run + diamond run + spade run") {
        auto h = hand({"3H", "4H", "5H", "6H", "7D", "8D", "9D", "TS", "JS", "QS", "4C"});
        std::string reason;
        REQUIRE(validateDeclaration(h, 6, planOf(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10), &reason));
    }

    SUBCASE("pure heart run + four eights with a maal + spade run with a maal") {
        // maal = 6 -> both sixes are wild
        auto h = hand({"1H", "2H", "3H", "8S", "8H", "8D", "6S", "6H", "9S", "TS", "4C"});
        std::string reason;
        REQUIRE(validateDeclaration(h, 6, planOf(3, 4, 5, 6, 0, 1, 2, 7, 8, 9, 10), &reason));
    }

    SUBCASE("pure heart four-run + two sets of three") {
        auto h = hand({"AH", "2H", "3H", "4H", "7S", "7H", "7D", "9D", "9C", "9H", "2S"});
        std::string reason;
        REQUIRE(validateDeclaration(h, 6, planOf(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10), &reason));
    }
}

TEST_CASE("melds: waiting hands become winning hands") {
    // A-heart three-run + two sets + junk: one card away.
    auto base = hand({"AH", "2H", "3H", "7S", "7H", "7D", "9D", "9C", "9H", "5D"});
    SUBCASE("the drawn fourth heart completes the four-card group") {
        auto h = base;
        h.push_back(C("4H"));
        CHECK(canDeclare(h, 6));
    }
    SUBCASE("a natural fourth seven makes four of a kind") {
        auto h = base;
        h.push_back(C("7C"));
        CHECK(canDeclare(h, 6));
    }
    SUBCASE("a maal completes a set") {
        auto h = base;
        h.push_back(C("6S"));
        CHECK(canDeclare(h, 6));
    }
}

TEST_CASE("melds: illegal declarations are rejected with a reason") {
    SUBCASE("no pure suit run") {
        // 9S + maal + JS (wilded) + two sets: the runs all wild a maal.
        auto h = hand({"9S", "6H", "JS", "2H", "2D", "2C", "3S", "3H", "3D", "4D", "6S"});
        std::string reason;
        MeldPlan p = planOf(0, 1, 2, 10, 3, 4, 5, 6, 7, 8, 9);
        CHECK_FALSE(validateDeclaration(h, 6, p, &reason));
        CHECK(reason.find("maal") != std::string::npos);
    }

    SUBCASE("a mixed suit four-card run is not a meld") {
        auto h = hand({"3H", "4H", "5H", "6D", "7H", "8H", "9H", "TS", "JS", "QS", "2D"});
        std::string reason;
        MeldPlan p = planOf(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
        CHECK_FALSE(validateDeclaration(h, 7, p, &reason));
    }

    SUBCASE("a group that is neither a run nor a set") {
        auto h = hand({"3H", "4H", "5D", "6D", "7H", "8H", "9H", "TS", "JS", "QS", "2D"});
        std::string reason;
        MeldPlan p = planOf(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
        CHECK_FALSE(validateDeclaration(h, 7, p, &reason));
    }

    SUBCASE("declaring from ten cards") {
        auto h = hand({"3H", "4H", "5H", "6H", "7D", "8D", "9D", "TS", "JS", "QS"});
        std::string reason;
        MeldPlan p = planOf(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, -1);
        CHECK_FALSE(validateDeclaration(h, 7, p, &reason));
    }
}

TEST_CASE("melds: a maal card playing as itself keeps the run pure") {
    // maal = 5 -> 4H 5H 6H is a pure run even though 5H is a maal card.
    auto h = hand({"4H", "5H", "6H", "7H", "8S", "8H", "8D", "5S", "9S", "TS", "4C"});
    GroupAnalysis an = analyzeGroup(h, {0, 1, 2}, 5);
    CHECK(an.pureRun);
    CHECK(an.canRun);

    // 4H + maal(as 5H) + 6H does not count when the maal is 6 (it wilds).
    auto h2 = hand({"4H", "6H", "6C", "7H", "8S", "8H", "8D", "5S", "9S", "TS", "4C"});
    GroupAnalysis an2 = analyzeGroup(h2, {0, 1, 2}, 6);
    CHECK_FALSE(an2.pureRun);
    CHECK(an2.canRun);
}

TEST_CASE("melds: runs wrap around the ace but never around the king") {
    auto h = hand({"AH", "2H", "3H", "QH", "KH", "AS", "2S", "3S", "4S", "9D", "9C"});
    // QH KH AH is a legal run (ace high).
    GroupAnalysis an = analyzeGroup(h, {3, 4, 0}, 7);
    CHECK(an.pureRun);
    // KH AS 2S is not (no wrap-around).
    GroupAnalysis an2 = analyzeGroup(h, {4, 5, 6}, 7);
    CHECK_FALSE(an2.pureRun);
}

TEST_CASE("melds: the search finds a legal partition") {
    auto h = hand({"KS", "KH", "KD", "KC", "3H", "4H", "5H", "9S", "TS", "JS", "2D"});
    MeldPlan plan;
    REQUIRE(findValidDeclaration(h, 6, plan));
    CHECK(plan.four.cards.size() == 4);
    CHECK(plan.threeA.cards.size() == 3);
    CHECK(plan.threeB.cards.size() == 3);
    CHECK(plan.faltu >= 0);
    std::string reason;
    CHECK(validateDeclaration(h, 6, plan, &reason));
}

TEST_CASE("melds: maal rank wraps K -> A and A -> 2") {
    CHECK(maalRankFor(13) == 1);
    CHECK(maalRankFor(1) == 2);
    CHECK(maalRankFor(5) == 6);
}
