# AI rules (DashPatti computer players)

How the computer seats in DashPatti think. This describes the code as it is
today (`DashPatti/core/ai.cpp`, `core/ai.hpp`), not an aspiration: where the
implementation diverges from the obvious design, that is called out
explicitly. The tutorial's §7 is a shorter summary; if the two disagree,
`core/` wins.

**Authority, in order:** `core/ai.cpp` (with `core/melds.cpp` /
`core/game_core.cpp`) wins, then this doc, then the tutorial.

Terms (maal, faltu, pure run, …) follow the tutorial's
[Vocabulary](../DashPatti_10Patti_Cpp_Tutorial.md#vocabulary) table.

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
    virtual AiAction chooseAction(const AiView& view) = 0;
    virtual int hintDiscard(const AiView& view) const;  // see "Hint"
};
std::unique_ptr<AiPolicy> makeAi(AiLevel lvl, uint64_t seed, int playouts = kMcPlayouts);
```

`AiView` is the restricted read-only view (roadmap item #11): it carries
only the data the policies legitimately use — the deciding seat, its own
hand, the maal rank, the discard pile count and top card, the pickup
restriction (`pickupCardId`) and the seat count. A view is built from a
session with the `AiView(const GameSession&, int seat)` constructor.
The full `GameSession` is reachable only through the view's
non-owning `session` pointer, which the Monte-Carlo policy dereferences
solely to clone sessions for playout simulations.

- **Settings:** `settings.aiLevel` (Settings screen, 0 = Default,
  1 = Monte-Carlo) is applied to *every* computer seat, in local matches
  and in matches hosted by a client device. Hosting runs the in-process
  `GameRoom` on that device (TCP listener + LAN discovery, or Bluetooth
  on Android) — there is no standalone server binary, web client, or
  internet play.
  The room still carries a per-seat level in `SeatConfig`, so tests and
  the simulator can mix levels per seat regardless of transport.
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
| `runPotential` | Count of cards that belong to at least one same-suit adjacent-rank pair. Ace counts at **both** ends, matching the meld rules (ace fits run value 1 or 14 in `melds.cpp`): A–2 via the ordinary rank difference, A–K via the special case in `ranksAdjacent`. Only wrap-around (Q-K-A-2) is not adjacency. |

Coverage is computed exactly (bitmask solver over the hand's legal
3-/4-card groups, `bestCoverageImpl` in `core/melds.cpp`), with maal
wilding allowed in groups except for the pure-run requirement.

There is **no explicit held-maal bonus term**: a maal card's value enters
only through coverage (it wilds in groups, so discarding it usually
lowers `covered`/`pureCovered` and is avoided implicitly).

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

### Measured strength: Default vs Monte-Carlo

The discard simulation originally began each playout with
`sim.draw(seat, DrawSource::Stock)` on a clone of the *current* view —
but at discard time the hand already holds 11 cards and
`GameSession::draw` requires exactly 10, so every playout was skipped,
every candidate scored 0.0, and the discard choice silently degenerated
to the top heuristic candidate. The spurious draw has been removed
(the clone is already in the post-draw state, `pickupCardId` intact,
and the candidate is discarded directly).

Paired measurement around that fix (4-player tables, 400 matches per
orientation, seed 42, **20 playouts**, specs `DMDM` + `MDMD` pooled;
"degenerate" = the pre-fix discard behavior, "fixed" = simulated
discards):

| Variant | MC match-win share | MC round-win share |
|---|---|---|
| Degenerate discard (baseline) | 39.8% (335/841 awarded, ±3.3pt) | 44.2% (1413/3200) |
| Fixed discard | 32.0% (268/837 awarded, ±3.2pt) | 38.6% (1235/3200) |

Both Monte-Carlo variants **trail Default** at 20 playouts, and the
fixed discard trails the degenerate one: picking among six close
heuristic candidates by win rates estimated from ~20 random-legal
playouts mostly chases sampling noise (and the random continuation is
a poor model of heuristic opponents). The fix is kept because the
degenerate loop was dead code misrepresenting the design, but on
strength alone the pre-fix behavior measured better at this playout
count. The client's default is 400 playouts, which is unmeasured
here (roughly 20× the runtime above); whether simulated selection
helps or hurts there is an open question for a longer measurement or
a heuristic-playout redesign — not something to settle by intuition.

## Edge cases

- **Stock reshuffle inside Monte-Carlo:** determinization recomputes the
  unseen pool from the cloned view at decision time — every card not in
  the seat's hand, the discard pile, or the face-up maal card. When the
  real stock is reshuffled (discards + face-up card become the new
  stock, no new maal), those cards leave the discard pile and therefore
  re-enter the unseen pool automatically; nothing stale is treated as
  known. Inside a playout, a reshuffle likewise only moves the clone's
  own (public) discards and face-up card into its stock, exactly as the
  real session would.
- **Playout cap:** if a playout exceeds 600 iterations without a winner
  it stops and scores as a loss for the deciding seat (the return value
  is simply `roundWinner() == seat`). Truncated playouts therefore bias
  win rates slightly pessimistically; the cap is a safety bound, not an
  expected path.

## Tuning knobs

All of the AI's constants, in one place (`core/ai.cpp` unless noted):

| Knob | Value | Effect |
|---|---|---|
| Score weights | pure ×10000, covered ×100, potential ×10 | Lexicographic hand ranking in `scoreHand` |
| Discard tie-break | `scoreHand(rest) * 1000 - rank` | Prefer discarding the lower rank on ties (Default + candidates) |
| Default pickup threshold | gain ≥ 20 | Minimum `scoreHand` gain to take the top discard instead of stock |
| Deciding-seat playouts | 400 (`kMcPlayouts`, `core/rules.hpp`) | Simulations per candidate; client scales to `max(30, 400 × speed)` |
| Discard candidates (MC) | top 6 by heuristic score | Which discards get simulated, each with `playouts` continuations |
| Playout pickup chance | 25% | Odds a playout draws from the discard pile when non-empty |
| Playout declare chance | 75% | Odds a playout declares when a declaration is available |
| Playout iteration cap | 600 | Safety bound; hitting it scores as a loss (above) |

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

- Policies are handed an `AiView` (roadmap item #11): the "own hand +
  public events only" rule is now **structural**. The view carries only
  the deciding seat, its own hand, the maal rank, the discard pile
  (top card / count), the pickup restriction, and the seat count for
  bounds checks. Both implementations only read those. Monte-Carlo
  additionally resamples hidden cards from the public-count pool, so
  its decisions cannot depend on the true hidden assignment; it reaches
  the full session only through the view's non-owning `session`
  pointer, to clone sessions for playout simulations.
- The room routes each seat's private events only to that seat; AI
  seats acting through the room change nothing about this.

## Measuring AI changes

Any change to either policy needs data, not intuition (see also
AGENTS.md): paired matches with the candidate level on some seats and
the incumbent on the rest over identical deals replayed with seating
swapped, win rate with a 95% interval. At 35–50% win rates, 10,000
matches give a standard error of ~0.5 points, so a 1-point gain needs
tens of thousands of games. `./build/dashpatti_sim [matches] [seed]
[levels] [playouts]` runs AI-vs-AI matches with invariant checks
(progress to stderr every ~5% of matches per table size — Monte-Carlo
runs at the client's 400 playouts are slow, so paired MC measurements
need patience or reduced playouts, with the caveat that fewer playouts
measure a weaker MC);
`levels` takes one char per seat (`D`/`M`, e.g. `DMDM`), so paired runs
are two invocations with complementary specs and the same seed (`DMDM`
then `MDMD`) — compare the per-seat match-win totals. Dedicated policy
tests live in `tests/test_ai.cpp` (part of the room test suite):
golden `scoreHand` values for the tutorial's worked hands, ace
adjacency at both ends, the pickup-card discard exclusion, Default
determinism and hint side-effect freedom, and seeded Monte-Carlo
determinism.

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
- At measured playout counts (20) Monte-Carlo trails Default on both
  its simulated choices (see "Measured strength" above); the client's
  400-playout configuration is unmeasured.
- **No opponent modeling:** neither policy reads opponents' past
  pickups or discards, discard history beyond the pile top, or declared
  (shown) melds. Monte-Carlo playouts model opponents as random-legal
  play, not as the Default heuristic or any learned tendency.
- **No match context:** round wins so far, dealer, stakes/wallets and
  points are never read — every round is played identically given the
  same hand, maal rank and pile state. There is no endgame or
  score-aware risk adjustment.

## License

GPL-3.0, see the repository root [`LICENSE`](../../../LICENSE) (same
license as 10Mahra).
