#pragma once
#include <string>
#include <vector>

namespace dash {

struct MatchRecord {
    std::string result;  // "win" | "lose" | "no-winner"
    int stake = 0;
    int roundWins = 0;
    int coins = 0;  // human wallet after the match
    int seats = 0;  // players at the table (0 on legacy records)
    std::vector<int> tally;  // round wins per seat, in seat order
    int coinsDelta = 0;  // wallet change over this match (+won / -paid)
};

// Lifetime stats plus the human coin wallet, stored in stats.json.
struct Stats {
    int matches = 0;
    int rounds = 0;
    int wins = 0;
    int coins = 0;  // the human wallet
    int coinsWon = 0;   // lifetime gross coins collected
    int coinsLost = 0;  // lifetime gross coins paid out
    int matchWins = 0;  // lifetime matches won
    int bestWins = 0;   // best single-match round-win tally (0..4)
    std::vector<MatchRecord> history;  // last 20 matches
};

class StatsStore {
public:
    explicit StatsStore(std::string path = "stats.json");

    bool load(Stats& out) const;
    bool save(const Stats& stats) const;
    bool reset();
    const std::string& path() const { return path_; }

private:
    std::string path_;
};

}  // namespace dash
