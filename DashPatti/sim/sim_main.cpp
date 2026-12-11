#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/ai.hpp"
#include "simulator.hpp"

using namespace dash;

namespace {

// Per-seat level spec: one char per seat (seat 0 first), 'D' = Default,
// 'M' = Monte-Carlo. Missing seats (tables smaller than the spec, or a
// shorter spec) fall back as documented in the usage line.
AiLevel levelFor(const char* spec, size_t seat) {
    if (!spec || spec[seat] == '\0') return AiLevel::Default;
    return (spec[seat] == 'M' || spec[seat] == 'm') ? AiLevel::MonteCarlo : AiLevel::Default;
}

bool validSpec(const char* spec) {
    for (const char* p = spec; *p; ++p) {
        if (*p != 'D' && *p != 'd' && *p != 'M' && *p != 'm') return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    int matches = 100;
    uint64_t seed = 20240101ull;
    const char* spec = "";
    int playouts = 60;
    if (argc > 1) matches = std::atoi(argv[1]);
    if (argc > 2) seed = std::strtoull(argv[2], nullptr, 10);
    if (argc > 3) spec = argv[3];
    if (argc > 4) playouts = std::atoi(argv[4]);
    if (!validSpec(spec)) {
        std::fprintf(stderr,
                     "usage: dashpatti_sim [matches] [seed] [levels] [playouts]\n"
                     "  levels: one char per seat, D=Default M=Monte-Carlo "
                     "(e.g. DMDM; seat 0 first, padded with D for smaller tables)\n"
                     "  playouts: Monte-Carlo playouts per decision (default 60)\n"
                     "Paired measurement: run complementary specs with the same seed,\n"
                     "e.g. DMDM and MDMD, and compare the seats' match-win totals.\n");
        return 1;
    }

    printf("dashpatti_sim: %d matches per table size, seed %llu, levels \"%s\", playouts %d\n",
           matches, static_cast<unsigned long long>(seed), spec, playouts);
    for (int seats : {2, 3, 4}) {
        std::vector<AiLevel> levels;
        for (int i = 0; i < seats; ++i)
            levels.push_back(levelFor(spec, static_cast<size_t>(i)));
        std::vector<int> matchWins(static_cast<size_t>(seats), 0);
        std::vector<int> roundWins(static_cast<size_t>(seats), 0);
        int noWinner = 0;
        for (int m = 0; m < matches; ++m) {
            Simulator sim(seed + static_cast<uint64_t>(m) * 7919ull, seats, levels, playouts);
            MatchResult r = sim.runMatch();
            if (r.matchWinners.empty()) {
                ++noWinner;
            } else {
                for (int w : r.matchWinners) matchWins[static_cast<size_t>(w)]++;
            }
            for (int i = 0; i < seats; ++i)
                roundWins[static_cast<size_t>(i)] += r.roundWins[static_cast<size_t>(i)];
        }
        printf("  seats=%d  match wins:", seats);
        for (int i = 0; i < seats; ++i)
            printf(" s%d=%d (%.1f%%)", i, matchWins[static_cast<size_t>(i)],
                   matches ? 100.0 * matchWins[static_cast<size_t>(i)] / matches : 0.0);
        printf("  no-winner=%d  round wins:", noWinner);
        for (int i = 0; i < seats; ++i) printf(" s%d=%d", i, roundWins[static_cast<size_t>(i)]);
        printf("\n");
    }
    printf("all invariants held\n");
    return 0;
}
