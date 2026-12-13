#include "game_room.hpp"

#include <cstdio>

#include "core/rules.hpp"

namespace dash {

GameRoom::GameRoom() { handlers_.resize(1); }

void GameRoom::setSeats(const std::vector<SeatConfig>& seats) {
    seats_ = seats;
    handlers_.assign(seats.size(), Handler());
    queues_.assign(seats.size(), EventQueue());
    policies_.clear();
    policySeeds_.clear();
}

void GameRoom::setHandler(int seat, Handler handler) {
    if (seat < 0 || seat >= static_cast<int>(handlers_.size())) return;
    handlers_[static_cast<size_t>(seat)] = std::move(handler);
}

void GameRoom::setStake(int stake) {
    stake_ = std::min(kStakeMax, std::max(kStakeMin, stake));
}

void GameRoom::submit(const Command& cmd) {
    std::lock_guard<std::mutex> lock(submitMutex_);
    queue_.push_back(cmd);
}

bool GameRoom::isHuman(int seat) const {
    if (seats_.empty()) return seat == 0;  // legacy default before setSeats
    return seat >= 0 && seat < static_cast<int>(seats_.size()) &&
           seats_[static_cast<size_t>(seat)].human;
}

void GameRoom::setSeatCoins(int seat, int coins) {
    if (seat < 0) return;
    if (static_cast<int>(seatCoins_.size()) <= seat)
        seatCoins_.resize(static_cast<size_t>(seat) + 1, -1);
    seatCoins_[static_cast<size_t>(seat)] = coins;
}

void GameRoom::setSeatHuman(int seat, bool human) {
    if (seat < 0 || seat >= static_cast<int>(seats_.size())) return;
    seats_[static_cast<size_t>(seat)].human = human;
}

void GameRoom::emit(const Event& ev, int seat) {
    if (seat < 0 || seat >= static_cast<int>(handlers_.size())) return;
    if (verbose_) {
        printf("EV %s seat=%d%s%s\n", ev.type.c_str(), seat, ev.text.empty() ? "" : " text=",
               ev.text.c_str());
    }
    // The transport only enqueues; the events are handed over once per frame.
    queues_[static_cast<size_t>(seat)].push(ev);
}

void GameRoom::deliver() {
    std::vector<Event> out;
    for (size_t seat = 0; seat < handlers_.size(); ++seat) {
        if (!handlers_[seat]) continue;
        queues_[seat].drain(out);
        for (const Event& ev : out) handlers_[seat](ev);
    }
}

void GameRoom::emitAll(const Event& ev) {
    for (int s = 0; s < static_cast<int>(handlers_.size()); ++s) emit(ev, s);
    broadcast(ev);
}

void GameRoom::broadcast(const Event& ev) {
    if (broadcastHandler_) broadcastHandler_(ev);
}

void GameRoom::pump() {
    std::deque<Command> pending;
    {
        std::lock_guard<std::mutex> lock(submitMutex_);
        pending.swap(queue_);
    }
    while (!pending.empty()) {
        Command cmd = pending.front();
        pending.pop_front();
        handle(cmd);
    }
    flushDirty();
    deliver();
}

void GameRoom::setDirty() { dirty_ = true; }

void GameRoom::flushDirty() {
    if (dirty_) {
        maybeSaveSnapshot();
        dirty_ = false;
    }
}

void GameRoom::clearSnapshot() {
    snapshotStore_.clear();
}

// Save the current room state when the queue drained with pending changes;
// a match that is over (or not started) leaves no snapshot behind.
void GameRoom::maybeSaveSnapshot() {
    if (started_ && !matchEnded_) {
        if (!snapshotStore_.path().empty()) snapshotStore_.save(snapshotValue());
    } else {
        snapshotStore_.clear();
    }
}

void GameRoom::handle(const Command& cmd) {
    if (verbose_) printf("CMD %s\n", cmd.type.c_str());
    // Spectators (seat -1) and any other out-of-range seat may not act:
    // drop the command before it can touch a session hand.  The host link
    // already refuses spectator commands; the room is the last line.
    {
        const int seatLimit = seats_.empty() ? 1 : static_cast<int>(seats_.size());
        if (cmd.seat < 0 || cmd.seat >= seatLimit) return;
    }
    // Mutating commands (including the AI actions routed through
    // applyAiAction) dirty the snapshot state.
    if (cmd.type == "draw" || cmd.type == "discard" || cmd.type == "declare" ||
        cmd.type == "next_round")
        setDirty();

    if (cmd.type == "start_match") {
        if (cmd.seat != hostSeat_) {
            Event ev;
            ev.type = "error";
            ev.text = "only the host can start the match";
            emit(ev, cmd.seat);
            return;
        }
        startMatch(cmd);
        return;
    }
    if (!started_) {
        Event ev;
        ev.type = "error";
        ev.text = "no match has been started";
        emit(ev, cmd.seat);
        return;
    }
    if (cmd.type == "next_round") {
        if (cmd.seat != hostSeat_) {
            Event ev;
            ev.type = "error";
            ev.text = "only the host can advance the round";
            emit(ev, cmd.seat);
            return;
        }
        if (session_.roundNo() >= kRoundsPerMatch) {
            endMatch();
        } else {
            session_.nextRound();
            startRound();
        }
        return;
    }
    if (cmd.type == "draw") {
        const size_t before = session_.hand(cmd.seat).size();
        if (!session_.draw(cmd.seat, cmd.fromDiscard ? DrawSource::Discard : DrawSource::Stock)) {
            Event ev;
            ev.type = "error";
            ev.text = session_.lastError();
            emit(ev, cmd.seat);
            return;
        }
        resetTurnIdle();  // the human is back: restart the idle clock
        Event ev;
        ev.type = "card_drawn";
        ev.seat = cmd.seat;
        ev.number = session_.stockCount();
        ev.text2 = cmd.fromDiscard ? "discard" : "stock";
        ev.counts.resize(static_cast<size_t>(session_.seatCount()));
        for (int s = 0; s < session_.seatCount(); ++s) {
            ev.counts[static_cast<size_t>(s)] = static_cast<int>(session_.hand(s).size());
        }
        if (isHuman(cmd.seat) && session_.hand(cmd.seat).size() > before) {
            // Only the drawn card travels - and only to its owner.
            const Card& c = session_.hand(cmd.seat).back();
            ev.cards.push_back(CardInfo{c.rank, c.suit, c.rank == session_.maalRank()});
        }
        emit(ev, cmd.seat);
        // Spectators see the draw's public facts (counts, stock, source)
        // but never the drawn card itself.
        Event pub = ev;
        pub.cards.clear();
        broadcast(pub);
        if (session_.reshuffledThisDraw()) {
            Event rs;
            rs.type = "stock_reshuffled";
            rs.seat = cmd.seat;
            rs.number = session_.stockCount();
            // The maal rank does NOT change when the stock is rebuilt.
            rs.number2 = session_.maalRank();
            emitAll(rs);
        }
        return;
    }
    if (cmd.type == "discard") {
        if (verbose_) {
            printf("   discard seat=%d index=%d hand=%zu\n", cmd.seat, cmd.cardIndex,
                   session_.hand(cmd.seat).size());
        }
        if (!session_.discard(cmd.seat, cmd.cardIndex)) {
            Event ev;
            ev.type = "error";
            ev.text = session_.lastError();
            emit(ev, cmd.seat);
            return;
        }
        resetTurnIdle();
        Event ev;
        ev.type = "card_discarded";
        ev.seat = cmd.seat;
        // The discarded card was removed from the hand; the room remembers it
        // in the discard pile.
        if (!session_.discardPile().empty()) {
            const Card& c = session_.discardPile().back();
            ev.cards.push_back(CardInfo{c.rank, c.suit, c.rank == session_.maalRank()});
        }
        ev.counts.resize(static_cast<size_t>(session_.seatCount()));
        for (int s = 0; s < session_.seatCount(); ++s) {
            ev.counts[static_cast<size_t>(s)] = static_cast<int>(session_.hand(s).size());
        }
        emitAll(ev);
        return;
    }
    if (cmd.type == "declare") {
        if (!session_.declare(cmd.seat, cmd.plan)) {
            Event ev;
            ev.type = "error";
            ev.text = session_.lastError();
            emit(ev, cmd.seat);
            return;
        }
        resetTurnIdle();
        Event ev;
        ev.type = "declared";
        ev.seat = cmd.seat;
        const std::vector<Card>& hand = session_.hand(cmd.seat);
        const MeldPlan& plan = session_.winningPlan();
        auto group = [&](const MeldGroup& g) {
            std::vector<CardInfo> gi;
            for (int i : g.cards) {
                if (i >= 0 && i < static_cast<int>(hand.size())) {
                    gi.push_back(CardInfo{hand[static_cast<size_t>(i)].rank,
                                          hand[static_cast<size_t>(i)].suit,
                                          hand[static_cast<size_t>(i)].rank == session_.maalRank()});
                }
            }
            ev.groups.push_back(gi);
        };
        group(plan.four);
        group(plan.threeA);
        group(plan.threeB);
        if (plan.faltu >= 0 && plan.faltu < static_cast<int>(hand.size())) {
            ev.cards.push_back(CardInfo{hand[static_cast<size_t>(plan.faltu)].rank,
                                        hand[static_cast<size_t>(plan.faltu)].suit,
                                        hand[static_cast<size_t>(plan.faltu)].rank == session_.maalRank()});
        }
        emitAll(ev);
        endRound();
        return;
    }
    if (cmd.type == "hint") {
        // Private advice for the seat that owns the turn: the index of the
        // card the discard heuristic would throw.  Only with 11 cards, and
        // only ever sent back to the asking seat.
        const int handSize = cmd.seat >= 0 && cmd.seat < session_.seatCount()
                                 ? static_cast<int>(session_.hand(cmd.seat).size())
                                 : 0;
        if (roundEnded_ || matchEnded_ || cmd.seat != session_.currentSeat() ||
            handSize != kCardsPerHand + 1 ||
            cmd.seat >= static_cast<int>(policies_.size())) {
            Event ev;
            ev.type = "error";
            ev.text = "no hint right now";
            emit(ev, cmd.seat);
            return;
        }
        const AiView view(session_, cmd.seat);
        const int idx =
            policies_[static_cast<size_t>(cmd.seat)]->hintDiscard(view);
        Event ev;
        ev.type = "hint";
        ev.seat = cmd.seat;
        ev.number = idx;
        emit(ev, cmd.seat);
        return;
    }
    if (cmd.type == "goto_scene" || cmd.type == "set_setting" || cmd.type == "reset_settings" ||
        cmd.type == "reset_stats" || cmd.type == "new_match" || cmd.type == "confirm_leave") {
        // Navigation and settings are handled by the client; the room only
        // needs to honour "new_match" (a fresh match with the same setup).
        if (cmd.type == "new_match") {
            started_ = false;
            roundEnded_ = false;
            matchEnded_ = false;
            Command fresh;
            fresh.type = "start_match";
            fresh.seat = hostSeat_;
            fresh.number = session_.seed();
            handle(fresh);
        }
        return;
    }

    Event ev;
    ev.type = "error";
    ev.text = "unknown command";
    emit(ev, cmd.seat);
}

void GameRoom::startMatch(const Command& cmd) {
    // A new match starts clean: no snapshot of the previous match is kept.
    clearSnapshot();
    seed_ = static_cast<uint64_t>(cmd.number);
    std::vector<int> levels;
    for (const SeatConfig& sc : seats_) levels.push_back(sc.level == AiLevel::MonteCarlo ? 1 : 0);

    session_.newMatch(seed_, static_cast<int>(seats_.size()), stake_);

    policies_.clear();
    policySeeds_.clear();
    for (size_t i = 0; i < seats_.size(); ++i) {
        uint64_t s = seed_ * 31ull + static_cast<uint64_t>(i) * 977ull + 7ull;
        policies_.push_back(makeAi(seats_[i].level, s, aiPlayouts_));
        policySeeds_.push_back(s);
    }
    started_ = true;
    roundEnded_ = false;
    matchEnded_ = false;
    watchedTurnSeat_ = -1;
    resetTurnIdle();
    for (size_t i = 0; i < seats_.size(); ++i) {
        // Human seats start from the wallet their client reported; AI
        // seats get the session default (their transfers are topped up).
        int wallet = i < seatCoins_.size() ? seatCoins_[i] : -1;
        session_.player(static_cast<int>(i)).coins = wallet >= 0 ? wallet : 1000;
    }

    Event welcome;
    welcome.type = "welcome";
    welcome.seats.resize(seats_.size());
    welcome.counts.resize(seats_.size());  // human flags, parallel to seats[]
    for (size_t i = 0; i < seats_.size(); ++i) {
        welcome.seats[i] = seats_[i].level == AiLevel::MonteCarlo ? 1 : 0;
        welcome.counts[i] = seats_[i].human ? 1 : 0;
    }
    emitAll(welcome);

    Event ms;
    ms.type = "match_start";
    ms.number = session_.roundNo();
    ms.number2 = stake_;
    emitAll(ms);

    startRound();
}

void GameRoom::startRound() {
    roundEnded_ = false;  // next_round reaches here with it still set
    Event base;
    base.type = "deal";
    base.number = session_.roundNo();
    base.number2 = session_.stockCount();
    base.counts.resize(static_cast<size_t>(session_.seatCount()));
    for (int s = 0; s < session_.seatCount(); ++s) {
        base.counts[static_cast<size_t>(s)] = static_cast<int>(session_.hand(s).size());
    }
    // The privacy invariant: a seat only ever receives its OWN cards.
    for (int s = 0; s < session_.seatCount(); ++s) {
        Event ev = base;
        ev.seat = s;
        if (isHuman(s)) {
            for (const Card& c : session_.hand(s)) {
                ev.cards.push_back(CardInfo{c.rank, c.suit, c.rank == session_.maalRank()});
            }
        }
        emit(ev, s);
    }
    // Spectators get the same deal with no cards at all (base never
    // carries any): counts/stock/round only.
    broadcast(base);

    Event mu;
    mu.type = "maal_set";
    mu.number = session_.maalRank();
    if (session_.faceUp()) {
        mu.text = cardName(*session_.faceUp());
        mu.number2 = session_.faceUp()->rank;
    }
    emitAll(mu);

    Event ts;
    ts.type = "turn_start";
    ts.number = session_.currentSeat();
    emitAll(ts);
    aiDelay_ = 0.25f / std::max(0.2f, speed_);
    watchedTurnSeat_ = -1;
    resetTurnIdle();
}

void GameRoom::endRound() {
    roundEnded_ = true;
    Event ev;
    ev.type = "round_over";
    ev.number = session_.roundWinner();
    ev.seats.resize(static_cast<size_t>(session_.seatCount()));
    for (int s = 0; s < session_.seatCount(); ++s) {
        ev.seats[static_cast<size_t>(s)] = session_.player(s).roundWins;
    }
    emitAll(ev);
}

void GameRoom::endMatch() {
    matchEnded_ = true;
    clearSnapshot();  // a finished match has no resume
    auto transfers = session_.finishMatch();

    Event ev;
    ev.type = "match_over";
    ev.seats = session_.matchWinners();
    ev.number = session_.roundNo();
    emitAll(ev);

    // One coins event per seat, each carrying that seat's final wallet, so
    // every client persists its own balance. The same finals seed the next
    // match's starting wallets.
    for (int s = 0; s < session_.seatCount(); ++s) {
        Event coins;
        coins.type = "coins";
        coins.seat = s;
        for (const CoinTransfer& t : transfers) {
            coins.transfers.push_back(TransferInfo{t.from, t.to, t.amount, t.topUp});
        }
        coins.number = session_.player(s).coins;
        if (s < static_cast<int>(seatCoins_.size()))
            seatCoins_[static_cast<size_t>(s)] = coins.number;
        emit(coins, s);
    }
}

void GameRoom::applyAiAction(const AiAction& action, int seat) {
    if (action.type == AiAction::Type::Declare) {
        Command cmd;
        cmd.type = "declare";
        cmd.seat = seat;
        cmd.plan = action.plan;
        handle(cmd);
        return;
    }
    if (action.type == AiAction::Type::Draw) {
        Command cmd;
        cmd.type = "draw";
        cmd.seat = seat;
        cmd.fromDiscard = action.fromDiscard;
        handle(cmd);
        return;
    }
    Command cmd;
    cmd.type = "discard";
    cmd.seat = seat;
    cmd.cardIndex = action.cardIndex;
    handle(cmd);
}

void GameRoom::runAiIfNeeded() {
    if (!started_ || roundEnded_ || matchEnded_) return;
    int seat = session_.currentSeat();
    // Human seats are driven by their commands - except a turn the idle
    // timeout handed over (timeoutSeat_); that one is played by the AI.
    if (isHuman(seat) && timeoutSeat_ != seat) return;
    if (seat < 0 || seat >= static_cast<int>(policies_.size())) return;
    AiView view(session_, seat);
    AiAction action = policies_[static_cast<size_t>(seat)]->chooseAction(view);
    applyAiAction(action, seat);
}

void GameRoom::update(float dt) {
    if (!started_ || roundEnded_ || matchEnded_) return;

    // Human turn timeout (10 Mahra #2): a connected human who does nothing
    // must not stall the match.  After humanTurnTimeout_ seconds the AI
    // finishes that turn; the seat stays human for the turns after it.
    const int turnSeat = session_.currentSeat();
    if (turnSeat != watchedTurnSeat_) {
        watchedTurnSeat_ = turnSeat;
        resetTurnIdle();
        aiDelay_ = kAiStepSeconds / std::max(0.2f, speed_);  // pause before an AI moves
    }
    if (humanTurnTimeout_ > 0.0f && isHuman(turnSeat)) {
        turnIdle_ += dt;
        if (turnIdle_ >= humanTurnTimeout_ && timeoutSeat_ != turnSeat) {
            timeoutSeat_ = turnSeat;
            aiDelay_ = 0.0f;  // hand the idle turn to the AI now
        }
    }

    aiDelay_ -= dt;
    if (aiDelay_ > 0.0f) return;
    runAiIfNeeded();
    deliver();
    if (roundEnded_ || matchEnded_) {
        flushDirty();  // the AI may have ended the round/match
        return;
    }
    // A timed-out human's turn is finished quickly; AI seats take their time.
    const float step = isHuman(turnSeat) ? 0.45f : kAiStepSeconds;
    aiDelay_ = step / std::max(0.2f, speed_);
    Event ts;
    ts.type = "turn_start";
    ts.number = session_.currentSeat();
    emitAll(ts);
    flushDirty();
}

void GameRoom::setHumanTurnTimeout(float seconds) {
    humanTurnTimeout_ = std::max(0.0f, seconds);
    watchedTurnSeat_ = -1;
    resetTurnIdle();
}

void GameRoom::resetTurnIdle() {
    turnIdle_ = 0.0f;
    timeoutSeat_ = -2;
}

// ------------------------------------------------------------ snapshot
json::Value GameRoom::snapshotValue() const {
    json::Object o;
    o["version"] = json::Value::makeNumber(1);
    o["started"] = json::Value::makeBool(started_);
    o["roundEnded"] = json::Value::makeBool(roundEnded_);
    o["matchEnded"] = json::Value::makeBool(matchEnded_);

    json::Array seats = json::Array{};
    for (const SeatConfig& sc : seats_) {
        json::Object so;
        so["human"] = json::Value::makeBool(sc.human);
        so["level"] = json::Value::makeNumber(sc.level == AiLevel::MonteCarlo ? 1 : 0);
        seats.push_back(json::Value::makeObject(so));
    }
    o["seats"] = json::Value::makeArray(seats);

    o["stake"] = json::Value::makeNumber(stake_);
    o["hostSeat"] = json::Value::makeNumber(hostSeat_);

    json::Array seatCoins;
    for (int c : seatCoins_) seatCoins.push_back(json::Value::makeNumber(c));
    o["seatCoins"] = json::Value::makeArray(seatCoins);

    json::Array policySeeds;
    for (uint64_t s : policySeeds_) policySeeds.push_back(uint64Value(s));
    o["policySeeds"] = json::Value::makeArray(policySeeds);

    json::Array policyRng;
    for (const std::unique_ptr<AiPolicy>& p : policies_) {
        std::vector<std::string> texts;
        p->snapshotState(texts);
        for (const std::string& t : texts) policyRng.push_back(json::Value::makeString(t));
    }
    o["policyRng"] = json::Value::makeArray(policyRng);

    o["session"] = session_.serialize();
    return json::Value::makeObject(o);
}

bool GameRoom::restoreSnapshot(const json::Value& v) {
    if (v.type != json::Value::Type::Object) return false;
    if (intField(v.get("version"), 0) != 1) return false;
    const bool started = boolField(v.get("started"), false);
    const bool roundEnded = boolField(v.get("roundEnded"), false);
    const bool matchEnded = boolField(v.get("matchEnded"), false);
    if (roundEnded && matchEnded) return false;

    // seats
    const json::Array& sa = v.get("seats").asArray();
    if (sa.size() < 1 || sa.size() > 4) return false;
    std::vector<SeatConfig> seats;
    seats.reserve(sa.size());
    for (size_t i = 0; i < sa.size(); ++i) {
        const json::Value& s = sa[i];
        if (s.type != json::Value::Type::Object) return false;
        SeatConfig sc;
        sc.human = s.get("human").asBool(false);
        sc.level = s.get("level").asInt(0) == 1 ? AiLevel::MonteCarlo : AiLevel::Default;
        seats.push_back(sc);
    }
    int stake = intField(v.get("stake"), 0);
    int hostSeat = intField(v.get("hostSeat"), -1);
    if (stake < kStakeMin || stake > kStakeMax) return false;
    if (hostSeat < 0 || hostSeat >= static_cast<int>(seats.size())) return false;

    std::vector<int> seatCoins;
    for (const json::Value& c : v.get("seatCoins").asArray()) {
        if (c.type != json::Value::Type::Number) return false;
        seatCoins.push_back(c.asInt(0));
    }
    if (static_cast<int>(seatCoins.size()) > static_cast<int>(seats.size())) return false;

    std::vector<uint64_t> policySeeds;
    for (const json::Value& s : v.get("policySeeds").asArray()) {
        uint64_t seed = 0;
        if (!uint64FromJson(s, seed)) return false;
        policySeeds.push_back(seed);
    }
    std::vector<std::string> policyRng;
    for (const json::Value& t : v.get("policyRng").asArray())
        policyRng.push_back(t.asString());
    if (policySeeds.size() != seats.size() || policyRng.size() != seats.size()) return false;

    // The session is validated on a scratch object first: a corrupt save
    // must never partially restore the room.
    GameSession session;
    if (!session.deserialize(v.get("session"))) return false;

    // commit
    if (handlers_.size() != seats.size()) {
        handlers_.assign(seats.size(), Handler());
        queues_.assign(seats.size(), EventQueue());
    }
    seats_ = seats;
    hostSeat_ = hostSeat;
    stake_ = std::min(kStakeMax, std::max(kStakeMin, stake));
    seatCoins_ = seatCoins;
    policySeeds_ = policySeeds;
    policies_.clear();
    for (size_t i = 0; i < seats.size(); ++i) {
        std::unique_ptr<AiPolicy> pol = makeAi(seats[i].level, policySeeds[i], aiPlayouts_);
        pol->restoreState({policyRng[static_cast<size_t>(i)]});
        policies_.push_back(std::move(pol));
    }
    session_ = session;
    started_ = started;
    roundEnded_ = roundEnded;
    matchEnded_ = matchEnded;
    return true;
}

}  // namespace dash
