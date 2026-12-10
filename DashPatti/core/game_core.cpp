#include "game_core.hpp"

#include <algorithm>
#include <random>

#include "deck.hpp"
#include "rules.hpp"

namespace dash {

void GameSession::newMatch(uint64_t seed, int seats, int stake) {
    seed_ = seed;
    stake_ = std::min(kStakeMax, std::max(kStakeMin, stake));
    players_.clear();
    for (int s = 0; s < seats; ++s) {
        Player p;
        p.seat = s;
        players_.push_back(p);
    }
    roundNo_ = 0;
    matchOver_ = false;
    roundWinner_ = -1;
    // The first dealer is the highest-numbered seat (East on a 4-player table).
    dealer_ = seats - 1;
    lastError_.clear();
    dealRound();
}

void GameSession::dealRound() {
    roundNo_++;
    Deck deck;
    deck.shuffle(seed_ * 1000003ull + static_cast<uint64_t>(roundNo_) * 7919ull);

    for (Player& p : players_) p.hand.clear();
    stock_.clear();
    discard_.clear();
    faceUp_.reset();
    roundWinner_ = -1;
    winningPlan_ = MeldPlan{};
    pickupCardId_ = -1;
    reshuffled_ = false;
    lastError_.clear();

    // Deal one card at a time, clockwise, starting left of the dealer.
    std::vector<Card> all = deck.cards();
    size_t pos = 0;
    for (int round = 0; round < kCardsPerHand; ++round) {
        for (int i = 1; i <= seatCount(); ++i) {
            int seat = (dealer_ + i) % seatCount();
            players_[seat].hand.push_back(all[pos++]);
        }
    }
    faceUp_ = all[pos++];
    maalRank_ = maalRankFor(faceUp_->rank);
    stock_.assign(all.begin() + static_cast<long>(pos), all.end());

    currentSeat_ = (dealer_ + 1) % seatCount();
}

bool GameSession::reshuffleStock() {
    std::vector<Card> pool = discard_;
    if (faceUp_) pool.push_back(*faceUp_);
    if (pool.empty()) return false;
    std::mt19937_64 rng(seed_ ^ (0x9E3779B97F4A7C15ull + static_cast<uint64_t>(roundNo_) * 31ull +
                                 static_cast<uint64_t>(pool.size())));
    std::shuffle(pool.begin(), pool.end(), rng);
    stock_ = pool;
    discard_.clear();
    faceUp_.reset();  // the face-up card is spent; the maal rank does NOT change
    reshuffled_ = true;
    return true;
}

void GameSession::advanceTurn() {
    currentSeat_ = (currentSeat_ + 1) % seatCount();
    pickupCardId_ = -1;
}

bool GameSession::draw(int seat, DrawSource src) {
    if (roundWinner_ >= 0) {
        setError("the round is already decided");
        return false;
    }
    if (seat != currentSeat_) {
        setError("it is not your turn");
        return false;
    }
    if (static_cast<int>(players_[seat].hand.size()) != kCardsPerHand) {
        setError("you must discard before drawing again");
        return false;
    }
    reshuffled_ = false;
    if (src == DrawSource::Discard) {
        if (discard_.empty()) {
            setError("the discard pile is empty");
            return false;
        }
        Card c = discard_.back();
        discard_.pop_back();
        players_[seat].hand.push_back(c);
        pickupCardId_ = cardId(c);
    } else {
        if (stock_.empty() && !reshuffleStock()) {
            setError("no cards left to draw");
            return false;
        }
        Card c = stock_.back();
        stock_.pop_back();
        players_[seat].hand.push_back(c);
    }
    return true;
}

bool GameSession::discard(int seat, int cardIndex) {
    if (roundWinner_ >= 0) {
        setError("the round is already decided");
        return false;
    }
    if (seat != currentSeat_) {
        setError("it is not your turn");
        return false;
    }
    std::vector<Card>& hand = players_[seat].hand;
    if (static_cast<int>(hand.size()) != kCardsPerHand + 1) {
        setError("draw a card before discarding");
        return false;
    }
    if (cardIndex < 0 || cardIndex >= static_cast<int>(hand.size())) {
        setError("that card is not in your hand");
        return false;
    }
    if (pickupCardId_ >= 0 && cardId(hand[cardIndex]) == pickupCardId_) {
        setError("a card picked up this turn must be kept until the next turn");
        return false;
    }
    discard_.push_back(hand[static_cast<size_t>(cardIndex)]);
    hand.erase(hand.begin() + cardIndex);
    advanceTurn();
    return true;
}

bool GameSession::declare(int seat, const MeldPlan& plan) {
    if (roundWinner_ >= 0) {
        setError("the round is already decided");
        return false;
    }
    if (seat != currentSeat_) {
        setError("it is not your turn");
        return false;
    }
    const std::vector<Card>& hand = players_[seat].hand;
    std::string reason;
    if (!validateDeclaration(hand, maalRank_, plan, &reason)) {
        setError(reason);
        return false;
    }
    roundWinner_ = seat;
    winningPlan_ = plan;
    players_[seat].points += kRoundPoints;
    players_[seat].roundWins += 1;
    dealer_ = seat;  // the winner deals the next round
    return true;
}

std::vector<int> GameSession::matchWinners() const {
    std::vector<int> out;
    for (const Player& p : players_) {
        if (p.roundWins >= kWinsToCollect) out.push_back(p.seat);
    }
    return out;
}

void GameSession::nextRound() {
    if (roundNo_ >= kRoundsPerMatch) {
        matchOver_ = true;
        return;
    }
    dealRound();
}

std::vector<CoinTransfer> GameSession::finishMatch() {
    std::vector<CoinTransfer> transfers;
    std::vector<int> winners = matchWinners();
    for (int w : winners) {
        for (Player& loser : players_) {
            if (loser.roundWins != 0) continue;          // only 0-win seats pay
            if (loser.seat == w) continue;
            if (loser.seat != 0) {                        // AI wallets top up
                if (loser.coins < stake_) {
                    int need = stake_ - loser.coins;
                    loser.coins += need;
                    transfers.push_back(CoinTransfer{loser.seat, loser.seat, need, true});
                }
            }
            // The human wallet can run out: they pay what they have.
            int amount = std::min(stake_, loser.coins);
            loser.coins -= amount;
            players_[static_cast<size_t>(w)].coins += amount;
            transfers.push_back(CoinTransfer{loser.seat, w, amount, false});
        }
    }
    matchOver_ = true;
    return transfers;
}

std::vector<Card> GameSession::unseenCards(int seat) const {
    std::vector<Card> out;
    std::vector<char> seen(52, 0);
    for (const Card& c : players_[static_cast<size_t>(seat)].hand) seen[static_cast<size_t>(cardId(c))] = 1;
    for (const Card& c : stock_) seen[static_cast<size_t>(cardId(c))] = 1;
    for (const Card& c : discard_) seen[static_cast<size_t>(cardId(c))] = 1;
    if (faceUp_) seen[static_cast<size_t>(cardId(*faceUp_))] = 1;
    for (int id = 0; id < 52; ++id) {
        if (!seen[static_cast<size_t>(id)]) out.push_back(cardFromId(id));
    }
    return out;
}

std::vector<Card> GameSession::hiddenCards(int seat) const {
    std::vector<Card> out;
    std::vector<char> seen(52, 0);
    for (const Card& c : players_[static_cast<size_t>(seat)].hand) {
        seen[static_cast<size_t>(cardId(c))] = 1;
    }
    for (const Card& c : discard_) seen[static_cast<size_t>(cardId(c))] = 1;
    if (faceUp_) seen[static_cast<size_t>(cardId(*faceUp_))] = 1;
    for (int id = 0; id < 52; ++id) {
        if (!seen[static_cast<size_t>(id)]) out.push_back(cardFromId(id));
    }
    return out;
}

void GameSession::shuffleHiddenCards(int seat, uint64_t seed) {
    std::vector<Card> hidden = hiddenCards(seat);
    if (hidden.empty()) return;
    std::mt19937_64 rng(seed);
    std::shuffle(hidden.begin(), hidden.end(), rng);

    // Deal the shuffled cards back into the other hands, then the stock.
    size_t pos = 0;
    for (Player& p : players_) {
        if (p.seat == seat) continue;
        for (size_t i = 0; i < p.hand.size() && pos < hidden.size(); ++i) {
            p.hand[i] = hidden[pos++];
        }
    }
    for (size_t i = 0; i < stock_.size() && pos < hidden.size(); ++i) {
        stock_[i] = hidden[pos++];
    }
}

}  // namespace dash
