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
    std::vector<Event> events;

    explicit Joiner(int port) : link("127.0.0.1", port) {}

    void pump() {
        for (auto& te : link.drain()) {
            if (te.kind == TransportEventKind::Connected) {
                link.sendText(helloMessage(1500));
            } else if (te.kind == TransportEventKind::Message) {
                if (messageType(te.text) == "welcome") {
                    const json::Value root = json::parse(te.text);
                    welcomeSeat = root.get("seat").asInt(-99);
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
    REQUIRE(host.start(4, 200, 30, 1.0f, false, 1000, true, 0, false));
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
