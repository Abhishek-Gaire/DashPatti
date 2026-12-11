#pragma once

// Shared json::Value <-> plain C++ conversions for the snapshot formats
// (GameSession::serialize, the room snapshot and the wire layer).  Lives in
// core because net depends on core; the JSON type itself is dash::json
// (net/json_lite.hpp).
#include <cstdint>
#include <vector>

#include "card.hpp"
#include "json_lite.hpp"
#include "melds.hpp"

namespace dash {

// A single card: {"rank":..,"suit":..}.
json::Value cardValue(const Card& c);
bool cardFromJson(const json::Value& v, Card& out);
// An array of cards (hands, stock, discard pile).
bool cardsFromJson(const json::Value& v, std::vector<Card>& out);

// A MeldPlan: {"four":[..],"threeA":[..],"threeB":[..],"faltu":..}.
json::Value planValue(const MeldPlan& plan);
bool planFromJson(const json::Value& v, MeldPlan& out);

// An array of ints.
bool intsFromJson(const json::Value& v, std::vector<int>& out);

// uint64 seeds (match/AI seeds) survive JSON doubles only up to 2^53, so
// larger values travel as {"seed":"..."}.
json::Value uint64Value(uint64_t v);
bool uint64FromJson(const json::Value& v, uint64_t& out);

// Scalar field access with a fallback for optional snapshot keys.
int intField(const json::Value& v, int fallback);
bool boolField(const json::Value& v, bool fallback);

}  // namespace dash
