#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "net/game_room.hpp"
#include "net/settings_store.hpp"
#include "net/stats_store.hpp"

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
    s.music = false;
    s.sfx = true;
    s.speed = 1.5f;
    s.language = "ne";
    REQUIRE(store.save(s));

    Settings loaded;
    REQUIRE(store.load(loaded));
    CHECK(loaded.stake == 250);
    CHECK(loaded.music == false);
    CHECK(loaded.sfx == true);
    CHECK(loaded.speed == 1.5f);
    CHECK(loaded.language == "ne");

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
    CHECK(statsStore.reset());
}
