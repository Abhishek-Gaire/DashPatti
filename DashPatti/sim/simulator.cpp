#include "simulator.hpp"

#include <cassert>
#include <memory>
#include <set>

#include "core/ai.hpp"
#include "core/game_core.hpp"
#include "core/rules.hpp"

namespace dash {

void Simulator::checkInvariants(const GameSession& s) const {
    // 1. all 52 cards are accounted for exactly once
    std::set<int> seen;
    for (int seat = 0; seat < s.seatCount(); ++seat) {
        for (const Card& c : s.hand(seat)) {
            assert(seen.insert(cardId(c)).second && "a card is duplicated");
        }
    }
    for (const Card& c : s.stock()) assert(seen.insert(cardId(c)).second && "a card is duplicated");
    for (const Card& c : s.discardPile()) assert(seen.insert(cardId(c)).second && "a card is duplicated");
    if (s.faceUp()) assert(seen.insert(cardId(*s.faceUp())).second && "a card is duplicated");
    assert(seen.size() == 52 && "cards are missing from the table");

    // 2. hands hold 10 cards between turns, 11 mid-turn
    for (int seat = 0; seat < s.seatCount(); ++seat) {
        int n = static_cast<int>(s.hand(seat).size());
        assert(n == kCardsPerHand || n == kCardsPerHand + 1);
    }
}

MatchResult Simulator::runMatch() {
    GameSession s;
    s.newMatch(seed_, seats_, 100);

    std::vector<std::unique_ptr<AiPolicy>> policies;
    for (int i = 0; i < seats_; ++i) {
        policies.push_back(makeAi(levels_[static_cast<size_t>(i)],
                                  seed_ * 31ull + static_cast<uint64_t>(i) * 977ull + 7ull,
                                  playouts_));
    }

    MatchResult result;
    for (int round = 1; round <= kRoundsPerMatch; ++round) {
        const int maal = s.maalRank();
        int guard = 0;
        while (s.roundWinner() < 0 && guard++ < 2000) {
            const int seat = s.currentSeat();
            AiView view(s, seat);
            AiAction action = policies[static_cast<size_t>(seat)]->chooseAction(view);
            if (action.type == AiAction::Type::Declare) {
                assert(s.declare(seat, action.plan) && "the AI declared an illegal hand");
            } else if (action.type == AiAction::Type::Draw) {
                assert(s.draw(seat, action.fromDiscard ? DrawSource::Discard : DrawSource::Stock));
            } else {
                assert(s.discard(seat, action.cardIndex));
            }
            assert(s.maalRank() == maal && "the maal rank changed during the round");
            checkInvariants(s);
        }
        assert(s.roundWinner() >= 0 && "the round never ended");
        assert(s.roundNo() == round);
        if (round < kRoundsPerMatch) s.nextRound();
    }

    result.roundWins.resize(static_cast<size_t>(seats_));
    for (int i = 0; i < seats_; ++i) {
        result.roundWins[static_cast<size_t>(i)] = s.player(i).roundWins;
    }
    result.matchWinners = s.matchWinners();
    // coins move only at the end of the match
    auto transfers = s.finishMatch();
    for (const CoinTransfer& t : transfers) {
        if (t.topUp) continue;
        result.coinsPaid += t.amount;
        result.coinsReceived += t.amount;
    }
    assert(result.coinsPaid == result.coinsReceived && "coins were not conserved");
    // the dealer of a round is the winner of the previous round
    assert(s.dealer() == s.roundWinner());
    return result;
}

}  // namespace dash
