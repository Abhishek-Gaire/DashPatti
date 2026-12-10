#include "stats_store.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "json_lite.hpp"

namespace dash {

StatsStore::StatsStore(std::string path) : path_(std::move(path)) {}

bool StatsStore::load(Stats& out) const {
    std::ifstream in(path_);
    if (!in) return false;
    std::stringstream buf;
    buf << in.rdbuf();
    json::Value root = json::parse(buf.str());
    if (root.type != json::Value::Type::Object) return false;
    Stats s;
    s.matches = root.get("matches").asInt(0);
    s.rounds = root.get("rounds").asInt(0);
    s.wins = root.get("wins").asInt(0);
    s.coins = root.get("coins").asInt(0);
    s.coinsWon = root.get("coins_won").asInt(0);
    s.coinsLost = root.get("coins_lost").asInt(0);
    s.matchWins = root.get("match_wins").asInt(0);
    s.bestWins = root.get("best_wins").asInt(0);
    for (const json::Value& e : root.get("history").asArray()) {
        MatchRecord r;
        r.result = e.get("result").asString();
        r.stake = e.get("stake").asInt(0);
        r.roundWins = e.get("roundWins").asInt(0);
        r.coins = e.get("coins").asInt(0);
        r.seats = e.get("seats").asInt(0);
        r.coinsDelta = e.get("coins_delta").asInt(0);
        for (const json::Value& v : e.get("tally").asArray()) r.tally.push_back(v.asInt(0));
        s.history.push_back(r);
    }
    // Legacy files have no lifetime counters: derive them from the history
    // that is still on disk (a floor, not the true lifetime total).
    if (s.matchWins == 0 || s.bestWins == 0) {
        for (const MatchRecord& r : s.history) {
            if (r.result == "win") ++s.matchWins;
            s.bestWins = std::max(s.bestWins, r.roundWins);
        }
    }
    out = s;
    return true;
}

bool StatsStore::save(const Stats& stats) const {
    json::Object o;
    o["matches"] = json::Value::makeNumber(stats.matches);
    o["rounds"] = json::Value::makeNumber(stats.rounds);
    o["wins"] = json::Value::makeNumber(stats.wins);
    o["coins"] = json::Value::makeNumber(stats.coins);
    o["coins_won"] = json::Value::makeNumber(stats.coinsWon);
    o["coins_lost"] = json::Value::makeNumber(stats.coinsLost);
    o["match_wins"] = json::Value::makeNumber(stats.matchWins);
    o["best_wins"] = json::Value::makeNumber(stats.bestWins);
    json::Array hist;
    for (const MatchRecord& r : stats.history) {
        json::Object e;
        e["result"] = json::Value::makeString(r.result);
        e["stake"] = json::Value::makeNumber(r.stake);
        e["roundWins"] = json::Value::makeNumber(r.roundWins);
        e["coins"] = json::Value::makeNumber(r.coins);
        e["seats"] = json::Value::makeNumber(r.seats);
        e["coins_delta"] = json::Value::makeNumber(r.coinsDelta);
        json::Array tally;
        for (int v : r.tally) tally.push_back(json::Value::makeNumber(v));
        e["tally"] = json::Value::makeArray(tally);
        hist.push_back(json::Value::makeObject(e));
    }
    o["history"] = json::Value::makeArray(hist);
    std::ofstream out(path_);
    if (!out) return false;
    out << json::dump(json::Value::makeObject(o));
    return true;
}

bool StatsStore::reset() {
    Stats empty;
    return save(empty);
}

}  // namespace dash
