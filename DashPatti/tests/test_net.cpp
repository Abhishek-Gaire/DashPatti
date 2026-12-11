#include <doctest/doctest.h>

#include <chrono>
#include <thread>

#include "client_rl/net_link.hpp"
#include "net/wire.hpp"

using namespace dash;
using namespace std::chrono_literals;

namespace {

// Drains one join link, feeding envelopes the way App::pollJoin does, and
// collects the game events it receives. Returns the welcome seat (-2 = none).
struct Joiner {
    TcpJoinLink link{"127.0.0.1", 0};
    int welcomeSeat = -2;
    std::vector<std::string> names;  // last names[] broadcast by the host
    std::vector<Event> events;
    std::string snapshotJson;  // last catch-up "state" snapshot object

    explicit Joiner(int port) : link("127.0.0.1", port) {}

    void pump() {
        for (auto& te : link.drain()) {
            if (te.kind == TransportEventKind::Connected) {
                link.sendText(helloMessage(1500, "Ramesh"));
            } else if (te.kind == TransportEventKind::Message) {
                if (messageType(te.text) == "welcome") {
                    const json::Value root = json::parse(te.text);
                    welcomeSeat = root.get("seat").asInt(-99);
                }
                if (messageType(te.text) == "state") {
                    parseSnapshotMessage(te.text, snapshotJson);
                }
                if (messageType(te.text) == "seats") {
                    names.clear();
                    for (const json::Value& v : json::parse(te.text).get("names").asArray())
                        names.push_back(v.asString());
                }
                Event ev;
                if (parseEventMessage(te.text, ev)) events.push_back(ev);
            }
        }
    }

    const Event* find(const std::string& type) const {
        for (const Event& e : events)
            if (e.type == type) return &e;
        return nullptr;
    }
    const Event* findLast(const std::string& type) const {
        const Event* found = nullptr;
        for (const Event& e : events)
            if (e.type == type) found = &e;
        return found;
    }
};

}  // namespace

TEST_CASE("net: a TCP joiner is seated, dealt in, and can play its turn") {
    HostLink host;
    REQUIRE(host.start(4, 200, 30, 1.0f, false, 1000, true, 0, false, "Hosty"));
    const int port = host.snapshot().tcpPort;
    REQUIRE(port > 0);
    CHECK_FALSE(host.snapshot().tcpFailed);

    Joiner joiner(port);
    joiner.link.start();

    std::vector<Event> hostEvents;
    auto pumpHost = [&] {
        for (const Event& ev : host.drainLocal()) hostEvents.push_back(ev);
    };

    // Wait for the welcome + seat assignment.
    for (int i = 0; i < 500 && joiner.welcomeSeat == -2; ++i) {
        joiner.pump();
        std::this_thread::sleep_for(10ms);
    }
    REQUIRE(joiner.welcomeSeat == 1);
    for (int i = 0; i < 200; ++i) {
        if (host.snapshot().occupied.size() == 4 && host.snapshot().occupied[1] == 1 &&
            host.snapshot().wallets[1] == 1500)
            break;
        std::this_thread::sleep_for(10ms);
    }
    CHECK(host.snapshot().occupied[1] == 1);
    // The hello name reached the host's lobby (and the seats broadcast).
    REQUIRE(host.snapshot().names.size() == 4);
    CHECK(host.snapshot().names[0] == "Hosty");
    CHECK(host.snapshot().names[1] == "Ramesh");
    // ... and the joiner sees both names in the seats broadcast.
    for (int i = 0; i < 100 && (joiner.names.size() < 2 || joiner.names[1] != "Ramesh"); ++i) {
        joiner.pump();
        std::this_thread::sleep_for(10ms);
    }
    REQUIRE(joiner.names.size() == 4);
    CHECK(joiner.names[0] == "Hosty");
    CHECK(joiner.names[1] == "Ramesh");
    CHECK(host.snapshot().wallets[1] == 1500);

    host.startMatch(4242, 0, 1000);

    // Both endpoints should receive the deal; the joiner gets its own cards.
    for (int i = 0; i < 500 && !(joiner.find("deal") && joiner.find("match_start")); ++i) {
        joiner.pump();
        pumpHost();
        std::this_thread::sleep_for(10ms);
    }
    REQUIRE(joiner.find("deal") != nullptr);
    CHECK(joiner.find("deal")->cards.size() == 10);
    pumpHost();
    const Event* hostDeal = nullptr;
    for (const Event& e : hostEvents)
        if (e.type == "deal") hostDeal = &e;
    REQUIRE(hostDeal != nullptr);
    CHECK(hostDeal->cards.size() == 10);

    // Drive the table until the joiner (seat 1) has drawn and discarded.
    auto sendPlay = [&](bool viaJoiner) {
        Command draw;
        draw.type = "draw";
        draw.seat = viaJoiner ? 1 : 0;
        Command discard;
        discard.type = "discard";
        discard.seat = draw.seat;
        discard.cardIndex = 0;
        if (viaJoiner) {
            joiner.link.sendCommand(draw);
            joiner.link.sendCommand(discard);
        } else {
            host.submit(draw);
            host.submit(discard);
        }
    };
    bool joinerDrew = false, joinerDiscardedAtHost = false;
    int actedTurnStartAt = -1;  // index into joiner.events of the last acted turn_start
    for (int i = 0; i < 2000 && !(joinerDrew && joinerDiscardedAtHost); ++i) {
        joiner.pump();
        pumpHost();
        for (size_t ti = 0; ti < joiner.events.size(); ++ti) {
            const Event& e = joiner.events[ti];
            if (e.type != "turn_start" || static_cast<int>(ti) <= actedTurnStartAt) continue;
            actedTurnStartAt = static_cast<int>(ti);
            if (e.number == 1)
                sendPlay(true);
            else if (e.number >= 2)
                break;  // AI seats play themselves; wait for the turn to come back
            else
                sendPlay(false);
            break;
        }
        for (const Event& e : joiner.events)
            if (e.type == "card_drawn" && e.seat == 1 && e.cards.size() == 1) joinerDrew = true;
        for (const Event& e : hostEvents)
            if (e.type == "card_discarded" && e.seat == 1) joinerDiscardedAtHost = true;
        std::this_thread::sleep_for(10ms);
    }
    CHECK(joinerDrew);               // the drawn card reached its owner
    CHECK(joinerDiscardedAtHost);    // and the host saw the discard

    // Disconnect frees the seat (back to AI on the host).
    joiner.link.stop();
    for (int i = 0; i < 300; ++i) {
        if (host.snapshot().occupied.size() == 4 && host.snapshot().occupied[1] == 0) break;
        std::this_thread::sleep_for(10ms);
    }
    CHECK(host.snapshot().occupied[1] == 0);
    host.stop();
}

TEST_CASE("net: hello, welcome and seats carry player names") {
    const std::string hello = helloMessage(500, "Ramesh");
    const json::Value h = json::parse(hello);
    CHECK(messageType(hello) == "hello");
    CHECK(h.get("coins").asInt(0) == 500);
    CHECK(h.get("name").asString() == "Ramesh");

    const std::vector<std::string> names{"Host", "Ramesh", "", ""};
    const json::Value w = json::parse(welcomeMessage(1, 4, 200, 0, names));
    CHECK(messageType(welcomeMessage(1, 4, 200, 0, names)) == "welcome");
    CHECK(w.get("seat").asInt(-1) == 1);
    REQUIRE(w.get("names").asArray().size() == 4);
    CHECK(w.get("names").asArray()[0].asString() == "Host");
    CHECK(w.get("names").asArray()[1].asString() == "Ramesh");
    CHECK(w.get("names").asArray()[2].asString() == "");

    const std::string seats = seatsMessage(std::vector<int>{1, 1, 0, 0}, 4, false, names);
    const json::Value s = json::parse(seats);
    CHECK(messageType(seats) == "seats");
    CHECK(s.get("occupied").asArray().size() == 4);
    REQUIRE(s.get("names").asArray().size() == 4);
    CHECK(s.get("names").asArray()[3].asString() == "");
}

TEST_CASE("net: a peer beyond the table spectates instead of being dropped") {
    HostLink host;
    REQUIRE(host.start(2, 200, 30, 1.0f, false, 1000, true, 0, false, "Hosty"));
    const int port = host.snapshot().tcpPort;
    REQUIRE(port > 0);

    Joiner player(port);
    player.link.start();
    for (int i = 0; i < 500 && player.welcomeSeat == -2; ++i) {
        player.pump();
        std::this_thread::sleep_for(10ms);
    }
    REQUIRE(player.welcomeSeat == 1);

    // The table is full (host + player): the next peer is seated -1 and
    // kept connected as a spectator.
    Joiner watcher(port);
    watcher.link.start();
    for (int i = 0; i < 500 && watcher.welcomeSeat == -2; ++i) {
        watcher.pump();
        std::this_thread::sleep_for(10ms);
    }
    CHECK(watcher.welcomeSeat == -1);
    CHECK(watcher.link.connected());
    for (int i = 0; i < 200 && host.snapshot().spectators != 1; ++i)
        std::this_thread::sleep_for(10ms);
    CHECK(host.snapshot().spectators == 1);
    CHECK(host.snapshot().occupied[1] == 1);  // the real player's seat is untouched

    host.startMatch(4242, 0, 1000);
    for (int i = 0; i < 500 && !(watcher.find("deal") && watcher.find("match_start")); ++i) {
        watcher.pump();
        player.pump();
        std::this_thread::sleep_for(10ms);
    }
    REQUIRE(watcher.find("deal") != nullptr);
    CHECK(watcher.find("deal")->cards.empty());  // counts only, never a hand
    CHECK(watcher.find("deal")->counts.size() == 2);
    CHECK(player.find("deal") != nullptr);
    CHECK(player.find("deal")->cards.size() == 10);  // the seated player still gets theirs
    CHECK(watcher.find("maal_set") != nullptr);
    CHECK(watcher.find("turn_start") != nullptr);

    // The host seat plays a turn; the spectator watches the public events.
    Command draw;
    draw.type = "draw";
    draw.seat = 0;
    Command discard;
    discard.type = "discard";
    discard.seat = 0;
    discard.cardIndex = 0;
    host.submit(draw);
    host.submit(discard);
    for (int i = 0; i < 500 && !watcher.findLast("card_discarded"); ++i) {
        watcher.pump();
        std::this_thread::sleep_for(10ms);
    }
    const Event* seenDrawn = watcher.findLast("card_drawn");
    REQUIRE(seenDrawn != nullptr);
    CHECK(seenDrawn->seat == 0);
    CHECK(seenDrawn->cards.empty());

    // A spectator's commands are dropped: it can neither play nor error.
    Command cheat;
    cheat.type = "draw";
    cheat.seat = 0;
    watcher.link.sendCommand(cheat);
    watcher.link.sendCommand(discard);
    for (int i = 0; i < 100; ++i) {
        watcher.pump();
        player.pump();
        std::this_thread::sleep_for(10ms);
    }
    for (const Event& e : watcher.events) {
        CHECK(e.type != "hint");
        CHECK(e.type != "coins");
        CHECK(e.type != "error");
        if (e.type == "deal" || e.type == "card_drawn") CHECK(e.cards.empty());
    }

    // A spectator joining mid-match gets a catch-up snapshot with no hand.
    Joiner late(port);
    late.link.start();
    for (int i = 0; i < 500 && (late.welcomeSeat == -2 || late.snapshotJson.empty()); ++i) {
        late.pump();
        std::this_thread::sleep_for(10ms);
    }
    CHECK(late.welcomeSeat == -1);
    REQUIRE(!late.snapshotJson.empty());
    const json::Value snap = json::parse(late.snapshotJson);
    CHECK(snap.get("hand").asArray().empty());
    CHECK(snap.get("counts").asArray().size() == 2);
    for (int i = 0; i < 200 && host.snapshot().spectators != 2; ++i)
        std::this_thread::sleep_for(10ms);
    CHECK(host.snapshot().spectators == 2);

    // Disconnecting spectators frees no seat and disturbs no player.
    watcher.link.stop();
    late.link.stop();
    for (int i = 0; i < 300 && host.snapshot().spectators != 0; ++i)
        std::this_thread::sleep_for(10ms);
    CHECK(host.snapshot().spectators == 0);
    CHECK(host.snapshot().occupied[1] == 1);
    player.link.stop();
    host.stop();
}
