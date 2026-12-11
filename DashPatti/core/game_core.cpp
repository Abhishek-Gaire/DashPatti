#include "game_core.hpp"
#include "serialize.hpp"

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

// ------------------------------------------------------------ #15 snapshot

json::Value GameSession::serialize() const {
    json::Object o;
    o["version"] = json::Value::makeNumber(1);

    json::Array players = json::Array{};
    for (const Player& p : players_) {
        json::Object po;
        po["seat"] = json::Value::makeNumber(p.seat);
        json::Array hand;
        for (const Card& c : p.hand) hand.push_back(cardValue(c));
        po["hand"] = json::Value::makeArray(hand);
        po["roundWins"] = json::Value::makeNumber(p.roundWins);
        po["points"] = json::Value::makeNumber(p.points);
        po["coins"] = json::Value::makeNumber(p.coins);
        players.push_back(json::Value::makeObject(po));
    }
    o["players"] = json::Value::makeArray(players);

    json::Array stock;
    for (const Card& c : stock_) stock.push_back(cardValue(c));
    o["stock"] = json::Value::makeArray(stock);

    json::Array discard;
    for (const Card& c : discard_) discard.push_back(cardValue(c));
    o["discard"] = json::Value::makeArray(discard);

    if (faceUp_) o["faceUp"] = cardValue(*faceUp_);
    o["maalRank"] = json::Value::makeNumber(maalRank_);
    o["dealer"] = json::Value::makeNumber(dealer_);
    o["currentSeat"] = json::Value::makeNumber(currentSeat_);
    o["roundNo"] = json::Value::makeNumber(roundNo_);
    o["roundWinner"] = json::Value::makeNumber(roundWinner_);
    o["pickupCardId"] = json::Value::makeNumber(pickupCardId_);
    o["reshuffled"] = json::Value::makeBool(reshuffled_);
    o["matchOver"] = json::Value::makeBool(matchOver_);
    o["stake"] = json::Value::makeNumber(stake_);
    o["seed"] = uint64Value(seed_);
    o["winningPlan"] = planValue(winningPlan_);
    return json::Value::makeObject(o);
}

bool GameSession::deserialize(const json::Value& v) {
    if (v.type != json::Value::Type::Object) return false;
    if (intField(v.get("version"), 0) != 1) return false;

    // Every card must be well formed and appear exactly once across all
    // zones (hands + stock + discard + face-up = 52).
    std::vector<char> seen(52, 0);
    auto takeCard = [&](const Card& c) {
        if (c.rank < 1 || c.rank > 13 || c.suit < 0 || c.suit > 3) return false;
        const int id = cardId(c);
        if (id < 0 || id >= 52 || seen[static_cast<size_t>(id)]) return false;
        seen[static_cast<size_t>(id)] = 1;
        return true;
    };

    // players
    const json::Array& pa = v.get("players").asArray();
    if (pa.size() < 1 || pa.size() > 4) return false;
    std::vector<Player> players;
    players.reserve(pa.size());
    for (size_t i = 0; i < pa.size(); ++i) {
        const json::Value& pv = pa[i];
        if (pv.type != json::Value::Type::Object || intField(pv.get("seat"), -1) != static_cast<int>(i))
            return false;
        Player p;
        if (!cardsFromJson(pv.get("hand"), p.hand)) return false;
        if (!p.hand.empty()) {
            for (const Card& c : p.hand)
                if (!takeCard(c)) return false;
        }
        p.roundWins = intField(pv.get("roundWins"), 0);
        p.points = intField(pv.get("points"), 0);
        p.coins = intField(pv.get("coins"), 0);
        p.seat = static_cast<int>(i);
        players.push_back(p);
    }

    std::vector<Card> stock, discard;
    if (!cardsFromJson(v.get("stock"), stock)) return false;
    if (!cardsFromJson(v.get("discard"), discard)) return false;
    for (const Card& c : stock)
        if (!takeCard(c)) return false;
    for (const Card& c : discard)
        if (!takeCard(c)) return false;

    std::optional<Card> faceUp;
    if (v.has("faceUp")) {
        const json::Value& fv = v.get("faceUp");
        Card c;
        if (!cardFromJson(fv, c)) return false;
        if (!takeCard(c)) return false;
        faceUp = c;
    }

    int total = static_cast<int>(stock.size()) + static_cast<int>(discard.size());
    for (const Player& p : players) total += static_cast<int>(p.hand.size());
    if (total + (faceUp ? 1 : 0) != 52) return false;

    // scalar fields
    int dealer = intField(v.get("dealer"), 0);
    int currentSeat = intField(v.get("currentSeat"), 0);
    int roundNo = intField(v.get("roundNo"), 0);
    int roundWinner = intField(v.get("roundWinner"), -1);
    int maalRank = intField(v.get("maalRank"), 0);
    int stake = intField(v.get("stake"), 100);
    uint64_t seed = 0;
    if (!uint64FromJson(v.get("seed"), seed)) return false;
    const int n = static_cast<int>(players.size());
    if (dealer < 0 || dealer >= n) return false;
    if (currentSeat < 0 || currentSeat >= n) return false;
    if (roundWinner < -1 || roundWinner >= n) return false;
    if (roundNo < 0 || maalRank < 0 || maalRank > 13 || stake < 0) return false;
    int pickupCardId = intField(v.get("pickupCardId"), -1);
    if (pickupCardId < -1 || pickupCardId > 51) return false;

    MeldPlan plan;
    if (!planFromJson(v.get("winningPlan"), plan)) return false;

    GameSession s;
    s.players_ = players;
    s.stock_ = stock;
    s.discard_ = discard;
    s.faceUp_ = faceUp;
    s.maalRank_ = maalRank;
    s.dealer_ = dealer;
    s.currentSeat_ = currentSeat;
    s.roundNo_ = roundNo;
    s.roundWinner_ = roundWinner;
    s.pickupCardId_ = pickupCardId;
    s.reshuffled_ = boolField(v.get("reshuffled"), false);
    s.matchOver_ = boolField(v.get("matchOver"), false);
    s.stake_ = stake;
    s.seed_ = seed;
    s.winningPlan_ = plan;
    // the restored state is a well-formed mid-match snapshot
    s.lastError_.clear();
    *this = s;
    return true;
}

}  // namespace dash
