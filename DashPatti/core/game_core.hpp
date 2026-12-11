#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "card.hpp"
#include "json_lite.hpp"
#include "melds.hpp"

namespace dash {

struct Player {
    int seat = 0;
    std::vector<Card> hand;
    int roundWins = 0;
    int points = 0;
    int coins = 0;
};

struct CoinTransfer {
    int from = 0;
    int to = 0;
    int amount = 0;
    bool topUp = false;  // an AI wallet was topped up so it could pay
};

enum class DrawSource { Stock, Discard };

// The authoritative game state: rules only, no UI, no sockets.
class GameSession {
public:
    void newMatch(uint64_t seed, int seats, int stake);
    void dealRound();

    // Turn actions.  They return false and set lastError() when illegal.
    bool draw(int seat, DrawSource src);
    bool discard(int seat, int cardIndex);
    bool declare(int seat, const MeldPlan& plan);

    // Match flow.
    void nextRound();                      // deal the next round (or finish)
    std::vector<CoinTransfer> finishMatch();
    std::vector<int> matchWinners() const;  // seats with >= kWinsToCollect round wins

    int seatCount() const { return static_cast<int>(players_.size()); }
    int currentSeat() const { return currentSeat_; }
    bool matchOver() const { return matchOver_; }
    int roundNo() const { return roundNo_; }
    int dealer() const { return dealer_; }
    int roundWinner() const { return roundWinner_; }
    bool reshuffledThisDraw() const { return reshuffled_; }
    int maalRank() const { return maalRank_; }
    std::optional<Card> faceUp() const { return faceUp_; }
    int stake() const { return stake_; }
    uint64_t seed() const { return seed_; }
    const std::string& lastError() const { return lastError_; }

    const Player& player(int seat) const { return players_[seat]; }
    Player& player(int seat) { return players_[seat]; }
    const std::vector<Card>& hand(int seat) const { return players_[seat].hand; }
    const std::vector<Card>& stock() const { return stock_; }
    const std::vector<Card>& discardPile() const { return discard_; }
    int stockCount() const { return static_cast<int>(stock_.size()); }
    // Card id picked up from the discard pile this turn (it may not be
    // thrown straight back).
    int pickupCardId() const { return pickupCardId_; }
    int discardCount() const { return static_cast<int>(discard_.size()); }
    std::optional<Card> topDiscard() const {
        if (discard_.empty()) return std::nullopt;
        return discard_.back();
    }
    const MeldPlan& winningPlan() const { return winningPlan_; }
    const std::string& winnerName() const { return winnerName_; }

    // Cards currently visible to nobody (used by the AI to fill unknown slots).
    std::vector<Card> unseenCards(int seat) const;

    // Cards the given seat cannot see at all: other hands plus the stock.
    // The Monte-Carlo AI reshuffles these so it never peeks.
    std::vector<Card> hiddenCards(int seat) const;
    void shuffleHiddenCards(int seat, uint64_t seed);

    // ---- snapshot (10 Mahra #15) --------------------------------------
    // All mutable state, for saving an in-progress match and restoring it.
    json::Value serialize() const;
    // Restores from a serialize() output.  Returns false (and changes
    // nothing) on corrupt or incompatible input.
    bool deserialize(const json::Value& v);

private:
    void setError(const std::string& msg) { lastError_ = msg; }
    bool reshuffleStock();
    void advanceTurn();

    std::vector<Player> players_;
    std::vector<Card> stock_;
    std::vector<Card> discard_;
    std::optional<Card> faceUp_;
    int maalRank_ = 0;
    int dealer_ = 0;
    int currentSeat_ = 0;
    int roundNo_ = 0;
    int roundWinner_ = -1;
    int stake_ = 100;
    uint64_t seed_ = 0;
    bool matchOver_ = false;
    bool reshuffled_ = false;
    // card id picked up from the discard pile this turn (it may not be thrown
    // straight back, tutorial section 10 item 4)
    int pickupCardId_ = -1;
    MeldPlan winningPlan_;
    std::string winnerName_;
    std::string lastError_;
};

}  // namespace dash
