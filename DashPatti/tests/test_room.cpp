#include <doctest/doctest.h>

#include <fstream>
#include <string>
#include <vector>

#include "client_rl/client_state.hpp"
#include "net/game_room.hpp"
#include "net/settings_store.hpp"
#include "net/snapshot_store.hpp"
#include "net/stats_store.hpp"
#include "net/wire.hpp"

using namespace dash;

namespace {

struct Recorder {
    std::vector<Event> events;
    void operator()(const Event& ev) { events.push_back(ev); }
    const Event* find(const std::string& type) const {
        for (const Event& e : events) {
            if (e.type == type) return &e;
        }
        return nullptr;
    }
};

}  // namespace

TEST_CASE("room: every seat is told what it is allowed to see") {
    GameRoom room;
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    room.setSeats(seats);

    Recorder r0, r1, r2, r3;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [&](const Event& ev) { r1(ev); });
    room.setHandler(2, [&](const Event& ev) { r2(ev); });
    room.setHandler(3, [&](const Event& ev) { r3(ev); });

    Command cmd;
    cmd.type = "start_match";
    cmd.seat = 0;
    cmd.number = 4242;
    room.submit(cmd);
    room.pump();

    REQUIRE(r0.find("deal") != nullptr);
    REQUIRE(r1.find("deal") != nullptr);
    // the human gets its cards, the others only counts
    CHECK(r0.find("deal")->cards.size() == 10);
    CHECK(r1.find("deal")->cards.empty());
    CHECK(r2.find("deal")->cards.empty());
    CHECK(r3.find("deal")->cards.empty());
    CHECK(r1.find("deal")->counts.size() == 4);
}

TEST_CASE("room: only the seat that owns the turn may act") {
    GameRoom room;
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    room.setSeats(seats);
    Recorder r0;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });

    Command start;
    start.type = "start_match";
    start.number = 77;
    room.submit(start);
    room.pump();

    // seat 0 plays a legal turn, so the table passes to seat 1
    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    room.submit(draw);
    room.pump();
    Command discard;
    discard.type = "discard";
    discard.seat = 0;
    discard.cardIndex = 0;
    room.submit(discard);
    room.pump();
    REQUIRE(room.session().currentSeat() == 1);

    // now seat 0 tries to act out of turn
    Command bad;
    bad.type = "draw";
    bad.seat = 0;
    bad.fromDiscard = false;
    room.submit(bad);
    room.pump();
    const Event* err = r0.find("error");
    REQUIRE(err != nullptr);
    CHECK(err->text.find("turn") != std::string::npos);
}

TEST_CASE("room: the maal rank never changes during a round") {
    GameRoom room;
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    room.setSeats(seats);
    Command start;
    start.type = "start_match";
    start.number = 5;
    room.submit(start);
    room.pump();
    int maal = room.session().maalRank();
    for (int i = 0; i < 40; ++i) {
        Command draw;
        draw.type = "draw";
        draw.seat = room.session().currentSeat();
        room.submit(draw);
        room.pump();
        Command discard;
        discard.type = "discard";
        discard.seat = room.session().currentSeat();
        discard.cardIndex = 0;
        room.submit(discard);
        room.pump();
        CHECK(room.session().maalRank() == maal);
    }
}

TEST_CASE("room: the settings and the stats round-trip") {
    // Write into the current working directory (it exists in every build).
    SettingsStore store("test_settings.json");
    Settings s;
    s.stake = 250;
    s.music = 40;
    s.sfx = 0;
    s.speed = 1.5f;
    s.language = "ne";
    s.aiNames = {"Ram", "", "Sita"};
    s.theme = 2;
    REQUIRE(store.save(s));

    Settings loaded;
    REQUIRE(store.load(loaded));
    CHECK(loaded.stake == 250);
    CHECK(loaded.music == 40);
    CHECK(loaded.sfx == 0);
    CHECK(loaded.speed == 1.5f);
    CHECK(loaded.language == "ne");
    REQUIRE(loaded.aiNames.size() == 3);
    CHECK(loaded.aiNames[0] == "Ram");
    CHECK(loaded.aiNames[1].empty());
    CHECK(loaded.aiNames[2] == "Sita");
    CHECK(loaded.theme == 2);

    // Older saves stored the volumes as on/off booleans: true = full, false = off.
    {
        std::ofstream legacy("test_settings_legacy.json");
        legacy << R"({"music":false,"sfx":true})";
    }
    SettingsStore legacyStore("test_settings_legacy.json");
    Settings legacy;
    REQUIRE(legacyStore.load(legacy));
    CHECK(legacy.music == 0);
    CHECK(legacy.sfx == 100);

    StatsStore statsStore("test_stats.json");
    Stats stats;
    stats.matches = 4;
    stats.wins = 7;
    stats.coins = 1234;
    stats.lastDailyClaim = "2026-12-09";
    MatchRecord rec;
    rec.result = "win";
    rec.stake = 250;
    rec.roundWins = 2;
    rec.coins = 500;
    rec.roundWinners = {0, 2, 0, 1};
    stats.history.push_back(rec);
    REQUIRE(statsStore.save(stats));

    Stats loadedStats;
    REQUIRE(statsStore.load(loadedStats));
    CHECK(loadedStats.matches == 4);
    CHECK(loadedStats.wins == 7);
    CHECK(loadedStats.coins == 1234);
    CHECK(loadedStats.lastDailyClaim == "2026-12-09");

    // Daily check-in: only a strictly later calendar day grants +500, once.
    CHECK(kDailyBonusCoins == 500);
    CHECK(!claimDailyBonus(loadedStats, "2026-12-09"));  // already claimed
    CHECK(loadedStats.coins == 1234);
    CHECK(!claimDailyBonus(loadedStats, "2026-12-01"));  // clock set back
    CHECK(!claimDailyBonus(loadedStats, ""));            // no date, no grant
    CHECK(claimDailyBonus(loadedStats, "2026-12-10"));
    CHECK(loadedStats.coins == 1234 + kDailyBonusCoins);
    CHECK(loadedStats.lastDailyClaim == "2026-12-10");
    CHECK(!claimDailyBonus(loadedStats, "2026-12-10"));  // same day again
    CHECK(claimDailyBonus(loadedStats, "2026-12-11"));
    CHECK(loadedStats.coins == 1234 + 2 * kDailyBonusCoins);

    // A fresh install (no claim date yet) is granted the bonus on first open.
    Stats fresh;
    CHECK(claimDailyBonus(fresh, "2026-12-11"));
    CHECK(fresh.coins == kDailyBonusCoins);

    // todayLocalDate() is a YYYY-MM-DD local date.
    const std::string today = todayLocalDate();
    REQUIRE(today.size() == 10);
    CHECK(today[4] == '-');
    CHECK(today[7] == '-');
    REQUIRE(loadedStats.history.size() == 1);
    CHECK(loadedStats.history[0].result == "win");
    CHECK(loadedStats.history[0].roundWinners == std::vector<int>({0, 2, 0, 1}));
    CHECK(statsStore.reset());
}

TEST_CASE("stats: legacy history without roundWinners loads with an empty list") {
    // A save written before per-round winners were recorded: no
    // "roundWinners" field (and no "tally"/"seats" on the oldest records).
    const std::string path = "test_stats_legacy.json";
    {
        std::ofstream out(path);
        out << "{\"matches\":2,\"rounds\":8,\"wins\":3,\"coins\":700,"
               "\"history\":["
               "{\"result\":\"win\",\"stake\":100,\"roundWins\":2,\"coins\":900,"
               "\"tally\":[2,1,1,0]},"
               "{\"result\":\"lose\",\"stake\":100,\"roundWins\":1,\"coins\":700}"
               "]}";
    }
    StatsStore store(path);
    Stats loaded;
    REQUIRE(store.load(loaded));
    REQUIRE(loaded.history.size() == 2);
    CHECK(loaded.history[0].roundWinners.empty());
    CHECK(loaded.history[0].tally == std::vector<int>({2, 1, 1, 0}));
    CHECK(loaded.history[1].roundWinners.empty());
    CHECK(loaded.history[1].tally.empty());
    // Re-saving keeps the (still empty) field so the file stays valid.
    REQUIRE(store.save(loaded));
    Stats again;
    REQUIRE(store.load(again));
    CHECK(again.history[0].roundWinners.empty());
}

TEST_CASE("wire: events and commands round-trip through JSON frames") {
    Event ev;
    ev.type = "declared";
    ev.seat = 2;
    ev.number = 7;
    ev.text = "hi";
    ev.cards = {{6, 1, true}, {9, 0, false}};
    ev.groups = {{{1, 2, false}}, {{3, 3, false}, {4, 3, false}}};
    ev.counts = {10, 11};
    ev.seats = {2, 0};
    ev.transfers = {{1, 2, 200, true}};

    std::string stream = encodeFrame(eventMessage(ev)) + encodeFrame(pingMessage());
    std::vector<std::string> frames;
    std::string buffer = stream.substr(0, stream.size() / 2);  // partial frame waits
    CHECK(decodeFrames(buffer, frames) == FrameStatus::NeedMore);
    CHECK(frames.empty());
    buffer += stream.substr(stream.size() / 2);
    CHECK(decodeFrames(buffer, frames) == FrameStatus::Ok);
    REQUIRE(frames.size() == 2);

    Event decoded;
    REQUIRE(parseEventMessage(frames[0], decoded));
    CHECK(decoded.type == "declared");
    CHECK(decoded.seat == 2);
    CHECK(decoded.number == 7);
    CHECK(decoded.text == "hi");
    REQUIRE(decoded.cards.size() == 2);
    CHECK(decoded.cards[0].maal);
    CHECK(decoded.groups.size() == 2);
    CHECK(decoded.counts == std::vector<int>({10, 11}));
    CHECK(decoded.transfers.size() == 1);
    CHECK(decoded.transfers[0].topUp);
    CHECK(messageType(frames[1]) == "ping");
    CHECK(!parseEventMessage(frames[1], decoded));

    Command cmd;
    cmd.type = "declare";
    cmd.seat = 3;
    cmd.fromDiscard = true;
    cmd.cardIndex = 4;
    cmd.number = 99;
    cmd.plan.four.cards = {0, 1, 2, 3};
    cmd.plan.threeA.cards = {4, 5, 6};
    cmd.plan.threeB.cards = {7, 8, 9};
    cmd.plan.faltu = 10;
    Command roundTrip;
    REQUIRE(parseCommandMessage(commandMessage(cmd), roundTrip));
    CHECK(roundTrip.type == "declare");
    CHECK(roundTrip.seat == 3);
    CHECK(roundTrip.fromDiscard);
    CHECK(roundTrip.cardIndex == 4);
    CHECK(roundTrip.number == 99);
    CHECK(roundTrip.plan.four.cards == std::vector<int>({0, 1, 2, 3}));
    CHECK(roundTrip.plan.threeB.cards == std::vector<int>({7, 8, 9}));
    CHECK(roundTrip.plan.faltu == 10);

    // draw / discard carry no plan: the parser must accept them (the web
    // client sends hand-built JSON, not commandMessage).
    Command draw;
    REQUIRE(parseCommandMessage(R"({"type":"cmd","cmd":"draw","seat":0,"fromDiscard":true})",
                                draw));
    CHECK(draw.type == "draw");
    CHECK(draw.seat == 0);
    CHECK(draw.fromDiscard);
    CHECK(draw.plan.four.cards.empty());
}

TEST_CASE("room: remote human seats are dealt their own cards and not AI-driven") {
    GameRoom room;
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});   // host seat
    seats.push_back(SeatConfig{true, AiLevel::Default});   // remote player
    seats.push_back(SeatConfig{false, AiLevel::Default});  // AI fill
    room.setSeats(seats);
    Recorder r0, r1, r2;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [&](const Event& ev) { r1(ev); });
    room.setHandler(2, [&](const Event& ev) { r2(ev); });
    room.setSeatCoins(1, 777);

    Command start;
    start.type = "start_match";
    start.seat = 0;
    start.number = 1234;
    room.submit(start);
    room.pump();

    // Both humans receive their own ten cards; the AI seat receives none.
    REQUIRE(r0.find("deal") != nullptr);
    REQUIRE(r1.find("deal") != nullptr);
    CHECK(r0.find("deal")->cards.size() == 10);
    CHECK(r1.find("deal")->cards.size() == 10);
    CHECK(r2.find("deal")->cards.empty());
    CHECK(r1.find("deal")->cards[0].rank == room.session().hand(1)[0].rank);
    CHECK(room.session().player(1).coins == 777);

    // Only the host seat may start a match.
    Command badStart;
    badStart.type = "start_match";
    badStart.seat = 1;
    badStart.number = 5;
    room.submit(badStart);
    room.pump();
    REQUIRE(r1.find("error") != nullptr);

    // Play seat 0's turn; seat 1 (remote human) must NOT be auto-played.
    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    room.submit(draw);
    room.pump();
    Command discard;
    discard.type = "discard";
    discard.seat = 0;
    discard.cardIndex = 0;
    room.submit(discard);
    room.pump();
    REQUIRE(room.session().currentSeat() == 1);
    for (int i = 0; i < 10; ++i) room.update(1.0f);
    CHECK(room.session().currentSeat() == 1);
    CHECK(room.session().hand(1).size() == 10);

    // Seat 1 plays its own turn over the "wire".
    Command draw1;
    draw1.type = "draw";
    draw1.seat = 1;
    room.submit(draw1);
    room.pump();
    REQUIRE(room.session().hand(1).size() == 11);
    const Event* drawn = nullptr;
    for (const Event& e : r1.events)
        if (e.type == "card_drawn") drawn = &e;
    REQUIRE(drawn != nullptr);
    CHECK(drawn->cards.size() == 1);  // the drawn card reaches its owner

    // Disconnect: the seat flips to AI and the room drives it again.
    room.setSeatHuman(1, false);
    Command discard1;
    discard1.type = "discard";
    discard1.seat = 1;
    discard1.cardIndex = 0;
    room.submit(discard1);
    room.pump();
    REQUIRE(room.session().currentSeat() == 2);
    for (int i = 0; i < 20 && room.session().currentSeat() == 2; ++i) room.update(1.0f);
    CHECK(room.session().currentSeat() != 2);  // AI seat 2 played, turn moved on
}

namespace {

// A minimal two-seat setup: seat 0 human, seat 1 AI.
std::vector<SeatConfig> twoSeatConfig() {
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{true, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    return seats;
}

void submitStartMatch(GameRoom& room) {
    Command cmd;
    cmd.type = "start_match";
    cmd.seat = 0;
    cmd.number = 7;
    room.submit(cmd);
    room.pump();
}

}  // namespace

TEST_CASE("room: snapshot save/restore keeps the same next events") {
    GameRoom a;
    a.setSeats(twoSeatConfig());
    Recorder ra, rb;
    a.setHandler(0, [&](const Event& ev) { ra(ev); });
    a.setHandler(1, [&](const Event& ev) { rb(ev); });

    submitStartMatch(a);
    // Seat 0 draws (its hand grows to 11); the turn has not moved yet.
    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    a.submit(draw);
    a.pump();
    REQUIRE(a.session().hand(0).size() == 11);

    const json::Value snap = a.snapshotValue();
    REQUIRE(snap.has("version"));

    // A fresh room restores the snapshot.
    GameRoom b;
    b.setSeats(twoSeatConfig());
    Recorder rb2;
    b.setHandler(0, [&](const Event& ev) { rb2(ev); });
    b.setHandler(1, [&](const Event& ev) { rb(ev); });
    REQUIRE(b.restoreSnapshot(snap));

    // The restored session is identical to the live one.
    CHECK(json::dump(a.session().serialize()) == json::dump(b.session().serialize()));

    // The same next command on both rooms: identical resulting session
    // and identical public events for it.
    Command discard;
    discard.type = "discard";
    discard.seat = 0;
    discard.cardIndex = 0;
    a.submit(discard);
    b.submit(discard);
    a.pump();
    b.pump();
    CHECK(json::dump(a.session().serialize()) == json::dump(b.session().serialize()));
    REQUIRE(ra.find("card_discarded") != nullptr);
    REQUIRE(rb2.find("card_discarded") != nullptr);
}

TEST_CASE("room: snapshot restore rejects corrupt input") {
    GameRoom b;
    b.setSeats(twoSeatConfig());
    const json::Value bad = json::Value::makeNull();
    CHECK_FALSE(b.restoreSnapshot(bad));
    json::Object o;
    o["version"] = json::Value::makeNumber(99);
    const json::Value wrongVersion = json::Value::makeObject(o);
    CHECK_FALSE(b.restoreSnapshot(wrongVersion));
}

TEST_CASE("room: snapshot is written to the store path") {
    const std::string path = "test_snapshot.json";
    GameRoom a;
    a.setSeats(twoSeatConfig());
    a.setSnapshotPath(path);
    Recorder ra, rb;
    a.setHandler(0, [&](const Event& ev) { ra(ev); });
    a.setHandler(1, [&](const Event& ev) { rb(ev); });

    submitStartMatch(a);
    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    a.submit(draw);
    a.pump();

    SnapshotStore store(path);
    json::Value v;
    REQUIRE(store.load(v));
    GameRoom b;
    b.setSeats(twoSeatConfig());
    REQUIRE(b.restoreSnapshot(v));
    CHECK(json::dump(a.session().serialize()) == json::dump(b.session().serialize()));

    // The store also clears the file.
    REQUIRE(store.clear());
    SnapshotStore store2(path);
    json::Value v2;
    CHECK_FALSE(store2.load(v2));
}

TEST_CASE("room: an idle human turn is finished by the ai after the timeout") {
    GameRoom room;
    room.setSeats(twoSeatConfig());
    Recorder r0, r1;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [&](const Event& ev) { r1(ev); });
    room.setHumanTurnTimeout(0.5f);
    CHECK(room.humanTurnTimeout() == doctest::Approx(0.5f));
    submitStartMatch(room);
    REQUIRE(room.session().currentSeat() == 0);

    // Below the timeout nothing happens: the human is still deciding.
    for (int i = 0; i < 5; ++i) room.update(0.05f);  // 0.25 s
    CHECK(r0.find("card_drawn") == nullptr);
    CHECK(room.session().hand(0).size() == 10);

    // Past the timeout the AI draws for the idle seat...
    for (int i = 0; i < 8; ++i) room.update(0.05f);  // 0.65 s total
    REQUIRE(r0.find("card_drawn") != nullptr);
    // ... and discards, so the turn moves on.
    for (int i = 0; i < 12; ++i) room.update(0.05f);
    REQUIRE(r0.find("card_discarded") != nullptr);
    CHECK(room.session().hand(0).size() == 10);
    // Only the turn was handed over: the seat is still human.
    CHECK(room.seatHuman(0));
}

TEST_CASE("room: the human turn timeout can be disabled") {
    GameRoom room;
    room.setSeats(twoSeatConfig());
    Recorder r0;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [](const Event&) {});
    room.setHumanTurnTimeout(0.0f);
    submitStartMatch(room);
    REQUIRE(room.session().currentSeat() == 0);
    for (int i = 0; i < 100; ++i) room.update(0.1f);  // 10 s
    CHECK(r0.find("card_drawn") == nullptr);
    CHECK(room.session().hand(0).size() == 10);
    CHECK(room.session().currentSeat() == 0);
}

TEST_CASE("room: a human action inside the timeout keeps the turn") {
    GameRoom room;
    room.setSeats(twoSeatConfig());
    Recorder r0;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [](const Event&) {});
    room.setHumanTurnTimeout(0.5f);
    submitStartMatch(room);
    REQUIRE(room.session().currentSeat() == 0);

    for (int i = 0; i < 6; ++i) room.update(0.05f);  // 0.3 s
    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    room.submit(draw);
    room.pump();
    REQUIRE(room.session().hand(0).size() == 11);
    // The clock restarted on the accepted command: no AI discard yet.
    for (int i = 0; i < 5; ++i) room.update(0.05f);  // 0.25 s more
    CHECK(r0.find("card_discarded") == nullptr);
}

TEST_CASE("room: play continues in round 2 after next_round") {
    GameRoom room;
    std::vector<SeatConfig> seats;
    seats.push_back(SeatConfig{false, AiLevel::Default});
    seats.push_back(SeatConfig{false, AiLevel::Default});
    room.setSeats(seats);
    room.setHostSeat(0);
    Recorder r0, r1;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [&](const Event& ev) { r1(ev); });
    submitStartMatch(room);

    auto countType = [](const Recorder& r, const char* type) {
        int n = 0;
        for (const Event& e : r.events)
            if (e.type == type) ++n;
        return n;
    };

    // AI vs AI: drive until round 1 ends.
    for (int i = 0; i < 2000 && r0.find("round_over") == nullptr; ++i) room.update(0.5f);
    REQUIRE(r0.find("round_over") != nullptr);

    const int drawnBefore = countType(r0, "card_drawn");
    Command nr;
    nr.type = "next_round";
    nr.seat = 0;
    room.submit(nr);
    room.pump();
    REQUIRE(room.session().roundNo() == 2);

    // update() must keep driving the new round. Regression: startRound
    // left roundEnded_ set after next_round, freezing every later round.
    for (int i = 0; i < 200 && countType(r0, "card_drawn") == drawnBefore; ++i)
        room.update(0.5f);
    CHECK(countType(r0, "card_drawn") > drawnBefore);
}

TEST_CASE("room: player names are sanitized") {
    CHECK(sanitizePlayerName("") == "");
    CHECK(sanitizePlayerName("   ") == "");
    CHECK(sanitizePlayerName("Ramesh") == "Ramesh");
    CHECK(sanitizePlayerName("  Ramesh   Thapa  ") == "Ramesh Thapa");
    CHECK(sanitizePlayerName("Ram@#esh!") == "Ramesh");
    CHECK(sanitizePlayerName("a__b") == "ab");
    CHECK(sanitizePlayerName("नमस्ते") == "");  // non-ASCII cannot shape-render
    CHECK(sanitizePlayerName(std::string(40, 'x')) == std::string(16, 'x'));
    CHECK(sanitizePlayerName(std::string(15, 'x') + " yz") == std::string(15, 'x'));
}

TEST_CASE("room: the hint is private and only on your discard turn") {
    GameRoom room;
    room.setSeats(twoSeatConfig());
    Recorder r0, r1;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [&](const Event& ev) { r1(ev); });
    submitStartMatch(room);
    REQUIRE(room.session().currentSeat() == 0);

    Command hint;
    hint.type = "hint";
    hint.seat = 0;
    // No hint before drawing: the hand still holds 10 cards.
    room.submit(hint);
    room.pump();
    CHECK(r0.find("hint") == nullptr);
    REQUIRE(r0.find("error") != nullptr);

    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    room.submit(draw);
    room.pump();
    REQUIRE(room.session().hand(0).size() == 11);

    room.submit(hint);
    room.pump();
    REQUIRE(r0.find("hint") != nullptr);
    CHECK(r0.find("hint")->number >= 0);
    CHECK(r0.find("hint")->number < 11);
    CHECK(r1.find("hint") == nullptr);  // private: never leaks to the other seat

    // A hint from a seat whose turn it is not is rejected.
    Command stale;
    stale.type = "hint";
    stale.seat = 1;
    room.submit(stale);
    room.pump();
    CHECK(r1.find("hint") == nullptr);
    REQUIRE(r1.find("error") != nullptr);
}

TEST_CASE("room: the broadcast hook only carries public, card-free events") {
    GameRoom room;
    room.setSeats(twoSeatConfig());
    Recorder r0, r1;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [&](const Event& ev) { r1(ev); });
    std::vector<Event> pub;  // what a spectator would receive
    room.setBroadcastHandler([&](const Event& ev) { pub.push_back(ev); });
    submitStartMatch(room);
    REQUIRE(room.session().currentSeat() == 0);

    const auto findPub = [&pub](const std::string& type) {
        for (const Event& e : pub)
            if (e.type == type) return &e;
        return static_cast<const Event*>(nullptr);
    };
    // The deal reaches spectators as counts only; the owner gets its cards.
    REQUIRE(findPub("deal") != nullptr);
    CHECK(findPub("deal")->cards.empty());
    CHECK(findPub("deal")->counts == std::vector<int>({10, 10}));
    REQUIRE(r0.find("deal") != nullptr);
    CHECK(r0.find("deal")->cards.size() == 10);
    CHECK(findPub("match_start") != nullptr);
    CHECK(findPub("maal_set") != nullptr);
    CHECK(findPub("turn_start") != nullptr);

    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    room.submit(draw);
    room.pump();
    REQUIRE(findPub("card_drawn") != nullptr);
    CHECK(findPub("card_drawn")->cards.empty());  // the drawn card stays private
    CHECK(findPub("card_drawn")->counts[0] == 11);

    // The hint is private: seat 0 gets it, the broadcast stream never does.
    Command hint;
    hint.type = "hint";
    hint.seat = 0;
    room.submit(hint);
    room.pump();
    CHECK(r0.find("hint") != nullptr);
    CHECK(findPub("hint") == nullptr);

    // A rejected command errors only its own seat, never the broadcast.
    room.submit(draw);
    room.pump();
    CHECK(findPub("error") == nullptr);

    Command discard;
    discard.type = "discard";
    discard.seat = 0;
    discard.cardIndex = 0;
    room.submit(discard);
    room.pump();
    REQUIRE(findPub("card_discarded") != nullptr);
    CHECK(findPub("card_discarded")->cards.size() == 1);  // the pile card is public
    for (const Event& e : pub) {
        CHECK(e.type != "coins");
        CHECK(e.type != "hint");
        if (e.type == "deal" || e.type == "card_drawn") CHECK(e.cards.empty());
    }
}

TEST_CASE("room: commands from invalid seats (spectator -1) are dropped") {
    GameRoom room;
    room.setSeats(twoSeatConfig());
    Recorder r0;
    room.setHandler(0, [&](const Event& ev) { r0(ev); });
    room.setHandler(1, [](const Event&) {});
    submitStartMatch(room);
    REQUIRE(room.session().currentSeat() == 0);

    for (int seat : {-1, -2, 2, 99}) {
        Command draw;
        draw.type = "draw";
        draw.seat = seat;
        room.submit(draw);
        Command discard;
        discard.type = "discard";
        discard.seat = seat;
        discard.cardIndex = 0;
        room.submit(discard);
        room.pump();
        CHECK(room.session().currentSeat() == 0);
        CHECK(room.session().hand(0).size() == 10);
        CHECK(room.session().hand(1).size() == 10);
    }
}

TEST_CASE("client state: a spectator holds no cards and is never on turn") {
    ClientState st;
    st.localSeat = -1;
    CHECK(st.spectating());

    // Even a deal carrying cards (a rogue host) must not fill the hand.
    Event deal;
    deal.type = "deal";
    deal.number = 1;
    deal.number2 = 21;
    deal.counts = {10, 10};
    deal.cards = {{1, 0, false}, {13, 3, true}};
    st.apply(deal);
    CHECK(st.hand.empty());
    CHECK(st.counts == std::vector<int>({10, 10}));

    Event ts;
    ts.type = "turn_start";
    ts.number = 0;
    st.apply(ts);
    CHECK_FALSE(st.ourTurn());
    CHECK(st.phase == Phase::Idle);
    CHECK_FALSE(st.mustDraw());
    CHECK_FALSE(st.mustDiscard());

    // Another seat's draw updates counts/stock but never the spectating hand.
    Event drawn;
    drawn.type = "card_drawn";
    drawn.seat = 0;
    drawn.number = 20;
    drawn.text2 = "stock";
    drawn.counts = {11, 10};
    drawn.cards = {{5, 2, false}};
    st.apply(drawn);
    CHECK(st.hand.empty());
    CHECK(st.counts[0] == 11);
    CHECK(st.stockCount == 20);

    // The seat -1 catch-up snapshot itself carries an empty hand.
    GameRoom room;
    room.setSeats(twoSeatConfig());
    room.setHandler(0, [](const Event&) {});
    room.setHandler(1, [](const Event&) {});
    submitStartMatch(room);
    const std::string snap = json::dump(snapshotValue(room.session(), -1));
    const json::Value parsed = json::parse(snap);
    CHECK(parsed.get("hand").asArray().empty());
    CHECK(parsed.get("counts").asArray().size() == 2);

    st.applySnapshot(snap);
    CHECK(st.hand.empty());
    CHECK(st.counts.size() == 2);
    CHECK_FALSE(st.ourTurn());
    CHECK(st.phase == Phase::Idle);
}
