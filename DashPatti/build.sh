#!/usr/bin/env bash
# Builds the core, the net layer, the simulator and the unit tests.
# No raylib, no downloads - the raylib client is built with CMake.
set -euo pipefail
cd "$(dirname "$0")"

CXX="${CXX:-g++}"
FLAGS=(-std=c++17 -O2 -Wall -Wextra -I core -I . -I net -I sim -I third_party)
OUT=build
mkdir -p "$OUT"

echo "[build] core objects"
CORE_OBJS=()
for src in core/melds.cpp core/game_core.cpp core/ai.cpp core/serialize.cpp; do
    obj="$OUT/$(basename "$src" .cpp).o"
    $CXX "${FLAGS[@]}" -c "$src" -o "$obj"
    CORE_OBJS+=("$obj")
done

echo "[build] json (shared by core tests)"
JSON_OBJ="$OUT/json_lite.o"
$CXX "${FLAGS[@]}" -c net/json_lite.cpp -o "$JSON_OBJ"

echo "[build] net objects"
NET_OBJS=()
for src in net/game_room.cpp net/json_lite.cpp net/settings_store.cpp net/stats_store.cpp net/wire.cpp net/snapshot_store.cpp; do
    obj="$OUT/$(basename "$src" .cpp).o"
    $CXX "${FLAGS[@]}" -c "$src" -o "$obj"
    NET_OBJS+=("$obj")
done

echo "[build] simulator"
$CXX "${FLAGS[@]}" -pthread -I sim sim/sim_main.cpp sim/simulator.cpp "${CORE_OBJS[@]}" -o "$OUT/dashpatti_sim"

echo "[build] tests"
$CXX "${FLAGS[@]}" tests/test_main.cpp tests/test_melds.cpp "${CORE_OBJS[@]}" -o "$OUT/dashpatti_melds_tests"
$CXX "${FLAGS[@]}" tests/test_main.cpp tests/test_game_core.cpp "${CORE_OBJS[@]}" "$JSON_OBJ" -o "$OUT/dashpatti_core_tests"
$CXX "${FLAGS[@]}" tests/test_main.cpp tests/test_room.cpp tests/test_i18n.cpp tests/test_ai.cpp client_rl/client_state.cpp "${CORE_OBJS[@]}" "${NET_OBJS[@]}" \
    -o "$OUT/dashpatti_room_tests"

echo "[build] done"
ls -1 "$OUT"
