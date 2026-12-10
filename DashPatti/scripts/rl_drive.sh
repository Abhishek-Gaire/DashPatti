#!/usr/bin/env bash
# scripts/rl_drive.sh — drive the native raylib client inside a private X display.
#
#   source scripts/rl_drive.sh
#   rl_start && rl_launch && sleep 2 && rl_shot && rl_events && rl_stop
#
# Why a private display: the dev machine runs KDE on Wayland, where xdotool
# cannot reach native windows and would take over the real mouse. Xvfb gives the
# agent its own invisible X11 screen. With no window manager the client window
# sits at 0,0, so screenshot pixels == click coordinates (use RL_W=1280 RL_H=720
# so they also equal the 1280x720 design space).
#
# Status: written from reading the client sources; not yet run end to end.

RL_ROOT=${RL_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
RL_BIN=${RL_BIN:-$RL_ROOT/build-rl/dashpatti_rl_client}
RL_DISPLAY=${RL_DISPLAY:-:99}
RL_W=${RL_W:-1280}
RL_H=${RL_H:-720}
RL_RUN=${RL_RUN:-/tmp/rl_run}          # scratch dir: logs, screenshots, snapshot/stats/settings json
RL_LOG=$RL_RUN/client.log              # stderr of the client (--verbose: "SEND {json}" / "EV <type>")

_x() { DISPLAY=$RL_DISPLAY "$@"; }

rl_start() {
  mkdir -p "$RL_RUN"
  # The client resolves fonts/textures relative to cwd (app.cpp:140-150), but
  # rl_launch runs from this scratch dir to keep JSON dumps out of the repo.
  # Mirror the repo's client_rl tree here so initFonts() finds the faces —
  # otherwise g_faces stays empty and px::shape() asserts on g_faces[fi].
  ln -sfn "$RL_ROOT/client_rl" "$RL_RUN/client_rl"
  ln -sfn "$RL_ROOT/tools" "$RL_RUN/tools"
  # assets/icons/window_icon_256.png is loaded by app.cpp after InitWindow.
  ln -sfn "$RL_ROOT/assets" "$RL_RUN/assets"
  Xvfb "$RL_DISPLAY" -screen 0 "${RL_W}x${RL_H}x24" +extension GLX +render -noreset \
      >"$RL_RUN/xvfb.log" 2>&1 &
  echo $! >"$RL_RUN/xvfb.pid"
  local i
  for i in $(seq 20); do _x xdpyinfo >/dev/null 2>&1 && return 0; sleep 0.25; done
  echo "Xvfb did not start; see $RL_RUN/xvfb.log" >&2
  return 1
}

# rl_launch [extra client args]   (default is solo play: --local, AI on the other seats)
rl_launch() {
  [ -x "$RL_BIN" ] || { echo "missing $RL_BIN (build the raylib client first)" >&2; return 1; }
  : >"$RL_LOG"
  # run from the scratch dir so snapshot.json / stats.json / settings.json never land in the repo
  ( cd "$RL_RUN" && exec env -u WAYLAND_DISPLAY XDG_SESSION_TYPE=x11 \
      DISPLAY="$RL_DISPLAY" LIBGL_ALWAYS_SOFTWARE=1 \
      "$RL_BIN" --local --verbose "$@" \
      >>"$RL_LOG" 2>&1 ) &
  echo $! >"$RL_RUN/client.pid"
  local i
  for i in $(seq 60); do
    # Xvfb has no window manager to focus new windows automatically; GLFW does
    # not receive keyboard or mouse input until the client window has focus.
    _x xdotool search --name "DashPatti" windowfocus --sync >/dev/null 2>&1 && return 0
    sleep 0.5
  done
  echo "client window never appeared; log tail:" >&2
  tail -20 "$RL_LOG" >&2
  return 1
}

rl_shot()   {
  local out="${1:-$RL_RUN/frame.png}"
  case "$out" in *.*) ;; *) out="$out.png" ;; esac
  _x ffmpeg -loglevel error -f x11grab -video_size "${RL_W}x${RL_H}" -i "$RL_DISPLAY" \
      -frames:v 1 -y "$out"
}
# Hold the button across a few rendered frames: PointerTracker derives "pressed"
# from the down transition between samples, so an instant click 1 can be missed.
rl_click()  { _x xdotool mousemove "$1" "$2"; sleep 0.15; _x xdotool mousedown 1; sleep 0.12; _x xdotool mouseup 1; }   # pixels from top-left
rl_key()    { _x xdotool key "$@"; }
rl_win()    { _x xdotool getwindowgeometry "$(_x xdotool search --name 'DashPatti' | head -1)"; }
rl_ocr()    { rl_shot "$RL_RUN/ocr.png" && tesseract "$RL_RUN/ocr.png" - 2>/dev/null; }
rl_events() { grep -E '^(EV|CMD) ' "$RL_LOG" | tail -"${1:-20}"; }
rl_count()  { grep -c "^EV $1" "$RL_LOG"; }

# Pass/fail from the event log, not from pixels.
rl_verify() {
  local bad=0 t n
  for t in deal maal_set card_drawn card_discarded round_over; do
    n=$(rl_count "$t"); printf '%-16s %s\n' "$t" "$n"
    [ "$n" -gt 0 ] || bad=1
  done
  printf '%-16s %s\n' "discard sent" "$(grep -c '^CMD discard' "$RL_LOG")"
  if grep -E '^EV error|Assertion|Segmentation|terminate called' "$RL_LOG"; then bad=1; fi
  if [ "$bad" = 0 ]; then echo PASS; else echo FAIL; fi
  return "$bad"
}

rl_stop() {
  kill $(cat "$RL_RUN/client.pid" "$RL_RUN/xvfb.pid" 2>/dev/null) 2>/dev/null
  # Anchor the fallback at the process name: an unanchored -f pattern also
  # matches the calling shell when its command line mentions the display
  # (e.g. "pgrep -af 'Xvfb :99'"), so rl_stop would SIGTERM its own caller.
  pkill -f "^Xvfb $RL_DISPLAY" 2>/dev/null
  return 0
}
