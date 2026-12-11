#include "melds.hpp"

#include <cstdint>
#include <map>

#include "rules.hpp"

namespace dash {
namespace {

// Rank values used for runs: 1..13 plus ace-high 14.
// A window is a run of n consecutive values, e.g. n=3 -> {1,2,3} ... {12,13,14}.

// Does a natural rank fit a run value?  Ace fits value 1 (low) or 14 (high).
bool rankFitsValue(int rank, int value) {
    if (rank == 1) return value == 1 || value == 14;
    return rank == value;
}

// A card is a maal (joker) card when its rank equals the round's maal rank.
inline bool isMaal(const Card& c, int maalRank) { return c.rank == maalRank; }

// Can these cards be placed into distinct values of a run window?
// Small bipartite matching (at most 4 cards) solved by backtracking on
// stack arrays only — this runs per subset, so it must not allocate.
bool assignRecN(const Card* cards, int nn, int idx, int lo, int win, bool used[4]) {
    if (idx == nn) return true;
    for (int v = lo; v < lo + win; ++v) {
        if (used[v - lo] || !rankFitsValue(cards[idx].rank, v)) continue;
        used[v - lo] = true;
        if (assignRecN(cards, nn, idx + 1, lo, win, used)) return true;
        used[v - lo] = false;
    }
    return false;
}

bool assignableStack(const Card* cards, int nn, int lo, int win) {
    bool used[4] = {false, false, false, false};
    return assignRecN(cards, nn, 0, lo, win, used);
}

std::vector<int> indicesOf(uint32_t mask) {
    std::vector<int> out;
    for (int i = 0; i < 32; ++i) {
        if (mask & (1u << i)) out.push_back(i);
    }
    return out;
}

// Per-hand lookup tables of legal groups, so the partition search is cheap.
struct HandTables {
    std::map<uint32_t, bool> run3, set3, pure3, run4, set4, pure4;
};

// Can the group be a same-suit run?  Maal cards are wild (they may take any
// suit and rank).  *pure is set when the group is ALREADY a natural run,
// i.e. every card plays at its natural face (a maal card playing as itself
// keeps the run pure).
bool groupIsRunArr(const std::vector<Card>& hand, const int* idx, int n, int maalRank,
                   bool* pure) {
    if (n != 3 && n != 4) return false;

    Card all[4];
    Card naturals[4];
    int nn = 0;
    int naturalSuit = -1;
    bool suitOk = true;
    for (int k = 0; k < n; ++k) {
        const Card& c = hand[idx[k]];
        all[k] = c;
        if (isMaal(c, maalRank)) continue;
        if (naturalSuit < 0) naturalSuit = c.suit;
        else if (c.suit != naturalSuit) suitOk = false;
        naturals[nn++] = c;
    }
    if (!suitOk) return false;  // mixed suits: no same-suit run possible

    bool anyRun = false;
    for (int lo = 1; lo + n - 1 <= 14; ++lo) {
        if (nn > 0 && !assignableStack(naturals, nn, lo, n)) continue;
        anyRun = true;
        if (pure) {
            // Pure: every card, wilds included, plays at its natural face in
            // one suit.
            const int s = all[0].suit;
            bool sameSuit = true;
            for (int k = 0; k < n; ++k) {
                if (all[k].suit != s) { sameSuit = false; break; }
            }
            if (!sameSuit) continue;
            if (!assignableStack(all, n, lo, n)) continue;
            *pure = true;
        }
    }
    if (pure && !*pure) *pure = false;
    return anyRun;
}

// Can the group be n of a kind?  Maal cards are wild here too.
bool groupIsSetArr(const std::vector<Card>& hand, const int* idx, int n, int maalRank) {
    if (n != 3 && n != 4) return false;
    int rank = -1;
    for (int k = 0; k < n; ++k) {
        const Card& c = hand[idx[k]];
        if (isMaal(c, maalRank)) continue;
        if (rank < 0) rank = c.rank;
        else if (rank != c.rank) return false;
    }
    return true;  // rank<0 means an all-wild group: n of a kind of any rank
}

GroupAnalysis analyzeArr(const std::vector<Card>& hand, const int* idx, int n, int maalRank) {
    GroupAnalysis a;
    bool pure = false;
    a.canRun = groupIsRunArr(hand, idx, n, maalRank, &pure);
    a.pureRun = pure;
    a.canSet = groupIsSetArr(hand, idx, n, maalRank);
    return a;
}

GroupAnalysis analyze(const std::vector<Card>& hand, const std::vector<int>& idx, int maalRank) {
    return analyzeArr(hand, idx.data(), static_cast<int>(idx.size()), maalRank);
}

// --- cheap necessary conditions for a declaration ---------------------------
// Allocation-free prefilter in front of the partition search: most hands
// (notably random Monte-Carlo playout hands) fail one of these, and skipping
// the search changes no results because both conditions are necessary.
//   1. a natural same-suit run of 3 exists (ace low or high), and
//   2. at least 10 cards each belong to some legal 3-card group (a legal
//      4-group always contains a legal 3-subgroup, so checking triples
//      bounds the melded cards from above).

bool tripleIsRunOrSet(const Card& a, const Card& b, const Card& c, int maalRank) {
    const Card all[3] = {a, b, c};
    Card nat[3];
    int nn = 0;
    int rank = -1, suit = -1;
    bool setOk = true, suitOk = true;
    for (const Card& x : all) {
        if (isMaal(x, maalRank)) continue;
        nat[nn++] = x;
        if (rank < 0) rank = x.rank;
        else if (x.rank != rank) setOk = false;
        if (suit < 0) suit = x.suit;
        else if (x.suit != suit) suitOk = false;
    }
    if (setOk) return true;
    if (!suitOk) return false;
    for (int lo = 1; lo + 2 <= 14; ++lo)
        if (assignableStack(nat, nn, lo, 3)) return true;
    return false;
}

bool hasNaturalRun3(const std::vector<Card>& hand) {
    bool fit[4][15] = {};
    for (const Card& c : hand) {
        if (c.suit < 0 || c.suit > 3 || c.rank < 1 || c.rank > 13) continue;
        fit[c.suit][c.rank] = true;
        if (c.rank == 1) fit[c.suit][14] = true;  // ace high
    }
    for (int s = 0; s < 4; ++s)
        for (int lo = 1; lo + 2 <= 14; ++lo)
            if (fit[s][lo] && fit[s][lo + 1] && fit[s][lo + 2]) return true;
    return false;
}

int groupableCount(const std::vector<Card>& hand, int maalRank) {
    const int n = static_cast<int>(hand.size());
    bool g[16] = {};
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            for (int k = j + 1; k < n; ++k)
                if (tripleIsRunOrSet(hand[i], hand[j], hand[k], maalRank)) {
                    g[i] = g[j] = g[k] = true;
                }
    int cnt = 0;
    for (int i = 0; i < n; ++i) cnt += g[i] ? 1 : 0;
    return cnt;
}


// ---------------------------------------------------------------------------
// Meld coverage
//
// The maximum number of cards that can be grouped into valid runs / sets.
// The "pure run" variant additionally requires one group to be a natural
// suit run (no maal wilding) - which is exactly what a declaration needs.
// ---------------------------------------------------------------------------

struct GroupSet {
    std::vector<uint32_t> valid;      // groups that are a run or a set
    std::vector<uint32_t> pure;       // groups that are a natural suit run
    std::vector<uint32_t> byLow[32];  // valid groups bucketed by lowest index
};

GroupSet buildGroups(const std::vector<Card>& hand, int maalRank) {
    GroupSet gs;
    int n = static_cast<int>(hand.size());
    for (int a = 0; a < n; ++a) {
        for (int b = a + 1; b < n; ++b) {
            for (int c = b + 1; c < n; ++c) {
                const int g3[3] = {a, b, c};
                GroupAnalysis an = analyzeArr(hand, g3, 3, maalRank);
                uint32_t m3 = (1u << a) | (1u << b) | (1u << c);
                if (an.canRun || an.canSet) {
                    gs.valid.push_back(m3);
                    gs.byLow[a].push_back(m3);
                }
                if (an.pureRun) gs.pure.push_back(m3);
                for (int d = c + 1; d < n; ++d) {
                    const int g4[4] = {a, b, c, d};
                    GroupAnalysis an4 = analyzeArr(hand, g4, 4, maalRank);
                    uint32_t m4 = m3 | (1u << d);
                    if (an4.canRun || an4.canSet) {
                        gs.valid.push_back(m4);
                        gs.byLow[a].push_back(m4);
                    }
                    if (an4.pureRun) gs.pure.push_back(m4);
                }
            }
        }
    }
    return gs;
}

struct CoverSolver {
    const GroupSet& gs;
    std::vector<int> memo;
    std::vector<int> pick;

    explicit CoverSolver(const GroupSet& groups)
        : gs(groups), memo(1 << 16, -2), pick(1 << 16, -1) {}

    // Max number of cards covered by disjoint valid groups.
    int plain(uint32_t mask) {
        if (mask == 0) return 0;
        int& m = memo[mask];
        if (m != -2) return m;
        m = 0;
        int low = __builtin_ctz(mask);
        for (uint32_t g : gs.byLow[low]) {
            if ((g & mask) != g) continue;
            int v = static_cast<int>(__builtin_popcount(g)) + plain(mask & ~g);
            if (v > m) {
                m = v;
                pick[mask] = static_cast<int>(g);
            }
        }
        return m;
    }

    // Max number of cards covered when at least one group must be a pure run.
    int withPure(uint32_t mask) {
        int best = 0;
        for (uint32_t p : gs.pure) {
            if ((p & mask) != p) continue;
            int v = static_cast<int>(__builtin_popcount(p)) + plain(mask & ~p);
            if (v > best) best = v;
        }
        return best;
    }

    void collect(uint32_t mask, std::vector<MeldGroup>& out) {
        while (mask != 0 && pick[mask] >= 0) {
            uint32_t g = static_cast<uint32_t>(pick[mask]);
            out.push_back(MeldGroup{indicesOf(g)});
            mask = mask & ~g;
        }
    }
};

CoverResult bestCoverageImpl(const std::vector<Card>& hand, int maalRank, bool needPure) {
    CoverResult result;
    int n = static_cast<int>(hand.size());
    if (n == 0 || n > 16) return result;
    GroupSet gs = buildGroups(hand, maalRank);
    CoverSolver solver(gs);
    uint32_t full = (1u << n) - 1u;
    result.covered = needPure ? solver.withPure(full) : solver.plain(full);
    solver.collect(full, result.groups_detail);
    result.groups = static_cast<int>(result.groups_detail.size());
    return result;
}

}  // namespace

GroupAnalysis analyzeGroup(const std::vector<Card>& hand, const std::vector<int>& idx, int maalRank) {
    return analyze(hand, idx, maalRank);
}

bool validateDeclaration(const std::vector<Card>& hand, int maalRank, const MeldPlan& plan,
                         std::string* reason) {
    auto fail = [&](const char* msg) {
        if (reason) *reason = msg;
        return false;
    };
    if (static_cast<int>(hand.size()) != kCardsPerHand + 1) {
        return fail("a declaration needs 11 cards - draw before declaring");
    }
    if (plan.four.cards.size() != 4) return fail("the first group must hold 4 cards");
    if (plan.threeA.cards.size() != 3) return fail("the second group must hold 3 cards");
    if (plan.threeB.cards.size() != 3) return fail("the third group must hold 3 cards");
    if (plan.faltu < 0 || plan.faltu >= static_cast<int>(hand.size())) {
        return fail("no faltu (the 11th card) was chosen");
    }

    std::vector<char> used(hand.size(), 0);
    auto take = [&](const std::vector<int>& g) {
        for (int i : g) {
            if (i < 0 || i >= static_cast<int>(hand.size())) return false;
            if (used[i]) return false;
            used[i] = 1;
        }
        return true;
    };
    if (!take(plan.four.cards)) return fail("a card is used twice or out of range");
    if (!take(plan.threeA.cards)) return fail("a card is used twice or out of range");
    if (!take(plan.threeB.cards)) return fail("a card is used twice or out of range");
    if (used[plan.faltu]) return fail("a card is used twice or out of range");
    used[plan.faltu] = 1;
    for (char u : used) {
        if (!u) return fail("the 11 cards must be split into 4 + 3 + 3 + 1");
    }

    GroupAnalysis g4 = analyze(hand, plan.four.cards, maalRank);
    GroupAnalysis g3a = analyze(hand, plan.threeA.cards, maalRank);
    GroupAnalysis g3b = analyze(hand, plan.threeB.cards, maalRank);
    if (!g4.canRun && !g4.canSet) return fail("the 4-card group is neither a suit run nor four of a kind");
    if (!g3a.canRun && !g3a.canSet) return fail("the 3-card group is neither a suit run nor three of a kind");
    if (!g3b.canRun && !g3b.canSet) return fail("the 3-card group is neither a suit run nor three of a kind");
    if (!g4.pureRun && !g3a.pureRun && !g3b.pureRun) {
        return fail("a declaration needs one suit run with no maal wilding in it");
    }
    return true;
}

bool findValidDeclaration(const std::vector<Card>& hand, int maalRank, MeldPlan& out,
                          std::vector<MeldPlan>* alternatives) {
    int n = static_cast<int>(hand.size());
    if (n != kCardsPerHand + 1) return false;
    // Necessary conditions first: declarable hands always pass both, so
    // this never changes the result, only how fast "no" is reached.
    if (!hasNaturalRun3(hand) || groupableCount(hand, maalRank) < 10) return false;

    HandTables t;
    for (int a = 0; a < n; ++a) {
        for (int b = a + 1; b < n; ++b) {
            for (int c = b + 1; c < n; ++c) {
                const int g3[3] = {a, b, c};
                GroupAnalysis an = analyzeArr(hand, g3, 3, maalRank);
                uint32_t m3 = (1u << a) | (1u << b) | (1u << c);
                if (an.canRun) t.run3[m3] = true;
                if (an.canSet) t.set3[m3] = true;
                if (an.pureRun) t.pure3[m3] = true;
                for (int d = c + 1; d < n; ++d) {
                    const int g4[4] = {a, b, c, d};
                    GroupAnalysis an4 = analyzeArr(hand, g4, 4, maalRank);
                    uint32_t m4 = m3 | (1u << d);
                    if (an4.canRun) t.run4[m4] = true;
                    if (an4.canSet) t.set4[m4] = true;
                    if (an4.pureRun) t.pure4[m4] = true;
                }
            }
        }
    }

    auto groupOk = [&](uint32_t m, int size) {
        if (size == 3) return t.run3.count(m) || t.set3.count(m);
        return t.run4.count(m) || t.set4.count(m);
    };
    auto isPure = [&](uint32_t m, int size) {
        if (size == 3) return t.pure3.count(m) > 0;
        return t.pure4.count(m) > 0;
    };

    const uint32_t full = (n >= 32) ? 0xFFFFFFFFu : ((1u << n) - 1u);
    bool found = false;
    for (int f = 0; f < n && !found; ++f) {
        uint32_t rest = full & ~(1u << f);
        for (int a = 0; a < n; ++a) {
            if (!(rest & (1u << a))) continue;
            for (int b = a + 1; b < n; ++b) {
                if (!(rest & (1u << b))) continue;
                for (int c = b + 1; c < n; ++c) {
                    if (!(rest & (1u << c))) continue;
                    for (int d = c + 1; d < n; ++d) {
                        if (!(rest & (1u << d))) continue;
                        uint32_t m4 = (1u << a) | (1u << b) | (1u << c) | (1u << d);
                        if (!groupOk(m4, 4)) continue;
                        uint32_t left = rest & ~m4;  // 6 cards left
                        for (int e = 0; e < n; ++e) {
                            if (!(left & (1u << e))) continue;
                            for (int g = e + 1; g < n; ++g) {
                                if (!(left & (1u << g))) continue;
                                for (int h = g + 1; h < n; ++h) {
                                    if (!(left & (1u << h))) continue;
                                    uint32_t m3a = (1u << e) | (1u << g) | (1u << h);
                                    uint32_t m3b = left & ~m3a;
                                    if (!groupOk(m3a, 3) || !groupOk(m3b, 3)) continue;
                                    if (!isPure(m4, 4) && !isPure(m3a, 3) && !isPure(m3b, 3)) continue;

                                    MeldPlan plan;
                                    plan.four.cards = indicesOf(m4);
                                    plan.threeA.cards = indicesOf(m3a);
                                    plan.threeB.cards = indicesOf(m3b);
                                    plan.faltu = f;
                                    if (!found) {
                                        out = plan;
                                        found = true;
                                        if (!alternatives) return true;
                                    } else if (alternatives && alternatives->size() < 24) {
                                        alternatives->push_back(plan);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return found;
}

bool canDeclare(const std::vector<Card>& hand, int maalRank) {
    MeldPlan plan;
    return findValidDeclaration(hand, maalRank, plan, nullptr);
}

CoverResult bestCoverage(const std::vector<Card>& hand, int maalRank) {
    return bestCoverageImpl(hand, maalRank, false);
}

CoverResult bestCoverageWithPureRun(const std::vector<Card>& hand, int maalRank) {
    return bestCoverageImpl(hand, maalRank, true);
}

}  // namespace dash
