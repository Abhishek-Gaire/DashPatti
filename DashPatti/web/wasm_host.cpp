// web/wasm_host.cpp -- in-browser host for the Instant Games build.
//
// The wasm equivalent of the in-process room the native client runs:
// GameRoom lives inside the page, the human seat is seat 0, and JavaScript
// drives it with pump().  Events are collected from the seat-0 handler and
// handed to JS one by one; host_state() exposes the client mirror so the
// web UI can render without re-deriving the table in JavaScript.
#include <emscripten.h>

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "client_state.hpp"
#include "game_room.hpp"
#include "melds.hpp"
#include "serialize.hpp"
#include "settings_store.hpp"
#include "stats_store.hpp"
#include "wire.hpp"

using namespace dash;

namespace {

std::unique_ptr<GameRoom> room;
ClientState mirror;
Settings settings;
Stats stats;
std::unique_ptr<SettingsStore> settingsStore;
std::unique_ptr<StatsStore> statsStore;
std::deque<std::string> outbox;
std::string current;  // keeps the returned c_str() alive

void collect(const Event& ev) {
    mirror.apply(ev);
    // Wallet persistence like the native app: the coins event carries this
    // seat's final wallet, saved straight away so a reload keeps it.
    if (ev.type == "coins" && ev.seat == 0 && statsStore) {
        stats.coins = ev.number;
        statsStore->save(stats);
    }
    outbox.push_back(eventMessage(ev));
}

json::Value ints(const std::vector<int>& v) {
    json::Array a;
    for (int x : v) a.push_back(json::Value::makeNumber(x));
    return json::Value::makeArray(a);
}

json::Value cardOrNull(const std::optional<Card>& c) {
    return c ? json::Value::makeNumber(cardId(*c)) : json::Value::makeNull();
}

}  // namespace

extern "C" {

// Boot the in-page host.  `fast` removes the AI pacing so automated browser
// tests run quickly.
EMSCRIPTEN_KEEPALIVE void host_start(int fast) {
    if (!settingsStore) {
        settingsStore = std::make_unique<SettingsStore>("settings.json");
        settingsStore->load(settings);
        statsStore = std::make_unique<StatsStore>("stats.json");
        statsStore->load(stats);
    }
    outbox.clear();
    mirror = ClientState();
    mirror.localSeat = 0;
    room = std::make_unique<GameRoom>();
    room->setSnapshotPath("snapshot.json");
    room->setAnimationSpeed(fast ? 5.0f : 1.0f);
    room->setHandler(0, &collect);
    room->pump();
}

// Start (or restart) a match: the native App::startMatch sequence.
// aiLevel: 0 = Default, 1 = Monte-Carlo.
EMSCRIPTEN_KEEPALIVE void host_new_match(int seatCount, int aiLevel, int stake, int seed) {
    if (!room) return;
    if (seatCount < 2) seatCount = 2;
    if (seatCount > 4) seatCount = 4;
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    for (int i = 1; i < seatCount; ++i)
        seats.push_back(SeatConfig{false, aiLevel == 1 ? AiLevel::MonteCarlo : AiLevel::Default});
    room->setSeats(seats);
    room->setHostSeat(0);
    room->setHandler(0, &collect);  // setSeats resets the handlers
    room->setStake(stake);
    room->setHumanCoins(stats.coins);
    mirror = ClientState();
    mirror.localSeat = 0;
    Command cmd;
    cmd.type = "start_match";
    cmd.seat = 0;
    cmd.number = seed;
    room->submit(cmd);
    room->pump();
}

// The next round after a round_over event (the host seat advances it).
EMSCRIPTEN_KEEPALIVE void host_next_round() {
    if (!room) return;
    Command cmd;
    cmd.type = "next_round";
    cmd.seat = 0;
    room->submit(cmd);
    room->pump();
}

// One client command as wire JSON (draw / discard / declare / hint / ...).
EMSCRIPTEN_KEEPALIVE void host_send(const char* json) {
    if (!room) return;
    Command cmd;
    if (!parseCommandMessage(json, cmd)) return;
    room->submit(cmd);
    room->pump();
}

// Called every animation frame / 50 ms so paced AI deadlines fire.
EMSCRIPTEN_KEEPALIVE void host_pump() {
    if (!room) return;
    room->update(0.05f);
    room->pump();
}

// Returns the next outbound event JSON, or "" when the queue is empty.
EMSCRIPTEN_KEEPALIVE const char* host_next() {
    if (outbox.empty()) {
        current.clear();
        return current.c_str();
    }
    current = std::move(outbox.front());
    outbox.pop_front();
    return current.c_str();
}

// The client mirror as JSON: everything the web UI draws.  Card ids are
// core cardId() values (rank = id / 4 + 1, suit = id % 4).
EMSCRIPTEN_KEEPALIVE const char* host_state() {
    json::Object o;
    o["seat"] = json::Value::makeNumber(mirror.localSeat);
    o["seatCount"] = json::Value::makeNumber(mirror.seatCount);
    o["phase"] = json::Value::makeNumber(static_cast<int>(mirror.phase));
    o["current"] = json::Value::makeNumber(mirror.currentSeat);
    o["round"] = json::Value::makeNumber(mirror.roundNo);
    o["maal"] = json::Value::makeNumber(mirror.maalRank);
    o["stock"] = json::Value::makeNumber(mirror.stockCount);
    o["faceUp"] = cardOrNull(mirror.faceUp);
    o["discardTop"] = mirror.discardPile.empty()
                          ? json::Value::makeNull()
                          : json::Value::makeNumber(cardId(mirror.discardPile.front()));
    o["discardCount"] = json::Value::makeNumber(static_cast<int>(mirror.discardPile.size()));
    json::Array discard;   // newest first, for the scattered pile
    for (const Card& c : mirror.discardPile) discard.push_back(json::Value::makeNumber(cardId(c)));
    o["discard"] = json::Value::makeArray(discard);
    json::Array hand;
    for (const Card& c : mirror.hand) hand.push_back(json::Value::makeNumber(cardId(c)));
    o["hand"] = json::Value::makeArray(hand);
    o["counts"] = ints(mirror.counts);
    o["roundWins"] = ints(mirror.roundWins);
    o["coins"] = ints(mirror.coins);
    o["stake"] = json::Value::makeNumber(mirror.stake);
    o["canDeclare"] = json::Value::makeBool(mirror.canDeclare);
    o["planCount"] = json::Value::makeNumber(static_cast<int>(mirror.plans.size()));
    o["hint"] = json::Value::makeNumber(mirror.hintIndex);
    o["roundWinner"] = json::Value::makeNumber(mirror.roundWinner);
    o["matchOver"] = json::Value::makeBool(mirror.matchOver);
    o["matchWinners"] = ints(mirror.matchWinners);
    current = json::dump(json::Value::makeObject(o));
    return current.c_str();
}

// The persisted wallet, for the home screen before a match starts.
EMSCRIPTEN_KEEPALIVE int host_coins() { return stats.coins; }

// Declaration plan `index` (from host_state()'s planCount) as wire JSON for
// the declare command's "plan" field, or "" when out of range.
EMSCRIPTEN_KEEPALIVE const char* host_plan(int index) {
    if (index < 0 || index >= static_cast<int>(mirror.plans.size())) {
        current.clear();
        return current.c_str();
    }
    current = json::dump(planValue(mirror.plans[static_cast<std::size_t>(index)]));
    return current.c_str();
}

EMSCRIPTEN_KEEPALIVE void host_stop() {
    room.reset();
}

}  // extern "C"
