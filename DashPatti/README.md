# DashPatti (10 Patti / दस पत्ती)

A Nepali rummy-style card game in **C++17** with a native **raylib** client.
Every player holds 10 cards, the face-up card defines the **maal** (joker)
rank, and a round is won by declaring a **4 + 3 + 3** meld and throwing the
11th card (the **faltu**).

The full rules live in
[`DashPatti_10Patti_Cpp_Tutorial.md`](../DashPatti_10Patti_Cpp_Tutorial.md)
(the repository conventions are in
[`DashPatti_AGENTS.md`](../DashPatti_AGENTS.md), and the AI policies are
documented in [`docs/AI_RULES.md`](docs/AI_RULES.md)).
This README describes what is implemented here.

## Build

Two build paths, neither of which downloads anything at build time.

```bash
# core rules, net layer, simulator and the unit tests (plain g++)
./build.sh
./build/dashpatti_melds_tests     # the declaration validator matrix
./build/dashpatti_core_tests      # deal, maal, flow, coins
./build/dashpatti_room_tests      # routing, stores, privacy, i18n
./build/dashpatti_sim 1000        # headless AI vs AI with invariant checks

# the raylib client (vendored raylib in third_party/)
cmake -S . -B build-rl -DDASHPATTI_BUILD_RAYLIB=ON
cmake --build build-rl -j"$(nproc)"
ctest --test-dir build-rl --output-on-failure
```

Requirements: g++ (C++17), CMake (for the client), and - on Linux - the X11
and OpenGL development headers.  raylib and doctest are vendored in
`third_party/`.

## Run

```bash
./build-rl/dashpatti_rl_client --local --verbose --seed 12345
```

`--local` selects single-device play against the in-process room
(multiplayer tables are hosted/joined from the Home screen's Multiplayer
sheet), `--verbose` prints every `CMD`/`EV` line, `--seed` makes the deal
reproducible.

Assets are looked up relative to the working directory, then next to the
client: `client_rl/assets/DejaVuSans.ttf`, `client_rl/text_atlas.png` and
`tools/strings.json`.  Run the client from the repository root (or symlink
`client_rl/` and `tools/` next to the binary).

## Layout

```
DashPatti/
├── core/            pure rules: card model, meld validator, session, AI
├── net/             GameRoom (seat routing, privacy), settings + stats stores
├── client_rl/       the raylib client: scenes, card fan, i18n, sound
├── sim/             headless AI-vs-AI simulator with invariant checks
├── tests/           doctest suites (melds, core, room, AI, i18n)
├── tools/           gen_text_atlas.py, gen_sounds.py, strings.json
├── scripts/         rl_drive.sh (scripted GUI verification)
└── third_party/     vendored raylib + doctest (never downloaded)
```

Layering is one-way: `client_rl → net → core`.  `core` has no raylib and no
socket dependency, so the tests and the simulator link only the rules.

## What is implemented

* **The rules of the tutorial, in full**: 10 cards each, the maal rank from
  the face-up card (fixed for the whole round, wrapping K→A and A→2), draw
  from the stock or take the top discard, the 4 + 3 + 3 + faltu declaration
  with maal wilding and the mandatory maal-free suit run, stock reshuffles
  that never change the maal, exactly 4 rounds per match, match winners with
  2+ round wins collecting the stake from the 0-win seats (including the
  legal 1-1-1-1 no-winner terminal).
* **The declaration validator** (`core/melds.cpp`): a search over the
  partitions of the 11-card hand, with maal substitution in every group and
  the "at least one suit run without a maal in it" rule.  The client uses the
  same function, so the UI can never accept a declaration the core rejects.
* **Two AI policies**: a fast heuristic and a Monte-Carlo policy.  Both see
  only their own hand and the public table.
* **The privacy invariant**: a seat only ever receives its own cards; the
  other seats are counts.  `tests/test_room.cpp` and the simulator enforce
  it.
* **Seven scenes**: Home, Settings, Stats, How to play, Lobby, Gameplay and
  Match-over, with a global AI-level choice in Settings (per-seat levels
  exist in the room for tests/simulator), a 2/3/4 player table and a
  configurable stake (100-1000).
* **English and नेपाली**: the strings are shaped offline with Pillow/RAQM
  (HarfBuzz, FreeSans) and shipped as a string-keyed texture atlas
  (`tools/gen_text_atlas.py`, the 10Mahra approach — whole strings plus
  every word, common Nepali names from `client_rl/names.txt`, and all
  ASCII), so the client needs no font or shaping engine at runtime; it
  greedily matches the longest baked string and falls back to the raylib
  font for anything else. Pure Latin text always uses the font path.
* **Sound**: a 21-effect SFX pack plus a looping music bed, baked into
  `client_rl/sounds.hpp` from `client_rl/assets/sounds/` by
  `tools/gen_sounds.py`; controlled from the Settings screen (see the
  sound-folder README for the event map).
* **Icons**: the DashPatti १०/Patti brand set in `assets/icons/` — window icon,
  Linux launcher and hicolor icons, and the Windows exe icon are wired up;
  see that folder's README for the other platforms.
* **Splash**: a brand loading screen with progress, tips and click-to-skip.
  While it is shown, each menu and the table are rasterised once into an
  offscreen target (Home, Lobby, Settings, Stats, How-to) so their first real
  frame is already warm.
* **Persistence**: `settings.json` and `stats.json` (lifetime stats plus
  the human coin wallet) next to the working directory.

## Deviations from the planned architecture

The tutorial describes an architecture that was designed in advance; this
implementation follows the rules and the layering but not every planned
detail:

| Planned | Here | Why |
|---|---|---|
| A bespoke CPU rasteriser (`client_rl/px/px_core`) | raylib's own 2D drawing behind a thin `px` helper layer | far less code and no second renderer to keep in sync |
| The window is scaled and letterboxed to a fixed 1280x720 canvas | the window is 1280x720 | the canvas is the window, so no letterboxing is needed |
| `ui/reference.html` as the design reference | not included | it is a mock-up, never compiled or served |
| Sound embedded as generated headers | as generated headers (`client_rl/sounds.hpp`) | matches the plan |
| Monte-Carlo playouts = 400 | scaled by the speed setting (30-800) | 400 playouts per decision is too slow for an interactive client |

The protocol is typed C++ structs (`Event` / `Command`) rather than JSON
strings: the room is in-process, and a JSON wire format would only add
parsing.  A future LAN transport can still implement the `Transport` seam and
feed the same commands into `GameRoom`.

## Scripted GUI verification

```bash
./scripts/rl_drive.sh rl_start                 # private Xvfb display
./scripts/rl_drive.sh rl_launch --local --verbose
./scripts/rl_drive.sh rl_click 640 278         # hold the press for ~0.12 s
./scripts/rl_drive.sh rl_shot gameplay
./scripts/rl_drive.sh rl_events
./scripts/rl_drive.sh rl_verify 'EV deal' 'EV maal_set' 'EV card_drawn'
./scripts/rl_drive.sh rl_stop
```

The client's pointer state is the button-down transition between frames, so
an instantaneous click is dropped.  Always finish with `rl_stop` so no Xvfb
or client process is left running.

Whole-run drivers (each one owns its display, the client and the clicks):

```bash
./scripts/rl_smoke.sh         # start a match and play one turn
./scripts/rl_playmatch.sh     # play a full 4 round match
./scripts/rl_screens.sh       # capture every screen (docs/screenshots)
./scripts/rl_nepali.sh        # switch to नेपाली and capture
```

The screenshots in `docs/screenshots/` were produced by `rl_screens.sh` and
`rl_nepali.sh` on the private display.

## Regenerating the assets

```bash
python3 tools/gen_text_atlas.py    # client_rl/text_atlas.png + text_atlas_data.hpp (needs Pillow+raqm and a Latin+Devanagari font, FreeSans.otf by default)
python3 tools/gen_sounds.py        # client_rl/sounds.hpp
```

Both are offline steps; nothing is generated at build time.
