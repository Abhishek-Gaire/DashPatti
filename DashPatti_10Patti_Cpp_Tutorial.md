# 🎴 DashPatti / 10 Patti (दस पत्ती) — Complete Rules & C++17/raylib Tutorial

This is the **single** consolidated tutorial for **DashPatti (10 Patti)**, a
Nepali card game implemented in **C++17** with a native **raylib** client.
It is a rummy-family "show" game: no trick-taking, no trump bidding, no
teams — every player builds melds from their own 10 cards and races to
declare a valid hand.

> **Source of truth:** when this document and the code disagree, the code in
> `DashPatti/core/` wins. Update this tutorial when you change rules.
>
> **Status:** the rules below are the owner's final answers. A handful of
> edge cases that the rules do not settle are listed in
> [§10 Open items](#10-open-items-to-confirm) — each is implemented with the
> stated working assumption, never silently.

---

## Table of contents

1. [What this game is](#1-what-this-game-is)
2. [Rules (final)](#2-rules-final)
3. [Architecture & file map](#3-architecture--file-map)
4. [Events & commands (in-process protocol)](#4-events--commands-in-process-protocol)
5. [Core: game state, deal, meld detection, declaration](#5-core-game-state-deal-meld-detection-declaration)
6. [The raylib client (px renderer)](#6-the-raylib-client-px-renderer)
7. [AI: Default and Monte-Carlo](#7-ai-default-and-monte-carlo)
8. [Build & test](#8-build--test)
9. [Customization points](#9-customization-points)
10. [Open items to confirm](#10-open-items-to-confirm)
11. [Pitfalls](#11-pitfalls)
12. [Working in this repository (conventions)](#12-working-in-this-repository-conventions)

---

## 1. What this game is

**DashPatti** — **दस पत्ती** (*dash patti*, "ten cards") — is a Nepali
rummy-style card game for **2–4 players** (4 is the standard table) played
with a standard **52-card deck** (no printed jokers). Each player is dealt
**10 cards** in a single-stage deal. One extra card is turned face up to
define the **maal** (जोकर / joker rank) for the round.

Players take turns **drawing** one card and **discarding** one card. A player
wins the round by **declaring** from an 11-card hand: arranging
**4 + 3 + 3 = 10 cards** into valid melds and throwing the 11th card (the
**faltu**, फाल्तु) away as the finishing discard.

A **match** is a fixed sequence of **exactly 4 rounds**, and **all four are
always played** — reaching 2 round-wins does **not** stop the match. At the
end, **every player who won at least 2 rounds** collects **coins** from every
player who won zero rounds. There are **no points losses** — a round win
simply adds a fixed number of points to the winner.

- **UI language:** English and नेपाली, selectable in Settings, both shipped.
- **Client:** native raylib only. There is no web client and no server binary;
  the design mockups in `ui/reference.html` are a visual reference for the
  scenes, never compiled or served.

### Vocabulary

| Term | Meaning |
|---|---|
| पत्ती / patti | A card |
| दस पत्ती / DashPatti | "Ten cards" — every player holds 10 |
| माल / maal | The joker rank: all cards of the rank one above the face-up card; wild in any group, but the win needs one suit run with no maal wilding in it |
| फाल्तु / faltu | The leftover 11th card, thrown as the finishing discard when declaring |
| रन / run | Consecutive ranks; a *suit run* is a run in one suit (all ♥, all ♦, all ♠ or all ♣) |
| खेल / round | One deal → play → one declaration; a match has exactly 4, all played |
| म्याच / match | 4 rounds total; players with 2+ round-wins collect the coins |
| सिक्का / coins | The currency staked per match |
| डिलर / dealer | Deals the cards; the previous round's winner deals next |

---

## 2. Rules (final)

### 2.1 Seats and players

- Seats are numbered `0..N−1`, clockwise. Seat 0 is **South** (the human),
  then West (1), North (2), East (3).
- Table sizes: **4 players** = seats 0–3 (South/West/North/East);
  **3 players** = seats 0–2 (South/West/North); **2 players** = seats 0 and 2
  (South vs North, sitting opposite).
- **No teams.** Every player plays for themselves.
- The human is always seat 0; every other seat is filled by AI.
- Turn order runs clockwise (0 → 1 → 2 → 3), wrapping to the table size.

### 2.2 The deal and the maal card

- Standard 52-card deck, shuffled with a seedable RNG (tests and the
  simulator require reproducibility).
- **One stage:** each player is dealt exactly **10 cards**, one at a time in
  clockwise order, starting left of the dealer.
- The next card is turned **face up** beside the stock. Its rank defines the
  round's **maal/joker**: **every card of the rank immediately above the
  face-up card** is maal, in all four suits. Example: the face-up card is a
  **5** → all four **6**s (6♥ 6♦ 6♠ 6♣) are maal for the whole round. Maal
  cards are wild in **any** meld — runs and four-of-a-kind alike — but a
  declaration must show one suit run with no maal in it (§2.5). The maal
  rank is **fixed for the entire round** — stock reshuffles never change it
  (§2.4).
- The rest of the leftover cards form the **stock** (draw pile), face down:

  | Table | Dealt | Face-up | Stock |
  |---|---|---|---|
  | 4 players | 40 | 1 | **11** |
  | 3 players | 30 | 1 | **21** |
  | 2 players | 20 | 1 | **31** |

- The face-up card itself is the maal indicator only; it is not drawn into a
  hand. When the stock runs out it joins the reshuffle (§2.4).

### 2.3 A turn

On your turn, in order:

1. **Draw** one card — from the **stock**, or by **picking up the top
   discard**. Your hand now holds **11 cards**.
2. **Declare** if you can (§2.5) — the round ends immediately.
3. Otherwise **discard** one card face up onto the discard pile. Your hand is
   back to 10; the turn passes clockwise.

Hands are always 10 cards between turns. The face-up maal card itself is
never taken into a hand (see §10, item 4).

### 2.4 Stock exhaustion and reshuffle

- When the stock is empty, the **discard pile together with the face-up card**
  is shuffled into a new stock. **No new card is turned face up** — the
  round's **maal rank does not change**; it is defined once, by the round's
  opening face-up card, and stays the same through every reshuffle.
- Example (4 players): after the 11 stock cards are drawn, the table holds
  11 discards + 1 face-up card = exactly the **12 cards** reshuffled; play
  continues without interruption, still under the original maal rank.
- The simulator asserts after every event that all 52 cards are accounted for
  (hands + stock + discard pile + face-up card).

### 2.5 Melds and declaring (the win)

**Meld types.** Three kinds of group exist, and **maal may substitute freely
inside any of them**:

1. **Suit run (3 or 4 cards)** — consecutive ranks, all of the **same suit**
   (all ♥, all ♦, all ♠ or all ♣). Maal may sit inside a run — filling a gap
   (9♠ maal J♠) or completing an end (9♠ 10♠ + maal).
   *Examples:* 5♥ 6♥ 7♥, 9♠ 10♠ + maal, 3♥ 4♥ 5♥ 6♥.
2. **Three of a kind** — three cards of one rank. *Example:* 7♠ 7♥ 7♦.
3. **Four of a kind** — four cards of one rank. *Examples:* K♠K♥K♦K♣,
   2♠2♥2♦2♣. *With maal:* 8♠ 8♥ 8♦ + maal.

Note: there is **no mixed-suit run meld** — a 4-card run must be one suit.

**The mandatory pure run.** Every winning declaration must show **at least
one suit run with no maal wilding in it** — every card playing at its natural
face:

- maal = 5 → **4♥ 5♥ 6♥ counts**: the 5♥ is a maal *card*, but it plays as
  itself, so the run is pure;
- maal = 6 → **4♥ + maal (as 5♥) + 6♥ does not count**: the maal stands in
  for another rank, so it cannot serve as the mandatory run.

Once that one pure run is present, maal may be used freely in every *other*
group — runs and three-of-a-kind/four-of-a-kind alike.

Owner's example: the hand holds a natural **1♥ 2♥ 3♥** and two maals →
**8♠ 8♥ 8♦ + maal** (four 8s) and **9♠ 10♠ + maal** (as J♠, a ♠ run wilding
in a maal) can both count toward the win, *because* the heart run carries no
maal wilding.

**Winning declaration.** After drawing (11 cards in hand), a player wins by
discarding one card — the **faltu** — and showing the remaining **10 cards**
partitioned into:

- **one four-card group** — a suit 4-run or a four-of-a-kind,
- **two three-card groups** — each a suit run **or a three-of-a-kind** (a
  second suit run is *not* required),
- **the faltu** — the single discarded card, thrown face up as the finishing
  discard,

with the constraint that **at least one of the groups is a pure suit run**
(no maal wilding in it; a natural suit 4-run satisfies this too).

That is the canonical **4 + 3 + 3 = 10 melded cards + 1 faltu**, and the
melded 10 cards must include **at least one suit run with no maal wilding in
it — 3 cards is enough**. The 4-card group is not a special rule but simple
arithmetic: 10 cannot tile into all-3-card groups (3+3+3 = 9), so one group
must carry 4 cards — by a natural card or by a maal, either wins.

**Waiting hands.** A 10-card hand like **A♥2♥3♥ + 777 + 999 + junk X** is
one card from winning; the drawn 11th card does **not** have to be maal:

- drawn **4♥** → the pure run extends to A♥2♥3♥4♥ (the 4-card requirement);
  discard X, show 4+3+3 = 10. **Win.**
- drawn **any 7** → natural four-of-a-kind 7777; discard X. **Win.**
- drawn **any 9** → 9999. **Win.**
- drawn **maal** → maal as the 4th seven (or 4th nine). **Win.**

Worked examples (maal = all 6s):

| Hand (11 cards) | Melds | Faltu |
|---|---|---|
| K♠K♥K♦K♣ 3♥4♥5♥ 9♠10♠J♠ 2♦ | natural four of a kind + ♥ 3-run (pure) + ♠ 3-run | 2♦ |
| 3♥4♥5♥6♥ 7♦8♦9♦ 10♠J♠Q♠ 4♣ | ♥ 4-run (pure) + ♦ 3-run + ♠ 3-run | 4♣ |
| 1♥2♥3♥ 8♠8♥8♦ 6♠[maal] 6♥[maal] 9♠10♠ 4♣ | ♥ 3-run (pure) + four 8s (6♠ as 8♣) + ♠ 3-run (6♥ as J♠) | 4♣ |
| A♥2♥3♥4♥ 7♠7♥7♦ 9♦9♣9♥ 2♠ | ♥ 4-run (pure, the 4-card group) + ♠ three-of-a-kind + ♦/♥ three-of-a-kind | 2♠ |

The third row is the owner's own case: both maal are wilding inside other
groups (the four-of-a-kind and the spade run), and the declaration is legal
only because the heart run 1♥2♥3♥ contains no maal wilding. The fourth row
shows three-of-a-kind groups replacing the second suit run.

**Invalid declarations** (hard-rejected by `core/melds.cpp` and asserted in
tests):

- **no pure suit run** — every suit run in the hand has a maal wilding in it,
  so the required maal-free run is missing (e.g. only 9♠ + maal + J♠; but the
  same cards with the natural J♠ instead of the maal would be pure);
- a mixed-suit 4-card run used as the 4-card group (there is no "any run"
  meld — a 4-card run must be one suit);
- a 3-card group that is neither a suit run nor a three-of-a-kind, or a
  group of 2 or 1 cards;
- declaring from 10 cards (you must draw first);
- a hand where maal placement cannot complete the exact {4,3,3} shape.

### 2.6 Round end, points and dealer rotation

- The round ends **only** by a declaration. There is exactly **one winner**
  per round — the declaring seat. (Turns are sequential, so two players can
  never declare simultaneously.)
- The winner earns a **fixed** number of points (`kRoundPoints`, default 1).
  Nobody loses points, and there are no bonuses: **no points loss, no
  points wins beyond the winner's fixed award**.
- **The winner deals the next round.** The first dealer of a match is
  **East (seat 3)**. For 2- and 3-player tables the first dealer is the
  highest-numbered seat (see §10, item 6).

### 2.7 Match structure — locked

- A match is **exactly 4 rounds**, and **all four are always played** —
  reaching 2 round-wins does **not** stop the match. This is hard-coded, not
  a Settings option.
- At the end of round 4, **every player with at least 2 round wins is a
  match winner** and **collects the stake from every player with 0 round
  wins**. A player who won exactly 1 round neither pays nor gains.
- Worked outcomes (round-win tallies):
  - **(2, 1, 1, 0)** — the 2-win player collects the stake from the single
    0-win player.
  - **(3, 1, 0, 0)** — the 3-win player collects from both 0-win players.
  - **(2, 2, 0, 0)** — both 2-win players collect from both 0-win players
    (see §10, item 5).
  - **(4, 0, 0, 0)** — the 4-win player collects from all three others.
  - **(1, 1, 1, 1)** — possible only with 4 players: **no match winners, no
    coin transfer, no point changes** — the match simply ends. This is the
    only outcome in the entire game where nobody wins, and the simulator
    treats it as a legal, asserted terminal state — never as a tie between
    players.
- With 2 or 3 players, someone always reaches ≥2 wins (pigeonhole: 4 round
  wins among fewer than 4 players); with 2 players a 2–2 split makes *both*
  players match winners, but nobody has 0 wins, so no coins move.

### 2.8 Coins

- The **stake** is configurable in Settings: **minimum 100, maximum 1000**
  (default 100).
- At match end, **each match winner (a player with ≥2 round wins) collects
  the stake from every player who won zero rounds** in that match. A player
  who won exactly 1 round neither pays nor gains.
- Worked example: the round-win tally ends at **(2, 1, 1, 0)** → the 2-win
  seat collects the stake from the single 0-win seat; at **(2, 2, 0, 0)** each
  0-win seat pays the stake to both winners (§10, item 5).
- **Wallets:** the **AI wallets auto-refresh** — an AI seat is topped up to at
  least the stake at match start and can therefore never be unable to pay.
  The **human wallet can reach zero**; the human keeps the balance across
  matches (persisted in `stats.json` next to the binary) and it is resettable
  from the Stats screen.
- The simulator asserts **coin conservation** per match: every coin paid by a
  loser is received by a match winner, with AI top-ups recorded as such.

### 2.9 What does not exist

- **No trick-taking, no trump, no bidding, no follow suit** — not a
  trick-taking game.
- **No teams, no partnership scoreboard.**
- **No two-stage deal, no trump picker.**
- **No points penalties, no bonus scoring, no redeal conditions, no sweeps.**
- **No configurable match length** — the exactly-4-rounds, all-played format
  is locked.
- **No printed jokers, no multiple decks** — the maal rank is generated from
  the face-up card.
- **No web client and no standalone server binary:** the raylib client runs
  an in-process room (loopback) with AI seats for single-device play.
  Multiplayer is client-hosted over the `Transport` seam — a TCP listener
  plus LAN discovery on desktop, Bluetooth RFCOMM on Android — with the host
  device running the same `GameRoom`; there is no internet/online play.
  `ui/reference.html` is design reference only — never compiled, embedded,
  or served.

---

## 3. Architecture & file map

Three CMake libraries with a one-way dependency:

```
client_rl → net → core
```

`core` has **no raylib and no socket dependency**; unit tests and the
simulator link only `dashpatti_core`.

```
DashPatti/
├── build.sh / CMakeLists.txt      # g++ -std=c++17 -O2 -Wall -Wextra; no downloads
├── core/                          lib dashpatti_core — pure rules + AI
│   ├── card.hpp / deck.hpp        # 52-card model, seedable shuffle, suitFromChar
│   ├── rules.hpp                  # locked constants: 4 rounds, 2 wins, 10 cards,
│   │                              #  kRoundPoints, kStakeMin/kStakeMax, kMcPlayouts
│   ├── melds.hpp / .cpp           # meld typing, suit-run detection, maal
│   │                              #  substitution search, declaration validator
│   ├── game_core.hpp / .cpp       # deal, maal definition, draw/discard/declare,
│   │                              #  stock reshuffle, round & match flow, coins
│   └── ai.hpp / .cpp              # Default (heuristic) + Monte-Carlo policies
├── net/                           lib dashpatti_net — links core
│   ├── game_room.hpp / .cpp       # seats, event routing, command validation, pump()
│   ├── loopback_transport.hpp     # in-process peers (human seat + AI seats, tests)
│   ├── settings_store.hpp / .cpp  # settings.json persistence
│   ├── stats_store.hpp / .cpp     # lifetime stats + human coin wallet persistence
│   └── event_queue.hpp            # drain-once-per-frame event delivery
├── client_rl/                     the one UI — native raylib client (px renderer)
│   ├── main.cpp                   # CLI: --local, --seed, --verbose, --atlas
│   ├── app.hpp / .cpp             # window, 1280×720 virtual canvas, scenes
│   ├── client_state.hpp / .cpp    # applies room events; mirrors declaration legality
│   ├── px/px_ui.hpp / .cpp        # all scenes, widgets, modals, hit ids
│   ├── px/px_core / px_cards      # CPU rasteriser behind px::Ui
│   ├── card_view.hpp / .cpp       # 10-card fan geometry, hit tests, tweens
│   ├── anim.hpp                   # tween/easing for deals, draws, discards, shows
│   ├── i18n.hpp / .cpp            # English + नेपाली string tables
│   ├── theme.hpp                  # palette + fixed design resolution
│   ├── text_atlas.hpp / .cpp      # pre-rendered Nepali glyph atlas (no runtime shaping)
│   └── sound.hpp / .cpp           # embedded SFX bank + looping music
├── sim/                           header-only AI-vs-AI simulator (links core only)
│   ├── simulator.hpp              # headless driver + invariants (see §8)
│   └── sim_main.cpp               # dashpatti_sim [matches]
├── tests/                         doctest unit tests
│   ├── test_game_core.cpp         # deal counts, maal, melds, declare, reshuffle,
│   │                              #  round/match flow, coins, no-winner terminal
│   ├── test_melds.cpp             # meld validator: every legal/illegal shape above
│   ├── test_room.cpp              # routing, settings/stats round-trip, privacy
│   ├── test_ai.cpp                # both policies on fixed seeds, MC determinism
│   └── test_i18n.cpp              # string-table completeness (en ⇄ ne)
├── third_party/                   vendored doctest + raylib (pinned, no downloads)
├── ui/reference.html              # DESIGN REFERENCE ONLY — never compiled/served
├── tools/                         gen_text_atlas.py, gen_sounds.py, embed_sounds.py
└── scripts/                       smoke tests (in-process; see §8)
```

### Meld detection (`core/melds.cpp`) — the one non-trivial algorithm

Declaring with maal substitution is a small search problem, solved by
backtracking:

1. Enumerate the hand's maal count `m` (0–4; bounded).
2. Try every partition of the 11 cards into {4-card meld, 3-run, 3-run} +
   faltu: the two 3-card groups must each be a same-suit run **or a
   three-of-a-kind**; the 4-card group is a suit 4-run or a four-of-a-kind.
   Maal fill any slot in any group (runs and sets alike), so feasibility is a
   simple slot-by-slot check.
3. Require **at least one suit run among the groups with no maal wilding in
   it** (every card at its natural face — a maal card playing as itself is
   fine); a maal may be the faltu.
4. Return the first valid partition (deterministic ordering) — the UI uses
   the same function to highlight a valid arrangement and to reject illegal
   declarations with the exact reason.

Aces are valid at both ends of a run (A-2-3 and Q-K-A); runs never wrap
(see §10, item 7).

---

## 4. Events & commands (in-process protocol)

There is no socket wire format; the "protocol" is the typed event/command
vocabulary between `GameRoom` and the client.

**Client → room (commands):**

| Command | Meaning |
|---|---|
| `start_match` | Begin a match with the current seat setup (table size, AI levels, stake) |
| `draw` `{source: "stock" \| "discard"}` | Take one card into your hand — from the **stock** or by picking up the **top discard** (only on your turn, hand must be 10) |
| `declare` `{melds, faltu}` | Declare the win with the shown partition (validator-checked) |
| `discard` `{card}` | End your turn by discarding one card (only after drawing) |
| `next_round` | Continue to the next round of an unfinished match |
| `new_match` | Start a fresh match from the match-over screen |
| `goto_scene` | Home / Settings / Stats / How-to navigation |
| `set_setting` / `reset_settings` | stake (100–1000), music, SFX, speed, language (en/ne) |
| `confirm_leave` | Abandon the match (modal-guarded) |
| `reset_stats` | Clear lifetime stats **and** the human coin wallet |

**Room → client (events):**

| Event | Meaning |
|---|---|
| `welcome` | Your seat; seats list (human/AI and AI level per seat) |
| `match_start` | Match begins; round counter, stake, coin balances shown |
| `deal` | Your 10 cards (one stage); other seats' **counts only** |
| `maal_set` | The face-up card and the resulting maal rank |
| `turn_start` | A seat's turn begins (human turn → enable Draw) |
| `card_drawn` | A seat took a card — from the stock (counts update; the card itself only if it was you) or a discard pick-up (the card was already public) |
| `card_discarded` | The discarded card, face up on the pile |
| `stock_reshuffled` | Stock rebuilt from discards + face-up card; **no new face-up card, maal rank unchanged** |
| `declared` | Winner seat, the winning melds (revealed), the faltu |
| `round_over` | Winner, fixed points awarded, running round tally |
| `match_over` | All 4 rounds done: match winners (seats with ≥2 round wins) — or `no_winner` for the 1–1–1–1 case |
| `coins` | Transfers: each 0-win seat → each match winner, amount = stake; AI top-ups if any |
| `error` | Illegal command (out of turn, undeclared after draw, bad meld shape) |
| scene/settings/transition events | Fade-through-black scene management |

**Privacy invariant:** each client receives **only its own seat's cards**
(`deal` and `card_drawn`) and the other seats' **counts**. The declaring
player's melds are the only private cards ever revealed, at declaration time.
`GameRoom::emit()` is the single routing point; `draw`/`declare`/`discard`
are rejected unless the sender owns the current turn seat. The invariant is
enforced and tested on every transport (loopback, hosted TCP/Bluetooth,
spectators), so hands cannot leak to other seats.

---

## 5. Core: game state, deal, meld detection, declaration

```cpp
struct Player {
    int seat; std::vector<Card> hand;   // 10 between turns, 11 mid-turn
    int roundWins = 0; int points = 0; int coins = 0;
};

class GameSession {
    // rules.hpp constants: kRoundsPerMatch=4 (all played), kWinsToCollect=2,
    //                      kCardsPerHand=10, kRoundPoints=1,
    //                      kStakeMin=100, kStakeMax=1000
    std::vector<Player> players_;
    std::vector<Card>   stock_, discard_;
    std::optional<Card> faceUp_;         // the maal indicator card (round start only)
    Rank                maalRank_;       // faceUp_ rank + 1 (wraps, §10 item 2);
                                         // fixed for the entire round
    int                 dealer_;         // round winner deals next; first = seat 3
    int                 roundNo_;        // 1..4
    uint64_t            seed_;           // reproducible shuffles
public:
    void newMatch(uint64_t seed);
    void dealRound();                    // 10 each + face-up + stock
    bool draw(int seat, bool fromDiscard);   // stock pop or discard pop;
                                             // empty stock → reshuffle first
    bool discard(int seat, int cardIndex);
    bool declare(int seat, MeldPlan plan);   // validator in melds.cpp
    std::optional<int> roundWinner() const;
    std::vector<int> matchWinners() const;   // seats with ≥2 round wins;
                                             // empty = legal 1–1–1–1 no-winner end
    std::vector<CoinTransfer> finishMatch();
};
```

The round can only end through `declare()`. `finishMatch()` is the single
place that moves coins: each match winner takes `stake` from each
`roundWins == 0` player, AI top-ups applied first so AI seats can always pay.

---

## 6. The raylib client (px renderer)

- Fixed **1280×720** design space, scaled and letterboxed to the window;
  mouse and touch share one inverse-transformed pointer mapping.
- **Scenes:** Home, Settings (stake, music, SFX, speed, language), Stats
  (lifetime stats + human coin wallet + last-20 match history, resettable),
  How-to (rules explainer, both languages), Lobby (table size 2/3/4; AI level
  is a Settings choice applied to all computer seats), Gameplay, Match-over.
- **Gameplay screen:** your 10-card fan (rotation-aware hit testing in
  `card_view.cpp`), N−1 hidden opponent stacks with **counts**, the stock and
  discard piles (top discard tappable for pick-up), the face-up **maal card**
  highlighted, the maal-rank badge (fixed for the round), round counter
  (Round k / 4), per-player round-win pips, points and coin balances bar.
  Maal cards in your fan get a visible glow.
- **Interaction:** tap **Draw** (stock) or tap the top discard to pick it up,
  tap a card to select for discard, tap **Declare** — the client mirrors the
  meld validator locally to show live "you can declare" feedback, but the
  room is the authority; the validator also auto-suggests a valid partition
  from the selected cards.
- **Tween system** (`anim.hpp`): deal, draw, discard and the declaration show
  fly between poses with easing, capped to the event pacing window and scaled
  by the speed setting.
- **Hit ids** follow the `btn-*` convention (`btn-start`, `btn-draw`,
  `btn-declare`, `btn-discard`, `btn-settings`, `btn-stats`, `btn-howto`,
  `btn-back`, `btn-again`, `btn-home`, `btn-newmatch`, stake `stake-minus` /
  `stake-plus`, …); cards are hit-tested separately from widgets.
- **Sound:** embedded SFX bank (deal, draw, discard, declare, win, coins,
  reshuffle, UI) + looping music, loaded from binary-embedded assets;
  volumes honoured from Settings on every platform.
- **i18n:** English + नेपाली; Nepali text is drawn from a pre-rendered glyph
  atlas baked offline by `tools/gen_text_atlas.py` — no font or shaping
  engine needed at runtime.
- **Persistence:** `settings.json` and `stats.json` (lifetime stats + the
  human coin wallet) next to the working directory, both resettable from the
  UI.

---

## 7. AI: Default and Monte-Carlo

One interface, two implementations in `core/ai.cpp`: `AiPolicy::chooseAction`
returns an `AiAction` (Draw / Discard / Declare), built by
`makeAi(AiLevel, seed, playouts)`. The level is a Settings choice
(`settings.aiLevel`) applied to every computer seat; the in-process room
carries it per seat (`SeatConfig`) so tests and the simulator can mix levels.

- **Default** — deterministic heuristic. Hands are scored by declaration
  progress (pure-run coverage, then overall meld coverage, then same-suit
  adjacent-pair potential — ace counting at both ends); the policy declares
  immediately when the validator finds a {4,3,3} plan, discards the card
  whose removal leaves the best-scoring hand (never the card just picked up
  from the discard pile), and picks up the top discard only when it clearly
  raises the score (gain ≥ 20). There is no separate held-maal bonus —
  maal value enters only through meld coverage.
- **Monte-Carlo** — declares identically and immediately (declaration is
  never simulated). The draw choice (stock vs top discard) is simulated:
  clone the session, reshuffle the unseen cards (stock + other hands,
  preserving public counts — the AI never peeks at the true assignment),
  and play out with random-legal continuations to estimate each source's
  round-win rate (`kMcPlayouts`, default 400 per decision in
  `core/rules.hpp`, scaled by the speed setting in the client). Measured at
  20 playouts, Monte-Carlo trails Default on both simulated choices (see
  "Measured strength" in the AI doc).

Both policies are seeded per seat and snapshot-safe; neither reads
opponents' hands, match score, or stakes (see Limitations in the AI doc).

Full rules, tuning constants, edge cases, fairness notes and the
measurement protocol: [`DashPatti/docs/AI_RULES.md`](DashPatti/docs/AI_RULES.md).
Policy tests live in `tests/test_ai.cpp`; any change to either policy needs
paired-match data from `dashpatti_sim` (per-seat `D`/`M` spec, seating
swapped, win rate with a 95% interval) before it can be called an
improvement.

---

## 8. Build & test

From `DashPatti/`:

```bash
./build.sh                            # core + net + tests + sim; no raylib, no downloads
./build/dashpatti_core_tests          # doctest: deal, maal, melds, flow, coins
./build/dashpatti_melds_tests         # doctest: the validator matrix (§2.5)
./build/dashpatti_room_tests          # doctest: routing, stores, privacy
./build/dashpatti_sim 10000           # fuzz matches; asserts every invariant
cmake -S . -B build-rl -DDASHPATTI_BUILD_RAYLIB=ON
cmake --build build-rl -j"$(nproc)"
ctest --test-dir build-rl --output-on-failure
./build-rl/dashpatti_rl_client --local --verbose
```

- `build.sh` is plain `g++ -std=c++17 -O2 -Wall -Wextra` against vendored
  `third_party/` only — **never downloads anything at build time**.
- `--verbose` prints `CMD {json}` / `EV <type>` lines; verify behaviour from
  this log, not from pixels. Events appear after the client's animation
  delays, so wait or poll rather than reading the log immediately after a
  click.
- Scripted GUI verification uses a private Xvfb display (`scripts/rl_drive.sh`):
  click via held press-and-release (~0.12 s — an instantaneous click is
  dropped by the frame-transition pointer tracker), read `rl_verify` PASS/FAIL
  from the event log, and always end with `rl_stop` so no Xvfb/client process
  is left running. Never `pkill -f` with an unanchored pattern.
- **Simulator invariants** (checked after every event): 52 cards conserved
  (hands + stock + discard + face-up); every accepted command legal; the
  declared meld partition validated independently; exactly one round winner
  per round; a match always runs **exactly 4 rounds**; match winners are
  exactly the seats with ≥2 round wins (the empty 1–1–1–1 result is asserted
  explicitly as the legal no-winner terminal); the maal rank never changes
  mid-round; coins conserved with AI top-ups accounted; dealer = previous
  round's winner.
- Smoke tests are in-process (hosting runs inside a client process; there is
  no separate server to smoke-test): a shell script drives `dashpatti_sim`
  with fixed seeds and replays recorded event logs through `test_room.cpp`.

---

## 9. Customization points

Intentionally minimal — the match format is locked:

| Value | Lives in | Changeable? |
|---|---|---|
| Rounds per match = 4 (all played) | `core/rules.hpp` `kRoundsPerMatch` | **No** (locked) |
| Round wins to collect coins = 2 | `core/rules.hpp` `kWinsToCollect` | **No** (locked) |
| Cards per hand = 10 | `core/rules.hpp` `kCardsPerHand` | **No** (locked) |
| Points per round win = 1 (fixed) | `core/rules.hpp` `kRoundPoints` | Fixed amount (§10 item 1) |
| Stake min/max = 100/1000 | `core/rules.hpp` `kStakeMin/Max` | Bounds locked; the chosen stake is a Settings value |
| Maal = face-up rank + 1, fixed for the whole round | `core/game_core.cpp` | Locked rule (edge cases §10 item 2) |
| Maal wild in any meld; ≥1 suit run must be maal-free | `core/melds.cpp` | Locked rule |
| Meld shapes {4, 3, 3} + faltu | `core/melds.cpp` | Locked |
| Table size 2/3/4 | Lobby selection | Yes |
| AI level (all computer seats) | Settings (`settings.aiLevel`); per-seat in the room for tests/sim | Yes |
| MC playouts N = 400 | `core/rules.hpp` `kMcPlayouts` | Yes (tuning only) |
| Music/SFX/speed/language | Settings UI | Yes |

Do **not** add a Settings knob for match length or meld shapes — they are
locked rules, not options.

---

## 10. Open items to confirm

These are the only points where the owner's rules leave an edge case open.
Each is implemented with the stated working assumption; a one-line answer
settles it and only the flagged file changes.

| # | Open point | Working assumption in the code |
|---|---|---|
| 1 | The **fixed** per-round point amount | `kRoundPoints = 1` (scoreboard only; coins are separate) |
| 2 | Maal rank at the edges of the cycle: face-up K → maal A? face-up A → maal 2? | Rank wraps: K→A, A→2 |
| 3 | Whether an 11-card hand melded as 4+4+3 (no faltu) is also a legal declaration | **No** — the win is exactly {4,3,3} + 1 faltu, per the owner's "1 card is left alone" |
| 4 | May the just-picked top discard be thrown back on the same turn? | **No** — a pick-up must be kept for at least that turn |
| 5 | Simultaneous match winners (e.g. the (2, 2, 0, 0) tally): do both collect? | **Yes** — each 0-win player pays the stake to each match winner |
| 6 | First dealer for 2- and 3-player tables ("first dealer East" needs a seat-3 analogue) | Highest-numbered seat (seat 2 for 3 players, seat 2 for the 2-player South/North table) |
| 7 | Run ends: is A-2-3 legal? Q-K-A? wrap-around (Q-K-A-2)? | A is legal at both ends; no wrap-around |
| 8 | Can the faltu be a maal card? Can a group consist of maal only? | Faltu may be maal; maal are fully wild in any group, but the declaration still needs ≥1 suit run with no maal wilding in it (a maal card playing as itself is fine) |

---

## 11. Pitfalls

- **Docs vs code:** when they disagree, `core/` wins; update this tutorial
  instead of bending code to stale prose.
- **Keep `core` pure.** No raylib, no sockets in `core/`; tests and the
  simulator link only `dashpatti_core`. A rules bug found via the GUI usually
  means a missing `core` test.
- **Never use an unanchored `pkill -f`** in scripted GUI runs (it can kill the
  driving shell itself); anchor patterns like `^Xvfb :99`.
- **Clicks must be held several frames** in Xvfb runs; `xdotool click 1` is
  silently dropped by the frame-transition pointer tracker.
- **Fonts load relative to the working directory** in the px client — launch
  from a directory where the client assets resolve, or the text shaper
  asserts on an empty font table.
- **Rebuild after `core/` changes** even for `--local` runs: loopback links
  core in-process, so a stale binary tests the old rules.
- **Meld validation has one home:** `core/melds.cpp`. The client mirrors it
  for feedback but must never accept a declaration the core validator would
  reject — and the room re-validates every `declare` regardless.
- **Maal is fixed for the whole round**: a reshuffle builds the new stock
  with **no new face-up card** and no new maal. Any code that flips a card or
  re-derives the maal rank after `stock_reshuffled` will mis-validate
  declarations.
- **Coin conservation is an invariant, not a hope:** every coin paid must be
  received; AI top-ups are recorded events, not silent mutations.
- **No downloads at build time**; vendored `third_party/` only. If a new
  CMake (4.x) rejects the vendored projects, add
  `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`.

---

## 12. Working in this repository (conventions)

- Keep changes small and scoped; prefer editing the existing seams:
  `draw()`, `discard()`, `declare()`, `roundWinner()`, `finishMatch()`, and
  the validator in `melds.cpp`.
- Add or update doctest cases in `tests/test_game_core.cpp` /
  `tests/test_melds.cpp` and simulator invariants in `sim/simulator.hpp`
  whenever rules change.
- New frontends (a future LAN peer, an Android/JNI wrapper) implement the
  `Transport` seam and feed `GameRoom`; never duplicate seat routing or the
  declaration validation in the adapter, and never break the §4 privacy
  invariant.
- Generated/runtime files (`build/`, `build-rl/`, `settings.json`,
  `stats.json`, generated atlas/sounds headers) are intentionally ignored —
  don't force-add them.
- `ui/reference.html` is a design reference only: never compile it, embed it,
  or serve it.
- Every AI change (Default heuristic or Monte-Carlo) needs paired-match data
  from `dashpatti_sim` (same deals, seats swapped, 95% interval), not
  intuition — see §7.
