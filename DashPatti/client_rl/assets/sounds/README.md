# DashPatti sound pack

Copied from the 10 Mahra project (`10Mahra/ui/sounds`). It contains 21 sound
effects (44.1 kHz, 16-bit mono WAV) and a seamless ~27 s background-music loop
(`bgm_loop.ogg`, with `bgm_loop.wav` kept for reference). All sounds are
synthesised, so there are no samples or licences to manage.

`tools/gen_sounds.py` reads the files here and bakes them into
`client_rl/sounds.hpp`; the game itself never looks for sound files at runtime.
After editing or replacing a file here, regenerate with:

```sh
python3 tools/gen_sounds.py
```

Open `audition.html` in a browser to listen to every sound.

## DashPatti event -> sound map

| Game event | Sound |
|---|---|
| `deal` | `card_deal_1..3` (random variation) |
| `maal_set` | `trump_picked` |
| `turn_start` for seat 0 | `your_turn` |
| `card_drawn` | `card_deal_1..3` (random variation) |
| `card_discarded` | `card_play_1..3` (random variation) |
| `stock_reshuffled` | `shuffle` |
| `declared` | `trick_win` |
| `round_over` | `round_win` / `round_lose` (by winner; none on a tie) |
| `match_over` | `match_win` / `match_lose` (by winner) |
| `coins` | `ten_captured` |
| `error` | `error` |
| back / home buttons | `ui_back` |
| toggles (music, sfx, language, lobby choices) | `ui_toggle` |
| other buttons | `ui_click` |
| Music setting on | `music/bgm_loop.ogg` (looped) |

Every effect is gated by the SFX setting; music by the music setting.

The old nine synthesized keys (`click`, `deal`, `draw`, `discard`, `reshuffle`,
`declare`, `win`, `coin`, `music`) remain as aliases in the generated header,
mapped to the closest new file, so older `sound::play("...")` calls still work.
