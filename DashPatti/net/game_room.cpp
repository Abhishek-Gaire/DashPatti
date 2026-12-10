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
    deliver();
}

void GameRoom::handle(const Command& cmd) {
    if (verbose_) printf("CMD %s\n", cmd.type.c_str());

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
        if (!session_.draw(cmd.seat, cmd.fromDiscard ? DrawSource::Stock : DrawSource::Stock)) {
            Event ev;
            ev.type = "error";
            ev.text = session_.lastError();
            emit(ev, cmd.seat);
            return;
        }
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
    if (isHuman(seat)) return;  // human seats are driven by their commands
    if (seat < 0 || seat >= static_cast<int>(policies_.size())) return;
    AiAction action = policies_[static_cast<size_t>(seat)]->chooseAction(session_, seat);
    applyAiAction(action, seat);
}

void GameRoom::update(float dt) {
    if (!started_ || roundEnded_ || matchEnded_) return;
    aiDelay_ -= dt;
    if (aiDelay_ > 0.0f) return;
    runAiIfNeeded();
    deliver();
    if (roundEnded_ || matchEnded_) return;  // the AI just ended the round
    aiDelay_ = 0.45f / std::max(0.2f, speed_);
    Event ts;
    ts.type = "turn_start";
    ts.number = session_.currentSeat();
    emitAll(ts);
}

}  // namespace dash
