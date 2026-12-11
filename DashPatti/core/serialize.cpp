#include "serialize.hpp"

#include <cstdlib>

namespace dash {

json::Value cardValue(const Card& c) {
    json::Object o;
    o["rank"] = json::Value::makeNumber(c.rank);
    o["suit"] = json::Value::makeNumber(c.suit);
    return json::Value::makeObject(o);
}

bool cardFromJson(const json::Value& v, Card& out) {
    if (v.type != json::Value::Type::Object || !v.has("rank") || !v.has("suit")) return false;
    const int rank = v.get("rank").asInt(0);
    const int suit = v.get("suit").asInt(0);
    if (rank < 1 || rank > 13 || suit < 0 || suit > 3) return false;
    out = Card{rank, suit};
    return true;
}

bool cardsFromJson(const json::Value& v, std::vector<Card>& out) {
    if (v.type != json::Value::Type::Array) return false;
    out.clear();
    for (const json::Value& e : v.asArray()) {
        Card c;
        if (!cardFromJson(e, c)) return false;
        out.push_back(c);
    }
    return true;
}

json::Value planValue(const MeldPlan& plan) {
    json::Object o;
    json::Array four;
    for (int i : plan.four.cards) four.push_back(json::Value::makeNumber(i));
    o["four"] = json::Value::makeArray(four);
    json::Array threeA;
    for (int i : plan.threeA.cards) threeA.push_back(json::Value::makeNumber(i));
    o["threeA"] = json::Value::makeArray(threeA);
    json::Array threeB;
    for (int i : plan.threeB.cards) threeB.push_back(json::Value::makeNumber(i));
    o["threeB"] = json::Value::makeArray(threeB);
    o["faltu"] = json::Value::makeNumber(plan.faltu);
    return json::Value::makeObject(o);
}

bool planFromJson(const json::Value& v, MeldPlan& out) {
    if (v.type != json::Value::Type::Object) return false;
    MeldPlan p;
    if (!intsFromJson(v.get("four"), p.four.cards)) return false;
    if (!intsFromJson(v.get("threeA"), p.threeA.cards)) return false;
    if (!intsFromJson(v.get("threeB"), p.threeB.cards)) return false;
    p.faltu = v.get("faltu").asInt(-1);
    out = p;
    return true;
}

bool intsFromJson(const json::Value& v, std::vector<int>& out) {
    if (v.type != json::Value::Type::Array) return false;
    out.clear();
    for (const json::Value& e : v.asArray()) {
        if (e.type != json::Value::Type::Number) return false;
        out.push_back(e.asInt(0));
    }
    return true;
}

json::Value uint64Value(uint64_t v) {
    if (v <= 0xFFFFFFFFull) return json::Value::makeNumber(static_cast<double>(v));
    json::Object o;
    o["seed"] = json::Value::makeString(std::to_string(v));
    return json::Value::makeObject(o);
}

bool uint64FromJson(const json::Value& v, uint64_t& out) {
    if (v.type == json::Value::Type::Number) {
        out = static_cast<uint64_t>(v.number);
        return true;
    }
    if (v.type == json::Value::Type::Object && v.has("seed")) {
        const std::string text = v.get("seed").asString();
        if (text.empty()) return false;
        out = std::strtoull(text.c_str(), nullptr, 10);
        return true;
    }
    return false;
}

int intField(const json::Value& v, int fallback) {
    return v.type == json::Value::Type::Number ? v.asInt(fallback) : fallback;
}

bool boolField(const json::Value& v, bool fallback) {
    return v.type == json::Value::Type::Bool ? v.asBool(fallback) : fallback;
}

}  // namespace dash
