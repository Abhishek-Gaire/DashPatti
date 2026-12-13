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

Upstream HEAD when last checked (2026-12-11): `52c054c`
(`52c054c8b057ffacee11b78012c8ed617b232da8`, 2026-12-08,
"chore(release): 1.0.2", branch `main`). Check for newer upstream work with
`git -C ../NepaliCardGame/10Mahra log 52c054c..HEAD` (or
`git -C ../NepaliCardGame/10Mahra log -1` to rebase this note).

Suggested order: both remaining items are small and independent — fades
(#7) and the hotspot panel (#9) can land in either order.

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
- **First-game coach (upstream 1.1.x)** — `client_rl/coach.{hpp,cpp}`:
  situation-aware DO / DON'T advice in a non-blocking panel during a new
  player's first game (draw, discard, declare, watch turns), with the
  host's suggested card auto-requested once per discard turn. Turns on
  for a brand-new player (no finished rounds) and replays from How To
  Play; the seen flag is the local `tutorial_seen` file, not a host
  setting. Adapted from upstream `caf1d39`/`89cd458`/`2e8fdae` to
  DashPatti's rummy rules and HitMap UI. The upstream music/SFX slider
  drag fix (`df10251`) has no counterpart here: those settings are
  toggles and the stake slider already captures its drag.
  `SetExitKey(KEY_NULL)` keeps Escape for the UI instead of quitting.

---

## Remaining

### 7. Scene fade transitions

**10 Mahra:** short local fade-through-black when moving between
Home/Host/Lobby/Join (Phase 8, `fadeTarget_` in `client_rl/app.cpp`).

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

**10 Mahra:** the Host screen has a hotspot block, but it is a placeholder
("HOTSPOT · COMING SOON" + warning text, `px/px_ui.cpp:1240-1241,1346-1356`);
`hotspotActive()` detection exists in `net/host_address.*`.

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
  (upstream phases G/#44/#45/#49/#50): roadmap-only upstream, nothing to
  port yet. Revisit if 10 Mahra implements them.
- **Emscripten/iOS builds:** dropped upstream.
- **Expert AI (#46):** determinization/rollout research project; revisit
  once it can be measured with paired simulator matches (the runner exists
  upstream).
