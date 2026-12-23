# DashPatti (10 Patti / दस पत्ती)

A Nepali rummy-style card game in C++17 with a native raylib client.
Every player holds 10 cards, the face-up card defines the **maal**
(joker) rank, and a round is won by declaring a **4 + 3 + 3** meld and
throwing the 11th card (the **faltu**). Matches are exactly 4 rounds;
players with 2+ round wins collect the stake from every 0-win player
(a 1–1–1–1 match is a legal no-winner result).

Play solo against AI seats on this device, or host a table for friends
nearby over Wi-Fi (QR code) or Bluetooth (Android). English and नेपाली
UIs are both shipped.

![Gameplay: the table, the hand fan, the stock with the face-up maal card and the discard pile](DashPatti/docs/screenshots/06-gameplay.png)

## Docs

- [`DashPatti_10Patti_Cpp_Tutorial.md`](DashPatti_10Patti_Cpp_Tutorial.md) —
  the full game rules and architecture tutorial (start here for the rules).
- [`DashPatti_AGENTS.md`](DashPatti_AGENTS.md) — repository conventions for
  working in this codebase (layout, invariants, build/test, AI measurement).
- [`DashPatti/docs/AI_RULES.md`](DashPatti/docs/AI_RULES.md) — how the
  Default and Monte-Carlo computer players actually decide, tuning
  constants, and known limitations.
- [`DashPatti/docs/ROADMAP_FROM_10MAHRA.md`](DashPatti/docs/ROADMAP_FROM_10MAHRA.md) —
  remaining features to port from 10 Mahra.
- [`DashPatti/README.md`](DashPatti/README.md) — build/run instructions and
  the implementation tour.

Authority order when docs disagree: the code (`DashPatti/core/`) first,
then `AI_RULES.md`, then the tutorial.

## Quick start

No dependencies are downloaded at build time (raylib and doctest are
vendored under `DashPatti/third_party/`).

```bash
cd DashPatti
./build.sh                                # core/net tests + simulator (plain g++)
cmake -S . -B build-rl -DDASHPATTI_BUILD_RAYLIB=ON
cmake --build build-rl -j"$(nproc)"       # native client
./build-rl/dashpatti_rl_client --local --verbose
```

See `DashPatti/README.md` for the full build/run layout.

## License

GPL-3.0, see [`LICENSE`](LICENSE) (same license as 10Mahra).
