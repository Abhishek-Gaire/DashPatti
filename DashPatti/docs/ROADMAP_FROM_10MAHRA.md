# Roadmap: features to port from 10 Mahra

Items below were the remaining 10 Mahra features DashPatti did not have
yet (#7 and #9, plus local item #11; the original numbering is kept
because code comments reference it, e.g. "10 Mahra #8"). Item #11 has
since been implemented (see "Done"). Already ported (do not redo):
multiplayer
over TCP and Bluetooth (host/join screens, QR scan + deep links, LAN
discovery, host service), aspect-aware canvas + safe insets,
heartbeat/reconnect catch-up snapshots, embedded sound bank, EN/NE atlas
i18n, settings/stats persistence, simulator + tests — plus everything in
"Done" below. Upstream references are to the 10 Mahra tree in
`../NepaliCardGame/10Mahra/` (citations as `file:line` from exploration).

Upstream HEAD when last checked (2026-12-23): `0882faa`
(`0882faae86f540f60890d11ad27f793936471376`, 2026-12-23,
"feat(instant): add the wasm Instant Games build and port native UI
features", branch `main`). Check for newer upstream work with
`git -C ../NepaliCardGame/10Mahra log 0882faa..HEAD` (or
`git -C ../NepaliCardGame/10Mahra log -1` to rebase this note).

Suggested order: both remaining items are small and independent — fades
(#7) and the hotspot panel (#9) can land in either order. New upstream
work since 2026-12-11 is summarised in "Upstream delta since
2026-12-11".

---

## Upstream delta since 2026-12-11

New upstream work (2026-12-08 .. 2026-12-23), all still to be reflected
below:

- **Desktop packaging** — `fe75d75` "packaging: ship a real macOS .app,
  Windows GUI exe and Linux cache scripts": `cmake/Info.plist.in`
  (macOS bundle), `tools/make_appimage.sh` (Linux AppImage),
  packaging jobs in `.github/workflows/ci.yml` (macOS `.app`/`.dmg`,
  Windows exe, AppImage); plan `docs/DESKTOP_PACKAGING_PLAN.md`;
  `SIGNING.md`; markdown docs moved into `docs/` (`16b34dc`).
- **Web/Instant Games build** — `0882faa`: `web/build_wasm.sh` (em++
  build to `dist/instant`), `web/wasm_host.cpp` (in-browser host over
  LoopbackTransport), `web/local_socket.js` (WebSocket-shaped shim),
  `web/fb.js` (FBInstant glue + persistence for settings/snapshot/stats),
  `web/make_index.py` (index generator); `ui/game.html` ports the theme
  palettes (#5), the bilingual how-to-play scene, the game log modal
  (#19) and the first-game coach.
- **Client UI fixes** — `df10251` (music/SFX slider drag fix; no
  counterpart here), `d6e662f` (guided tutorial slideshow, 7
  illustrated pages, EN/NE; Escape no longer exits the window),
  `caf1d39` (in-game coach panel replaces the slideshow),
  `89cd458`/`2e8fdae` (coach panel layout fixes),
  `99bbd76` (link coach.cpp into the Android library).

---

## Done

All landed 2026-12-11:

- **#1 Mid-match snapshot save & resume** — `271d892` "Save and resume a
  match mid-play (snapshot.json)": `GameSession`/`GameRoom` serialize to
  `snapshot.json` (hands, stock order, discards, maal, dealer, wallets, AI
  seeds + RNG state), saved as the command queue drains and cleared on
  match end; Home's PLAY becomes a Continue/New modal that restores the
  room and rebuilds `ClientState` from the catch-up snapshot.
- **#2 Human turn timeout + countdown** — `bd3142a` "Hand an idle human
  turn to the AI after a timeout": `GameRoom::setHumanTurnTimeout`
  (20 s default, 0 disables) finishes a silent human's turn with the AI
  while the seat stays human; the client shows a countdown ring in the
  last 10 s. Covers connected-but-AFK players (disconnects already flip
  the seat to AI).
- **#3 Editable player names** — `edd5634` "Show editable player names at
  the table": sanitized ASCII name (`settings.playerName`, Settings text
  field), carried in `hello`/`welcome`/`seats`, shown in host and remote
  lobbies and on gameplay plates; empty falls back to the seat labels.
- **#4 Hint button** — `ba22b9b` "Offer a private hint during the discard
  turn": `AiPolicy::hintDiscard` exposed in `core/ai`; the room answers a
  `hint` command on the 11-card discard turn with a private event to the
  asking seat only, and the client glows that card.
- **#5 Selectable colour themes** — `0531c65` "Make the table palette
  switchable": three palettes (Classic/Midnight/Crimson) over the same
  mutable `px_style` roles, persisted as `settings.theme`, chosen via a
  segmented control in Settings; baked background cache invalidated on
  switch.
- **#6 Gamepad + keyboard navigation** — `97ab42a` "Add keyboard and
  gamepad focus navigation": `client_rl/input.hpp` (`InputTracker`) maps
  keys/gamepad to abstract actions; menus walk the hit map with a focus
  ring and confirm, gameplay cycles the hand with directions/shoulder
  buttons. Mouse/touch path unchanged.
- **#8 Spectator seats** — `6e6c5dc` "Seat overflow peers as table
  spectators": peers beyond the 4 seats stay connected as seat -1, receive
  `welcome` + `seats` + a card-less catch-up snapshot + the room's public
  broadcast stream (per-seat private events never forwarded, commands
  dropped at both host link and room); clients render the table from
  counts only, with "Spectating" in the lobby and prompt.
- **#10 Richer round history on Stats** — `be1ce5c` "Show round-by-round
  winners in match history": `MatchRecord` carries `roundWinners`
  (per-round seat list, collected from `round_over` events; default-empty
  on legacy saves), and Stats rows expand to show the sequence as seat
  dots.
- **#11 Restricted AI view type (local item)** — introduced `AiView`
  (`core/ai.hpp`): a read-only view carrying only the deciding seat, its
  own hand, the maal rank, the discard pile count/top card, the pickup
  restriction (`pickupCardId`) and the seat count. `AiPolicy::chooseAction`
  and `hintDiscard` now take `const AiView&` instead of the full
  `GameSession`; the Monte-Carlo policy reaches the full session only
  through the view's non-owning `session` pointer to clone sessions for
  playouts. No behavior change (all existing AI tests pass).
- **#19 Game log modal** — upstream `client_rl/px/px_ui.cpp:2494`
  ("// #19: scrollable in-game log, built from public host events
  only") and `ui/game.html:1047`; ported to DashPatti as a "Log"
  button on Home (id `btn-log`) opening a modal (close button
  `btn-log-close`, backdrop `log-backdrop`) that lists the collected
  public event lines (deal, card discard, declare, round over,
  match over), newest first, capped at 5 rows; lines are recorded
  from the room events in `App::onRoomEvent` via
  `App::pushGameLog` (bounded at 200). Private card draws are not
  logged, matching "public host events only". The UI strings were
  added to `tools/strings.json` (en/ne) and the text atlas
  regenerated with `tools/gen_text_atlas.py` (FreeSans.otf).
- **Desktop packaging** — upstream `fe75d75`: the CI workflow, AppImage
  script and AppStream metadata were already ported (`d6a4e45`); this
  adds the remaining pieces: `cmake/Info.plist.in` + `MACOSX_BUNDLE`
  target properties and install rules (macOS `.app` with the icon and
  assets under `Contents/Resources`), install rules for the Linux
  client (`bin/` + `share/dashpatti/client_rl/assets`), AppStream
  install to `share/metainfo`, `packaging/debian/{postinst,postrm}`
  cache refreshes and the CPack generators (TGZ/DEB/RPM, plus
  NSIS/WiX on Windows). `App::useInstalledAssetsDir()` chdirs into the
  installed layout so the relative asset lookups keep working.
- **Web/Instant Games bundle** — upstream `0882faa`, ported under
  `web/`: `wasm_host.cpp` runs `GameRoom` plus a `ClientState` mirror
  inside the page (`host_start` / `host_new_match` / `host_next_round` /
  `host_send` / `host_pump` / `host_next` / `host_state` / `host_plan` /
  `host_stop`), `build_wasm.sh` builds it with `em++` into
  `dist/instant`, `local_socket.js` is the WebSocket-shaped shim,
  `fb.js` the FBInstant lifecycle + settings/snapshot/stats persistence,
  `make_index.py` generates the shell from `web/game.html`, and
  `fbapp-config.json` declares the Instant Games platform. The web
  client re-ports the three themes (#5), EN/NE from `tools/strings.json`,
  the how-to-play sheet, the game log (#19) and the round/match sheets.
  Also fixed `parseCommandMessage` (`net/wire.cpp`) to accept commands
  without a `plan` (draw / discard), which the web client sends as
  hand-built JSON; regression test in `tests/test_room.cpp`.
- **First-game coach (upstream 1.1.x)** — `client_rl/coach.{hpp,cpp}`:
  situation-aware DO / DON'T advice in a non-blocking panel during a new
  player's first game (draw, discard, declare, watch turns), with the
  host's suggested card auto-requested once per discard turn. Turns on
  for a brand-new player (no finished rounds) and replays from How To
  Play; the seen flag is the local `tutorial_seen` file, not a host
  setting. Adapted from upstream `d6e662f`/`caf1d39`/`89cd458`/`2e8fdae`
  to DashPatti's rummy rules and HitMap UI (the guided tutorial
  slideshow was replaced by the in-game coach). The upstream music/SFX
  slider drag fix (`df10251`) has no counterpart here: those settings
  are toggles and the stake slider already captures its drag.
  `SetExitKey(KEY_NULL)` keeps Escape for the UI instead of quitting.

---

## Remaining

### 7. Scene fade transitions

**10 Mahra:** short local fade-through-black when moving between
Home/Host/Lobby/Join (Phase 8). Implementation: the "Scene-change veil"
block in `client_rl/app.cpp:911-951` raises a black cover over the old
scene (linear `kCoverSeconds = 0.16` / `kRevealSeconds = 0.30`,
`client_rl/app.cpp:947-948`) while the cold scene's first draw is
rasterised, then swaps and reveals; the `fade_`/`fadeTarget_`/
`coverActive_` members are at `client_rl/app.hpp:117-118,130`.
Gameplay never gets the veil (the deal animation covers that beat).

**DashPatti today:** instant cuts everywhere except the startup splash.

**Plan**
- `App`: track `scene_` changes in `update()`; on change start a 0.25 s
  fade (black overlay alpha out-and-in, or out-only into the new scene).
  Drawn after the scene, before the toast. No wire impact (host-driven
  scene logic in 10 Mahra is intentionally *not* copied — scenes stay
  local per client here).

**Effort:** small. **Risk:** low; keep it out of Gameplay↔MatchOver entry
(deal-in animation already covers that beat).

### 9. Hotspot hosting UI

**10 Mahra:** the Host screen has a hotspot block, but it is a
placeholder ("HOTSPOT · COMING SOON" + warning text,
`client_rl/px/px_ui.cpp:1245-1248`); `hotspotActive()` detection
exists in `net/host_address.cpp:117`.

**DashPatti today:** `hotspotActive()` is ported but unused; the Host lobby
shows the Wi-Fi IP/QR regardless of hotspot state (which works — clients
join the hotspot SSID and reach the host at that IP — but nothing tells
the host user to turn the hotspot on).

**Plan**
- Host lobby (TCP mode): if `hotspotActive(&ip)`, show a hotspot panel
  with the hotspot IP and three steps (open Settings → hotspot, turn it
  on, friends join that network), reusing the already-ported address.
- Optional v2: a small Java helper (like `BtHelper`) to read the soft-AP
  SSID via `WifiManager` JNI so the panel can name the network to join.

**Effort:** small (v1), medium (SSID). **Risk:** low.

---

## Explicitly not planned

- **Browser/WS join, online play, accounts, tournaments, Wi-Fi Direct**
  (upstream phases G/#44/#45/#49/#50): partially superseded by the
  upstream Web/Instant Games build (see "Upstream delta since
  2026-12-11"): the wasm host runs single-player over a loopback
  transport and the web shim is WebSocket-shaped only for that local
  path. Browser/WS join beyond the local shim, online play (multiplayer
  beyond the local host), accounts, tournaments and Wi-Fi Direct
  remain not planned. Revisit if 10 Mahra implements them.
- **Emscripten/iOS builds:** Emscripten is no longer dropped upstream —
  the Web/Instant Games build uses `em++` (`web/build_wasm.sh`). iOS
  builds remain not planned.
- **Expert AI (#46):** determinization/rollout research project; revisit
  once it can be measured with paired simulator matches (the runner
  exists upstream).
