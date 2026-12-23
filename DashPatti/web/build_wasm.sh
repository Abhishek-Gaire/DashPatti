#!/usr/bin/env bash
# Build the single-player Instant Games bundle: wasm host + HTML shell + assets.
#
# Needs the Emscripten SDK on PATH (source /path/to/emsdk/emsdk_env.sh first)
# or EMXX pointing at em++.
set -euo pipefail
cd "$(dirname "$0")/.."            # -> DashPatti/

EMXX="${EMXX:-em++}"
if ! command -v "$EMXX" >/dev/null 2>&1; then
    echo "em++ not found: install the Emscripten SDK first (source emsdk_env.sh)" >&2
    exit 1
fi

OUT=dist/instant
mkdir -p "$OUT"

"$EMXX" -std=c++17 -O2 \
  -fexceptions \
  --no-entry \
  -I. -Icore -Inet -Iclient_rl \
  core/melds.cpp core/game_core.cpp core/ai.cpp core/serialize.cpp \
  net/game_room.cpp net/json_lite.cpp net/wire.cpp net/snapshot_store.cpp \
  net/settings_store.cpp net/stats_store.cpp \
  client_rl/client_state.cpp \
  web/wasm_host.cpp \
  -o "$OUT/game.js" \
  -sMODULARIZE=1 -sEXPORT_NAME=createHost \
  -sALLOW_MEMORY_GROWTH=1 \
  -sEXPORTED_RUNTIME_METHODS=cwrap,FS,UTF8ToString \
  -sEXPORTED_FUNCTIONS=_host_start,_host_new_match,_host_next_round,_host_send,_host_pump,_host_next,_host_state,_host_coins,_host_plan,_host_stop,_malloc,_free \
  -sFILESYSTEM=1 \
  -sENVIRONMENT=web

python3 web/make_index.py --out "$OUT/index.html"
cp web/local_socket.js web/fb.js web/fbapp-config.json "$OUT/"
cp tools/strings.json "$OUT/"       # the web client's en/ne string table
cp client_rl/assets/DejaVuSans.ttf "$OUT/"   # the native client's Latin face
rm -rf "$OUT/cards" "$OUT/sounds"    # avoid stale assets between builds
cp -R client_rl/assets/cards "$OUT/cards"
cp -R client_rl/assets/sounds "$OUT/sounds"
echo "built -> $OUT"
