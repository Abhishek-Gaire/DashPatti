#include "ai.hpp"

#include <algorithm>
#include <sstream>
#include <random>

#include "melds.hpp"
#include "rules.hpp"

namespace dash {
namespace {

// How close is this hand to a legal declaration?
struct HandScore {
    int pureCovered = 0;   // cards groupable together with a pure suit run
    int covered = 0;       // cards groupable into any runs / sets
    int runPotential = 0;  // cards that sit in a same-suit adjacent pair
};

bool ranksAdjacent(int a, int b) {
    if (a > b) std::swap(a, b);
    if (b - a == 1) return true;
    return a == 1 && b == 13;  // ace low next to the king (ace high)
}

HandScore scoreHandDetailed(const std::vector<Card>& hand, int maalRank) {
    HandScore s;
    s.pureCovered = bestCoverageWithPureRun(hand, maalRank).covered;
    s.covered = bestCoverage(hand, maalRank).covered;
    std::vector<char> marked(hand.size(), 0);
    for (size_t i = 0; i < hand.size(); ++i) {
        for (size_t j = i + 1; j < hand.size(); ++j) {
            if (hand[i].suit != hand[j].suit) continue;
            if (!ranksAdjacent(hand[i].rank, hand[j].rank)) continue;
            marked[i] = 1;
            marked[j] = 1;
        }
    }
    for (char m : marked) s.runPotential += m ? 1 : 0;
    return s;
}

// One number to compare hands: a declaration-ready hand always beats a
// hand that merely groups cards.
int scoreHand(const std::vector<Card>& hand, int maalRank) {
    HandScore s = scoreHandDetailed(hand, maalRank);
    return s.pureCovered * 10000 + s.covered * 100 + s.runPotential * 10;
}

// Which card hurts least to throw away.  A card picked up from the
// discard pile on this turn may not be thrown straight back.
int chooseDiscardIndex(const std::vector<Card>& hand, int maalRank, int forbiddenCardId = -1) {
    int best = -1;
    long long bestScore = -1;
    for (size_t i = 0; i < hand.size(); ++i) {
        if (forbiddenCardId >= 0 && cardId(hand[i]) == forbiddenCardId) continue;
        std::vector<Card> rest = hand;
        rest.erase(rest.begin() + static_cast<long>(i));
        long long score = static_cast<long long>(scoreHand(rest, maalRank)) * 1000 - hand[i].rank;
        if (score > bestScore) {
            bestScore = score;
            best = static_cast<int>(i);
        }
    }
    if (best < 0 && !hand.empty()) best = 0;
    return best;
}

}  // namespace

int handValue(const std::vector<Card>& hand, int maalRank) { return scoreHand(hand, maalRank); }

int AiPolicy::hintDiscard(const AiView& view) const {
    if (view.seat < 0 || view.seat >= view.seatCount) return -1;
    return chooseDiscardIndex(view.hand, view.maalRank, view.pickupCardId);
}

AiView::AiView(const GameSession& s, int seat_) : hand(s.hand(seat_)) {
    seat = seat_;
    maalRank = s.maalRank();
    discardCount = s.discardCount();
    topDiscard = s.topDiscard();
    pickupCardId = s.pickupCardId();
    seatCount = s.seatCount();
    session = &s;  // for Monte-Carlo playout clones only
}

namespace {

// ---------------------------------------------------------------- Default --

class DefaultPolicy : public AiPolicy {
public:
    explicit DefaultPolicy(uint64_t seed) : rng_(seed) {}

    AiLevel level() const override { return AiLevel::Default; }

    AiAction chooseAction(const AiView& view) override {
        const std::vector<Card>& hand = view.hand;
        const int maal = view.maalRank;

        if (static_cast<int>(hand.size()) == kCardsPerHand + 1) {
            MeldPlan plan;
            if (findValidDeclaration(hand, maal, plan)) {
                AiAction a;
                a.type = AiAction::Type::Declare;
                a.plan = plan;
                return a;
            }
            AiAction a;
            a.type = AiAction::Type::Discard;
            a.cardIndex = chooseDiscardIndex(hand, maal, view.pickupCardId);
            return a;
        }

        AiAction a;
        a.type = AiAction::Type::Draw;
        a.fromDiscard = false;
        if (view.discardCount > 0) {
            Card top = *view.topDiscard;
            std::vector<Card> with = hand;
            with.push_back(top);
            int gain = scoreHand(with, maal) - scoreHand(hand, maal);
            if (gain >= 20) a.fromDiscard = true;  // the pickup clearly helps
        }
        return a;
    }

    void snapshotState(std::vector<std::string>& out) const override {
        out.push_back(rngToText(rng_));
    }

    void restoreState(const std::vector<std::string>& state) override {
        if (!state.empty() && rngFromText(state[0], rng_)) return;
    }

private:
    std::mt19937_64 rng_;
};

// ------------------------------------------------------------ Monte-Carlo --

class MonteCarloPolicy : public AiPolicy {
public:
    MonteCarloPolicy(uint64_t seed, int playouts)
        : rng_(seed), playouts_(std::max(4, playouts)) {}

    AiLevel level() const override { return AiLevel::MonteCarlo; }

    AiAction chooseAction(const AiView& view) override {
        const int seat = view.seat;
        const std::vector<Card>& hand = view.hand;
        const int maal = view.maalRank;

        if (static_cast<int>(hand.size()) == kCardsPerHand + 1) {
            MeldPlan plan;
            if (findValidDeclaration(hand, maal, plan)) {
                AiAction a;
                a.type = AiAction::Type::Declare;
                a.plan = plan;
                return a;
            }
            std::vector<int> candidates = discardCandidates(hand, maal, view.pickupCardId);
            // The simulations clone the full session (view.session); the
            // view only restricts what the decisions read.
            const GameSession& base = *view.session;
            double best = -1.0;
            int bestIdx = candidates.empty() ? 0 : candidates.front();
            for (int idx : candidates) {
                double w = winRateAfterDiscard(base, seat, idx);
                if (w > best) {
                    best = w;
                    bestIdx = idx;
                }
            }
            AiAction a;
            a.type = AiAction::Type::Discard;
            a.cardIndex = bestIdx;
            return a;
        }

        const GameSession& base = *view.session;
        double stockRate = winRateAfterDraw(base, seat, false);
        double discardRate = view.discardCount > 0 ? winRateAfterDraw(base, seat, true) : -1.0;
        AiAction a;
        a.type = AiAction::Type::Draw;
        a.fromDiscard = discardRate > stockRate;
        return a;
    }

private:
    std::vector<int> discardCandidates(const std::vector<Card>& hand, int maal, int forbidden) const {
        std::vector<std::pair<int, int>> scored;  // (score, index)
        for (size_t i = 0; i < hand.size(); ++i) {
            if (forbidden >= 0 && cardId(hand[i]) == forbidden) continue;
            std::vector<Card> rest = hand;
            rest.erase(rest.begin() + static_cast<long>(i));
            scored.emplace_back(static_cast<int>(scoreHand(rest, maal)), static_cast<int>(i));
        }
        std::sort(scored.begin(), scored.end(),
                  [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
                      return a.first > b.first;
                  });
        std::vector<int> out;
        for (size_t i = 0; i < scored.size() && i < 6; ++i) out.push_back(scored[i].second);
        return out;
    }

    GameSession makeSim(const GameSession& base, int seat) {
        GameSession sim = base;
        sim.shuffleHiddenCards(seat, rng_());
        return sim;
    }

    void snapshotState(std::vector<std::string>& out) const override {
        out.push_back(rngToText(rng_));
    }

    void restoreState(const std::vector<std::string>& state) override {
        if (!state.empty() && rngFromText(state[0], rng_)) return;
    }

    double winRateAfterDraw(const GameSession& base, int seat, bool fromDiscard) {
        int wins = 0;
        int runs = 0;
        for (int i = 0; i < playouts_; ++i) {
            GameSession sim = makeSim(base, seat);
            if (!sim.draw(seat, fromDiscard ? DrawSource::Discard : DrawSource::Stock)) continue;
            int idx = chooseDiscardIndex(sim.hand(seat), sim.maalRank(), sim.pickupCardId());
            if (idx < 0 || !sim.discard(seat, idx)) continue;
            ++runs;
            if (playout(sim, seat)) ++wins;
        }
        return runs ? static_cast<double>(wins) / runs : 0.0;
    }

    double winRateAfterDiscard(const GameSession& base, int seat, int cardIndex) {
        int wins = 0;
        int runs = 0;
        for (int i = 0; i < playouts_; ++i) {
            // The view is already post-draw (11 cards): discard the
            // candidate directly in the determinized clone.
            GameSession sim = makeSim(base, seat);
            if (!sim.discard(seat, cardIndex)) continue;
            ++runs;
            if (playout(sim, seat)) ++wins;
        }
        return runs ? static_cast<double>(wins) / runs : 0.0;
    }

    // Random-but-legal continuation of the round; true when seat wins it.
    bool playout(GameSession& sim, int seat) {
        int guard = 0;
        while (sim.roundWinner() < 0 && guard++ < 600) {
            int cur = sim.currentSeat();
            bool pickup = sim.discardCount() > 0 && (rng_() % 100) < 25;
            if (!sim.draw(cur, pickup ? DrawSource::Discard : DrawSource::Stock)) break;
            if (static_cast<int>(sim.hand(cur).size()) == kCardsPerHand + 1) {
                MeldPlan plan;
                bool declared = false;
                if (findValidDeclaration(sim.hand(cur), sim.maalRank(), plan) && (rng_() % 100) < 75) {
                    declared = sim.declare(cur, plan);
                }
                if (declared) continue;
                int n = static_cast<int>(sim.hand(cur).size());
                int start = static_cast<int>(rng_() % static_cast<uint64_t>(n));
                bool ok = false;
                for (int k = 0; k < n; ++k) {
                    int j = (start + k) % n;
                    if (sim.discard(cur, j)) {
                        ok = true;
                        break;
                    }
                }
                if (!ok) break;
            }
        }
        return sim.roundWinner() == seat;
    }

    std::mt19937_64 rng_;
    int playouts_;
};

}  // namespace

std::string rngToText(const std::mt19937_64& rng) {
    std::ostringstream os;
    os << rng;
    return os.str();
}

bool rngFromText(const std::string& text, std::mt19937_64& out) {
    if (text.empty() || text.size() > 16384) return false;
    try {
        std::istringstream is(text);
        std::mt19937_64 candidate;
        is >> candidate;
        if (is.fail()) return false;
        is >> std::ws;
        if (!is.eof()) return false;  // trailing junk
        // Only accept our own canonical form.
        std::ostringstream os;
        os << candidate;
        if (os.str() != text) return false;
        out = candidate;
        return true;
    } catch (...) {
        return false;
    }
}

std::unique_ptr<AiPolicy> makeAi(AiLevel lvl, uint64_t seed, int playouts) {
    if (lvl == AiLevel::MonteCarlo) {
        return std::make_unique<MonteCarloPolicy>(seed, playouts);
    }
    return std::make_unique<DefaultPolicy>(seed);
}

}  // namespace dash
