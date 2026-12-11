# AI rules (DashPatti computer players)

How the computer seats in DashPatti think. This describes the code as it is
today (`DashPatti/core/ai.cpp`, `core/ai.hpp`), not an aspiration: where the
implementation diverges from the obvious design, that is called out
explicitly. The tutorial's §7 is a shorter summary; if the two disagree,
`core/` wins.

## Interface and selection

One interface, two policies (`core/ai.hpp`):

```cpp
enum class AiLevel { Default, MonteCarlo };

struct AiAction {                 // exactly three kinds of move
    Type type;                    // Draw | Discard | Declare
    bool fromDiscard;             // Draw: take the top discard, not the stock
    int  cardIndex;               // Discard: index into the hand
    MeldPlan plan;                // Declare: the winning partition
};

class AiPolicy {
    virtual AiAction chooseAction(const GameSession& view, int seat) = 0;
    virtual int hintDiscard(const GameSession& view, int seat) const;  // see "Hint"
};
std::unique_ptr<AiPolicy> makeAi(AiLevel lvl, uint64_t seed, int playouts = kMcPlayouts);
```

- **Settings:** `settings.aiLevel` (Settings screen, 0 = Default,
  1 = Monte-Carlo) is applied to *every* computer seat in both local and
  hosted matches. Hosted/joinable rooms still carry a per-seat level in
  `SeatConfig` (the room, tests and simulator can mix levels per seat).
- **Seeds:** each seat's policy gets its own `std::mt19937_64`, seeded
  `matchSeed * 31 + seat * 977 + 7` (room `startMatch`, same formula in the
  simulator). The RNG stream is part of snapshot save/restore
  (`snapshotState`/`restoreState` via `rngToText`), so a resumed match
  continues each policy's stream exactly.
- **Playouts:** Monte-Carlo uses `kMcPlayouts = 400` per candidate
  evaluation by default; the client scales it with the game-speed setting
  (`max(30, 400 * speed)`, speed 0.5–2.0) and clamps it to at least 4 in
  the policy constructor.

## Decisions both policies share

Both policies follow the same skeleton in `chooseAction`:

1. **11 cards (just drew):** if `findValidDeclaration` finds a legal
   declaration, **declare immediately** with the first plan it finds.
   There is no "wait for a better plan" logic in either policy.
2. **11 cards, no declaration:** discard (policy-specific choice below).
3. **10 cards:** draw — from the stock or by picking up the top discard
   (policy-specific choice below).

A legal declaration (the validator both policies call) partitions the
11 cards into a 4-card group + two 3-card groups + 1 faltu, where each
group is a same-suit run or an n-of-a-kind (maal rank cards wild in any
group), **and at least one group is a pure run** — a natural same-suit run
with no maal wilding in it. See `core/melds.cpp` (`validateDeclaration`).

## Hand scoring (shared heuristic core)

Everything below is built on one hand evaluator, `scoreHand`
(core/ai.cpp), also exposed as `handValue` and used by the UI hint:

| Component | Meaning |
|---|---|
| `pureCovered` | Max cards groupable into runs/sets of 3–4 **subject to at least one group being a pure run** (`bestCoverageWithPureRun`) — i.e. progress toward a legal declaration. |
| `covered` | Max cards groupable into runs/sets of 3–4, no pure-run requirement (`bestCoverage`). |
| `runPotential` | Count of cards that belong to at least one same-suit adjacent-rank pair (A counts as adjacent to K; A–2 does not count here — `ranksAdjacent`). |

Coverage is computed exactly (bitmask solver over the hand's legal
3-/4-card groups, `bestCoverageImpl` in `core/melds.cpp`), with maal
wilding allowed in groups except for the pure-run requirement.

The components are combined lexicographically, declaration progress first:

```
score = pureCovered * 10000 + covered * 100 + runPotential * 10
```

One pure-covered card outweighs 100 covered cards, which outweigh
10 run-potential cards.

## Default policy (heuristic, deterministic)

- **Declare:** as above, immediately when the validator finds a plan.
- **Discard:** try every legal discard (the card just picked up from the
  discard pile this turn is excluded — it may not be thrown straight
  back) and keep the one whose remaining 10-card hand scores highest:
  `scoreHand(rest) * 1000 - rank(discarded)`. The `- rank` term is the
  tie-break: between equally scoring discards, throw the lower-ranked
  card; remaining ties keep the earliest index. Fallback is index 0.
- **Draw:** take the top discard only if it *clearly* helps:
  `scoreHand(hand + top) - scoreHand(hand) >= 20` (e.g. completing any
  meld coverage, or creating two new adjacent-pair connections).
  Otherwise draw from the stock.
- **Randomness:** none in its decisions. The policy owns an RNG for
  snapshot symmetry, but neither draw nor discard consumes it — the same
  position always produces the same move.

## Monte-Carlo policy

Declare rule is identical (immediate, no simulation). The draw and
discard choices are evaluated by simulation:

- **Determinization (privacy-preserving):** for each playout the session
  is cloned and `shuffleHiddenCards(seat, rng())` resamples everything
  the seat cannot see — the pool of cards that are neither in its own
  hand, nor in the discard pile, nor the face-up maal card (i.e. stock +
  opponents' hands) is shuffled and dealt back preserving each hand's
  size and the stock size. The policy never reads actual opponent cards
  or stock order; public counts are respected exactly.
- **Draw choice (10 cards):** for each source (stock / discard top), run
  `playouts` simulations: determinize, draw from that source, discard
  with the *Default heuristic*, then play the round out (below). Pick
  the source with the higher round-win rate for the deciding seat.
- **Playout continuation:** random-but-legal play to round end (loop
  capped at 600 iterations): draw from the discard pile with probability
  25% when it is non-empty (else stock); if the drawn hand can declare,
  do so with probability 75%; otherwise discard a random legal card.
  The playout scores 1 iff the deciding seat wins the round.
- **Discard choice (11 cards):** candidates are the **top 6 discards by
  the Default heuristic score** (excluding the just-picked card), each
  scored by simulated win rate after discarding it; the best rate wins
  (strict `>`, so earlier candidates win ties).

### Known discrepancy in the Monte-Carlo discard choice

`winRateAfterDiscard` (core/ai.cpp) begins each playout with
`sim.draw(seat, DrawSource::Stock)` on a clone of the *current* view —
but at discard time the hand already holds 11 cards, and
`GameSession::draw` requires exactly 10, so every simulated draw fails,
every playout is skipped, and every candidate's win rate is 0.0. The
strict-`>` scan therefore keeps the first candidate: **as shipped, the
Monte-Carlo discard degenerates to the top heuristic candidate**, the
same argmax the Default policy uses (modulo the Default's `- rank`
tie-break). The Monte-Carlo *draw* choice is genuinely simulated; only
the discard choice is not.

The obvious fix — drop the spurious draw and discard the candidate
directly in the clone (the clone is already in the post-draw state,
with `pickupCardId` intact) — changes AI strength, so per repo
convention it should land with paired-match simulator data before/after
(see "Measuring AI changes"), not on intuition. It is deliberately not
applied yet.

## Hint button

The in-game Hint (`hint` command, game_room.cpp) is answered by the
asking seat's own policy via `hintDiscard`, which for **both** policies
is the shared Default heuristic (`chooseDiscardIndex` on the hand,
excluding the just-picked card) — Monte-Carlo does not simulate for
hints. Guards: only the current turn seat, only with 11 cards, only
while the round/match is live; the reply event goes **only** to the
asking seat. Hinting must never perturb play afterwards: the contract
forbids consuming the policy RNG (the base implementation does not).

## Fairness invariants

- Policies are handed the full `GameSession` in-process, but both
  implementations only read their own seat's hand, the maal rank, the
  discard pile (top card / count), and the pickup restriction.
  Monte-Carlo additionally resamples hidden cards from the public-count
  pool, so its decisions cannot depend on the true hidden assignment.
- The room routes each seat's private events only to that seat; AI
  seats acting through the room change nothing about this.

## Measuring AI changes

Any change to either policy needs data, not intuition (see also
AGENTS.md): paired matches with the candidate level on some seats and
the incumbent on the rest over identical deals replayed with seating
swapped, win rate with a 95% interval. At 35–50% win rates, 10,000
matches give a standard error of ~0.5 points, so a 1-point gain needs
tens of thousands of games. `./build/dashpatti_sim [matches] [seed]`
runs AI-vs-AI invariant checks (currently Default-only in `sim_main`;
the Simulator class itself takes a level and playout count). There are
no dedicated AI-policy unit tests today — policy behavior is exercised
indirectly through room tests and the simulator.

## Limitations worth knowing

- Both policies declare at the first legal opportunity; neither
  considers waiting (e.g. improving the faltu or avoiding declaring
  into a known stronger opponent).
- The Default draw rule's `>= 20` gain threshold is a single magic
  number tuned to the score weights, not to outcomes.
- Monte-Carlo playouts after the evaluated move are random-legal, not
  heuristic — win rates estimate outcomes against random continuation
  play, which biases choices compared to play against the real Default
  heuristic.
- Monte-Carlo discard selection is currently degenerate (see above)
  until the `winRateAfterDiscard` fix lands with measurements.
