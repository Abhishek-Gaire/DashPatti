# AGENTS.md — working in this repository

## What this is

**DashPatti (10 Patti / दस पत्ती)** — a dependency-light C++17 rummy-style
card game ("show" game: no trick-taking, no trump, no bidding) with a native
raylib client. One application runs the game authoritatively in an in-process
room (`GameRoom`) and renders it through a CPU-rasterised px UI; AI seats
fill every non-human seat.

- Game rules, protocol, code map and build/test docs live in
  [`DashPatti_10Patti_Cpp_Tutorial.md`](DashPatti_10Patti_Cpp_Tutorial.md).
- **When docs and code disagree, `DashPatti/core/` wins.** Update the tutorial
  if you change rules; do not change code to match stale prose.

## Layout and layering

Three CMake libraries with a one-way dependency:

```
client_rl → net → core
```

- `core/` — pure rules, meld validation and AI (`card.hpp`, `deck.hpp`,
  `rules.hpp`, `melds.*`, `game_core.*`, `ai.*`). No sockets, no raylib, no
  UI. Unit tests and the simulator link only this target.
- `net/` — `GameRoom` (seat/turn/privacy routing), `LoopbackTransport`,
  event queue, settings and stats/coin-wallet stores. Depends on `core`.
  Transport callbacks only enqueue; `GameRoom::pump()` processes them
  serially.
- `client_rl/` — the one UI: raylib app, px renderer, 1280×720 virtual
  canvas, scenes, card fan, tweens, i18n atlas, embedded sounds.
- `sim/` — header-only AI-vs-AI driver + CLI; links `core` only.
- `tests/` — doctest suites (core, melds, room, AI, i18n).
- `third_party/` — vendored doctest and raylib. **Never download dependencies
  at build time.**
- `ui/reference.html` — design reference only: never compiled, embedded, or
  served.

## Rules to preserve

- Table of 2, 3 or 4 players, every player for themselves; seat 0 (South) is
  always the human, turn order clockwise.
- One-stage deal: **10 cards each**; next card face-up defines the **maal**
  (joker) rank = face-up rank **+ 1** (wraps K→A, A→2); the rest is the stock
  (11/21/31 cards for 4/3/2 players). The maal rank is **fixed for the entire
  round**.
- Turn = **draw one card — from the stock or by picking up the top discard**
  (hand 11) → declare, or discard one card (hand 10). The face-up maal card
  itself is never taken into a hand.
- Stock empty → shuffle discards + face-up card into a new stock; **no new
  face-up card is turned and the maal rank does not change**.
- Declaration (the only way a round ends): from 11 cards, exactly
  **{4-card group, 3-card group, 3-card group} + 1 faltu thrown**. The
  4-card group is a **same-suit 4-run or a four-of-a-kind** (there is no
  mixed-suit "any run" meld); each 3-card group is a suit run **or a
  three-of-a-kind** (a second suit run is not required). Maal are wild in
  **any** group, but the winning hand must contain **at least one suit run
  with no maal wilding in it** — every card at its natural face; a maal
  *card* playing as itself keeps the run pure. The 4-card group is
  arithmetic, not a special rule: 3+3+3 = 9 ≠ 10, so one group must carry
  4 cards (natural or maal — either wins). Aces are legal at both ends of a
  run; no wrap-around.
- Match = **exactly 4 rounds, all played** — reaching 2 round-wins does not
  stop it. At the end, every player with **≥2 round wins** is a match winner
  and collects the stake from each player with **0 round wins**; the 4-player
  1–1–1–1 outcome is a legal **no-winner** terminal with no transfers — never
  model it as a tie.
- Points: round winner gains the fixed `kRoundPoints` (default 1); nobody
  ever loses points.
- Coins: each match winner (≥2 round wins) collects the stake (Settings,
  100–1000) from each 0-win player; AI wallets auto-top-up so AI can always
  pay; the human wallet can reach 0 and persists in `stats.json`.
- Dealer: the round winner deals next; first dealer of a match is East
  (highest-numbered seat on smaller tables).

## Privacy invariant

Each client receives **only its own seat's cards** (`deal`, `card_drawn`) and
other seats' **counts**. The only private cards ever revealed are the
declaring player's melds, at declaration time. `GameRoom::emit()` is the
single routing point; `draw`/`discard`/`declare` are rejected unless the
sender owns the current turn seat. `tests/test_room.cpp` and the simulator
enforce this; never route another seat's hand through any event.

## Build and test

Run from `DashPatti/`:

```bash
./build.sh                            # g++ -std=c++17 -O2 -Wall -Wextra; no downloads
./build/dashpatti_core_tests          # doctest: rules, deal, flow, coins
./build/dashpatti_melds_tests         # doctest: the declaration validator matrix
./build/dashpatti_room_tests          # doctest: routing, stores, privacy
./build/dashpatti_sim 10000           # fuzz matches + invariant checks
cmake -S . -B build-rl -DDASHPATTI_BUILD_RAYLIB=ON    # vendored raylib, opt-in
cmake --build build-rl -j"$(nproc)"
ctest --test-dir build-rl --output-on-failure
./build-rl/dashpatti_rl_client --local --verbose
```

If a very new CMake (4.x) rejects the vendored projects with a "compatibility
with CMake < 3.5 has been removed" error, add
`-DCMAKE_POLICY_VERSION_MINIMUM=3.5`. Rebuild `build-rl` after any change
under `core/` or `net/`: `--local` links them in-process, so a stale binary
tests the old rules.

## GUI verification (scripted, invisible display)

Use a **private Xvfb display** (`scripts/rl_drive.sh` provides `rl_start`,
`rl_launch`, `rl_shot`, `rl_click`, `rl_key`, `rl_events`, `rl_verify`,
`rl_stop`); the agent never touches the developer's real desktop.

- Needed packages: Xvfb, software GL (mesa), `xdotool`, imagemagick;
  optional `tesseract` + `tesseract-data-eng` for OCR.
- The client's pointer state is the button-down **transition between frames**,
  so `rl_click` holds the press ~0.12 s; an instant `xdotool click 1` is
  silently dropped.
- **Never use an unanchored `pkill -f`** (it once killed an agent's own shell
  by matching the calling command line); anchor patterns like `^Xvfb :99`,
  as `rl_stop` does.
- Fonts/assets load relative to the current directory — `rl_start` symlinks
  `client_rl/` into the scratch dir; launching from a bare directory makes
  the text shaper assert on an empty font table.
- `--verbose` prints `CMD {json}` and `EV <type>` lines. **Verify behaviour
  from this log, not from pixels**, and wait for the animation delays before
  reading the log after a click.
- Pass criteria: the log contains `deal`, `maal_set`, `card_drawn`,
  `card_discarded` (and `declared` when a declaration was driven), and none
  of `EV error`, `Assertion`, `Segmentation`, `terminate called`.
- Always end with `rl_stop` so no Xvfb or client process is left running.
  Pixel guessing is unreliable: read hit rectangles from `px/px_ui.cpp` /
  `card_view.cpp`, or click by logged coordinates.

## Measuring AI changes

Any change to the Default heuristic or the Monte-Carlo policy needs data, not
intuition (the policies as implemented are documented in
`DashPatti/docs/AI_RULES.md`):

- Run `./build/dashpatti_sim 10000` for invariants, and add tests in
  `tests/test_ai.cpp` / `tests/test_game_core.cpp` for each new decision rule.
- Strength needs a **paired match**: candidate level on some seats, the other
  level on the rest, identical deals replayed with the seating swapped.
- Report win rate with a 95% interval; at ~35–50% win rate and 10,000 paired
  matches the standard error is roughly 0.5 points, so a 1-point gain needs
  tens of thousands of games.
- Both policies must see only their own hand + public events (respect the
  privacy invariant in simulations too).

## Conventions

- Keep changes small and scoped; prefer editing the existing seams
  (`draw()`, `discard()`, `declare()`, `roundWinner()`, `matchWinners()`,
  `finishMatch()`, and the validator in `melds.cpp`).
- Add or update tests in `tests/` and invariants in `sim/simulator.hpp` when
  rules change; room/store changes belong in `tests/test_room.cpp`.
- New transports/frontends (LAN peer transport, Android/JNI wrapper)
  implement the `Transport` seam and feed `GameRoom`; do not duplicate
  seat routing or declaration validation in the adapter.
- Generated/runtime files (`build/`, `build-rl/`, `settings.json`,
  `stats.json`, generated atlas/sounds headers) are intentionally ignored —
  don't force-add them unless asked.
- Default play is single-device against the in-process `GameRoom`.
  Multiplayer is client-hosted only: the host device runs the same
  `GameRoom` behind a TCP listener + LAN discovery (desktop) or Bluetooth
  RFCOMM (Android) — there is no standalone server binary, no web client,
  and no internet/online play. Do not add a server binary, web client, or
  internet matchmaking unless the owner asks, and never serve or compile
  `ui/reference.html`.
