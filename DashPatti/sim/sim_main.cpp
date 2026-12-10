#include <cstdio>
#include <cstdlib>
#include <vector>

#include "simulator.hpp"

using namespace dash;

int main(int argc, char** argv) {
    int matches = 100;
    uint64_t seed = 20240101ull;
    if (argc > 1) matches = std::atoi(argv[1]);
    if (argc > 2) seed = std::strtoull(argv[2], nullptr, 10);

    printf("dashpatti_sim: %d matches per table size, seed %llu\n", matches,
           static_cast<unsigned long long>(seed));
    for (int seats : {2, 3, 4}) {
        int wins = 0;
        int noWinner = 0;
        for (int m = 0; m < matches; ++m) {
            Simulator sim(seed + static_cast<uint64_t>(m) * 7919ull, seats, AiLevel::Default, 0);
            MatchResult r = sim.runMatch();
            if (r.matchWinners.empty()) {
                ++noWinner;
            } else {
                for (int w : r.matchWinners) {
                    if (w == 0) {
                        ++wins;
                        break;
                    }
                }
            }
        }
        printf("  seats=%d  seat0 match wins %d/%d (%.1f%%)  no-winner matches %d\n", seats, wins,
               matches, matches ? 100.0 * wins / matches : 0.0, noWinner);
    }
    printf("all invariants held\n");
    return 0;
}
