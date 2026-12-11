#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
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
    unsigned threads = std::thread::hardware_concurrency();
    if (threads == 0) threads = 4;
    if (argc > 1) matches = std::atoi(argv[1]);
    if (argc > 2) seed = std::strtoull(argv[2], nullptr, 10);
    if (argc > 3) spec = argv[3];
    if (argc > 4) playouts = std::atoi(argv[4]);
    if (argc > 5) threads = static_cast<unsigned>(std::max(1, std::atoi(argv[5])));
    if (!validSpec(spec)) {
        std::fprintf(stderr,
                     "usage: dashpatti_sim [matches] [seed] [levels] [playouts] [threads]\n"
                     "  levels: one char per seat, D=Default M=Monte-Carlo "
                     "(e.g. DMDM; seat 0 first, padded with D for smaller tables)\n"
                     "  playouts: Monte-Carlo playouts per decision (default 60)\n"
                     "  threads: match-level workers (default: hardware concurrency)\n"
                     "Paired measurement: run complementary specs with the same seed,\n"
                     "e.g. DMDM and MDMD, and compare the seats' match-win totals.\n");
        return 1;
    }

    printf("dashpatti_sim: %d matches per table size, seed %llu, levels \"%s\", playouts %d\n",
           matches, static_cast<unsigned long long>(seed), spec, playouts);
    std::fflush(stdout);
    for (int seats : {2, 3, 4}) {
        std::vector<AiLevel> levels;
        for (int i = 0; i < seats; ++i)
            levels.push_back(levelFor(spec, static_cast<size_t>(i)));
        std::vector<int> matchWins(static_cast<size_t>(seats), 0);
        std::vector<int> roundWins(static_cast<size_t>(seats), 0);
        int noWinner = 0;
        // Matches are independent (each seeded by its index), so they run
        // on a small thread pool; aggregation order does not affect totals.
        // Progress on stderr (~20 steps per table size) so long runs are
        // visibly alive; stdout stays machine-readable.
        const int step = matches > 20 ? matches / 20 : 1;
        std::atomic<int> nextMatch{0};
        std::atomic<int> done{0};
        std::mutex aggMutex, ioMutex;
        auto worker = [&]() {
            for (;;) {
                const int m = nextMatch.fetch_add(1);
                if (m >= matches) break;
                Simulator sim(seed + static_cast<uint64_t>(m) * 7919ull, seats, levels,
                              playouts);
                MatchResult r = sim.runMatch();
                {
                    std::lock_guard<std::mutex> lock(aggMutex);
                    if (r.matchWinners.empty()) {
                        ++noWinner;
                    } else {
                        for (int w : r.matchWinners) matchWins[static_cast<size_t>(w)]++;
                    }
                    for (int i = 0; i < seats; ++i)
                        roundWins[static_cast<size_t>(i)] +=
                            r.roundWins[static_cast<size_t>(i)];
                }
                const int d = done.fetch_add(1) + 1;
                if (d % step == 0 || d == matches) {
                    std::lock_guard<std::mutex> lock(ioMutex);
                    std::fprintf(stderr, "\r  seats=%d  %d/%d matches", seats, d, matches);
                    std::fflush(stderr);
                }
            }
        };
        {
            std::vector<std::thread> pool;
            const unsigned nworkers =
                std::min(threads, static_cast<unsigned>(std::max(1, matches)));
            for (unsigned t = 0; t < nworkers; ++t) pool.emplace_back(worker);
            for (auto& th : pool) th.join();
        }
        printf("  seats=%d  match wins:", seats);
        for (int i = 0; i < seats; ++i)
            printf(" s%d=%d (%.1f%%)", i, matchWins[static_cast<size_t>(i)],
                   matches ? 100.0 * matchWins[static_cast<size_t>(i)] / matches : 0.0);
        printf("  no-winner=%d  round wins:", noWinner);
        for (int i = 0; i < seats; ++i) printf(" s%d=%d", i, roundWins[static_cast<size_t>(i)]);
        printf("\n");
        std::fflush(stdout);
        std::fprintf(stderr, "\n");
    }
    printf("all invariants held\n");
    return 0;
}
