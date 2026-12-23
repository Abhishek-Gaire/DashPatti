#include "wire.hpp"

#include <cstdint>

namespace dash {
namespace {

json::Value cardsValue(const std::vector<CardInfo>& cards) {
    json::Array a;
    for (const CardInfo& c : cards) {
        a.push_back(json::Value::makeArray({json::Value::makeNumber(c.rank),
                                            json::Value::makeNumber(c.suit),
                                            json::Value::makeNumber(c.maal ? 1 : 0)}));
    }
    return json::Value::makeArray(a);
}

std::vector<CardInfo> cardsOf(const json::Value& v) {
    std::vector<CardInfo> out;
    for (const json::Value& c : v.asArray()) {
        const json::Array& a = c.array ? *c.array : json::Array{};
        if (a.size() >= 2)
            out.push_back(CardInfo{a[0].asInt(0), a[1].asInt(0),
                                   a.size() > 2 && a[2].asInt(0) != 0});
    }
    return out;
}

json::Value cardValue(int rank, int suit) {
    json::Object o;
    o["rank"] = json::Value::makeNumber(rank);
    o["suit"] = json::Value::makeNumber(suit);
    return json::Value::makeObject(o);
}

json::Array intListValue(const std::vector<int>& v) {
    json::Array a;
    for (int n : v) a.push_back(json::Value::makeNumber(n));
    return a;
}

std::vector<int> intListOf(const json::Value& v) {
    std::vector<int> out;
    for (const json::Value& n : v.asArray()) out.push_back(n.asInt(0));
    return out;
}

}  // namespace

std::string encodeFrame(const std::string& payload) {
    const uint32_t len = static_cast<uint32_t>(payload.size());
    std::string out;
    out.resize(4 + payload.size());
    out[0] = static_cast<char>(len >> 24);
    out[1] = static_cast<char>(len >> 16);
    out[2] = static_cast<char>(len >> 8);
    out[3] = static_cast<char>(len);
    out.replace(4, payload.size(), payload);
    return out;
}

FrameStatus decodeFrames(std::string& buffer, std::vector<std::string>& out) {
    // Ok only when this call decoded at least one frame; callers loop until
    // NeedMore, so an incomplete tail must report NeedMore to terminate.
    FrameStatus status = FrameStatus::NeedMore;
    while (buffer.size() >= 4) {
        const auto b = reinterpret_cast<const unsigned char*>(buffer.data());
        const uint32_t len = (static_cast<uint32_t>(b[0]) << 24) |
                             (static_cast<uint32_t>(b[1]) << 16) |
                             (static_cast<uint32_t>(b[2]) << 8) | b[3];
        if (len > kMaxFrameBytes) return FrameStatus::Error;
        if (buffer.size() < 4u + len) break;
        out.push_back(buffer.substr(4, len));
        buffer.erase(0, 4u + len);
        status = FrameStatus::Ok;
    }
    return status;
}

std::string messageType(const std::string& payload) {
    const json::Value root = json::parse(payload);
    if (root.type != json::Value::Type::Object) return {};
    return root.get("type").asString();
}

std::string eventMessage(const Event& ev) {
    json::Object o;
    o["type"] = json::Value::makeString("ev");
    o["ev"] = json::Value::makeString(ev.type);
    o["seat"] = json::Value::makeNumber(ev.seat);
    o["number"] = json::Value::makeNumber(ev.number);
    o["number2"] = json::Value::makeNumber(ev.number2);
    o["text"] = json::Value::makeString(ev.text);
    o["text2"] = json::Value::makeString(ev.text2);
    o["cards"] = cardsValue(ev.cards);
    json::Array groups;
    for (const auto& g : ev.groups) groups.push_back(cardsValue(g));
    o["groups"] = json::Value::makeArray(groups);
    o["counts"] = json::Value::makeArray(intListValue(ev.counts));
    o["seats"] = json::Value::makeArray(intListValue(ev.seats));
    json::Array transfers;
    for (const TransferInfo& t : ev.transfers) {
        transfers.push_back(json::Value::makeArray({
            json::Value::makeNumber(t.from), json::Value::makeNumber(t.to),
            json::Value::makeNumber(t.amount), json::Value::makeNumber(t.topUp ? 1 : 0)}));
    }
    o["transfers"] = json::Value::makeArray(transfers);
    return json::dump(json::Value::makeObject(o));
}

bool parseEventMessage(const std::string& payload, Event& out) {
    const json::Value root = json::parse(payload);
    if (root.type != json::Value::Type::Object || root.get("type").asString() != "ev")
        return false;
    out = Event{};
    out.type = root.get("ev").asString();
    out.seat = root.get("seat").asInt(-1);
    out.number = root.get("number").asInt(0);
    out.number2 = root.get("number2").asInt(0);
    out.text = root.get("text").asString();
    out.text2 = root.get("text2").asString();
    out.cards = cardsOf(root.get("cards"));
    for (const json::Value& g : root.get("groups").asArray()) out.groups.push_back(cardsOf(g));
    out.counts = intListOf(root.get("counts"));
    out.seats = intListOf(root.get("seats"));
    for (const json::Value& t : root.get("transfers").asArray()) {
        const json::Array& a = t.array ? *t.array : json::Array{};
        if (a.size() >= 3)
            out.transfers.push_back(TransferInfo{a[0].asInt(0), a[1].asInt(0), a[2].asInt(0),
                                                 a.size() > 3 && a[3].asInt(0) != 0});
    }
    return true;
}

std::string commandMessage(const Command& cmd) {
    json::Object o;
    o["type"] = json::Value::makeString("cmd");
    o["cmd"] = json::Value::makeString(cmd.type);
    o["seat"] = json::Value::makeNumber(cmd.seat);
    o["fromDiscard"] = json::Value::makeBool(cmd.fromDiscard);
    o["cardIndex"] = json::Value::makeNumber(cmd.cardIndex);
    o["number"] = json::Value::makeNumber(cmd.number);
    o["plan"] = planValue(cmd.plan);
    return json::dump(json::Value::makeObject(o));
}

bool parseCommandMessage(const std::string& payload, Command& out) {
    const json::Value root = json::parse(payload);
    if (root.type != json::Value::Type::Object || root.get("type").asString() != "cmd")
        return false;
    out = Command{};
    out.type = root.get("cmd").asString();
    out.seat = root.get("seat").asInt(0);
    out.fromDiscard = root.get("fromDiscard").asBool(false);
    out.cardIndex = root.get("cardIndex").asInt(-1);
    out.number = root.get("number").asInt(0);
    // Only declare carries a plan; draw / discard / hint omit it.
    if (root.has("plan")) {
        MeldPlan parsed;
        if (!planFromJson(root.get("plan"), parsed)) return false;
        out.plan = parsed;
    }
    return true;
}

std::string welcomeMessage(int seat, int seatCount, int stake, int hostSeat,
                           const std::vector<std::string>& names) {
    json::Object o;
    o["type"] = json::Value::makeString("welcome");
    o["seat"] = json::Value::makeNumber(seat);
    o["seatCount"] = json::Value::makeNumber(seatCount);
    o["stake"] = json::Value::makeNumber(stake);
    o["hostSeat"] = json::Value::makeNumber(hostSeat);
    json::Array nameList;
    for (const std::string& n : names) nameList.push_back(json::Value::makeString(n));
    o["names"] = json::Value::makeArray(nameList);
    return json::dump(json::Value::makeObject(o));
}

std::string seatsMessage(const std::vector<int>& occupied, int seatCount, bool started,
                         const std::vector<std::string>& names) {
    json::Object o;
    o["type"] = json::Value::makeString("seats");
    o["occupied"] = json::Value::makeArray(intListValue(occupied));
    o["seatCount"] = json::Value::makeNumber(seatCount);
    o["started"] = json::Value::makeNumber(started ? 1 : 0);
    json::Array nameList;
    for (const std::string& n : names) nameList.push_back(json::Value::makeString(n));
    o["names"] = json::Value::makeArray(nameList);
    return json::dump(json::Value::makeObject(o));
}

std::string helloMessage(int coins, const std::string& name) {
    json::Object o;
    o["type"] = json::Value::makeString("hello");
    o["coins"] = json::Value::makeNumber(coins);
    o["name"] = json::Value::makeString(name);
    return json::dump(json::Value::makeObject(o));
}

json::Value snapshotValue(const GameSession& session, int seat) {
    json::Object o;
    const int n = session.seatCount();
    o["seatCount"] = json::Value::makeNumber(n);
    o["stake"] = json::Value::makeNumber(session.stake());
    o["roundNo"] = json::Value::makeNumber(session.roundNo());
    o["stock"] = json::Value::makeNumber(session.stockCount());
    o["maalRank"] = json::Value::makeNumber(session.maalRank());
    o["currentSeat"] = json::Value::makeNumber(session.currentSeat());
    o["roundWinner"] = json::Value::makeNumber(session.roundWinner());
    o["roundOver"] = json::Value::makeBool(session.roundWinner() >= 0 && !session.matchOver());
    o["matchOver"] = json::Value::makeBool(session.matchOver());
    // Seat -1 is a spectator: no wallet, and above all an empty hand -
    // a spectator's snapshot must never carry a seat's cards.
    const bool seated = seat >= 0 && seat < n;
    o["myCoins"] = json::Value::makeNumber(seated ? session.player(seat).coins : 0);

    json::Array hand;
    if (seated) {
        for (const Card& c : session.hand(seat)) hand.push_back(cardValue(c.rank, c.suit));
    }
    o["hand"] = json::Value::makeArray(hand);

    json::Array counts;
    for (int s = 0; s < n; ++s)
        counts.push_back(json::Value::makeNumber(static_cast<int>(session.hand(s).size())));
    o["counts"] = json::Value::makeArray(counts);

    json::Array pile;
    for (const Card& c : session.discardPile()) pile.push_back(cardValue(c.rank, c.suit));
    o["discardPile"] = json::Value::makeArray(pile);

    json::Array wins;
    for (int s = 0; s < n; ++s)
        wins.push_back(json::Value::makeNumber(session.player(s).roundWins));
    o["roundWins"] = json::Value::makeArray(wins);

    if (session.faceUp()) o["faceUp"] = cardValue(session.faceUp()->rank, session.faceUp()->suit);
    return json::Value::makeObject(o);
}

std::string snapshotMessage(const GameSession& session, int seat) {
    json::Object o;
    o["type"] = json::Value::makeString("state");
    o["snap"] = snapshotValue(session, seat);
    return json::dump(json::Value::makeObject(o));
}

bool parseSnapshotMessage(const std::string& payload, std::string& snapshotJsonOut) {
    const json::Value root = json::parse(payload);
    if (root.type != json::Value::Type::Object || root.get("type").asString() != "state")
        return false;
    snapshotJsonOut = json::dump(root.get("snap"));
    return true;
}

}  // namespace dash
