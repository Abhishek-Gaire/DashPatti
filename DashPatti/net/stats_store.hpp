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
    std::vector<int> roundWinners;  // winning seat per round, in round order
                                    // (empty on legacy records / mid-match joins)
};

// Coins granted once per calendar day when the game is opened (daily
// check-in). A fresh install starts with an empty wallet, so the first
// launch also receives this bonus.
inline constexpr int kDailyBonusCoins = 500;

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
    std::string lastDailyClaim;  // local date (YYYY-MM-DD) of the last daily
                                 // bonus; empty = never claimed
    std::vector<MatchRecord> history;  // last 20 matches
};

// Today's local calendar date as "YYYY-MM-DD" (empty if the clock fails).
std::string todayLocalDate();

// Grants the daily check-in bonus when `today` (YYYY-MM-DD) is later than
// the last claim date: adds kDailyBonusCoins to the wallet, records the
// date and returns true. Same-day (or earlier, e.g. clock set back) and
// empty dates grant nothing. The caller persists via StatsStore::save.
bool claimDailyBonus(Stats& stats, const std::string& today);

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
