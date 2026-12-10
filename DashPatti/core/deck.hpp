#pragma once
#include <algorithm>
#include <cstdint>
#include <numeric>
#include <random>
#include <vector>

#include "card.hpp"

namespace dash {

// A standard 52-card deck with a seedable shuffle so tests and the simulator
// can replay identical deals.
class Deck {
public:
    Deck() {
        cards_.reserve(52);
        for (int id = 0; id < 52; ++id) cards_.push_back(cardFromId(id));
    }

    void shuffle(uint64_t seed) {
        std::mt19937_64 rng(seed);
        std::shuffle(cards_.begin(), cards_.end(), rng);
    }

    std::vector<Card> cards() const { return cards_; }
    size_t size() const { return cards_.size(); }

private:
    std::vector<Card> cards_;
};

}  // namespace dash
