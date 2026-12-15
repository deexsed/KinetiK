#!/usr/bin/env bash
# Invoked by measure.ps1 in a disposable container with two read-only inputs.
set -euo pipefail
export KINETIK_TICK_SAMPLES=1
/bin-load/kinetik-game-server --map /map/linux-server.kpak --lineup /map/lineup.json \
    --listen-test 0.0.0.0:29999 --result-db result.sqlite --tdm 365,1000,2 &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
until [[ -f drivers ]]; do kill -0 "$server"; sleep 0.05; done
pids=()
# The Windows client occupies even seat 16, leaving all eight gate drivers active.
for seat in {1..15}; do
    /bin-load/kinetik-load-client /map 127.0.0.1:29999 "$seat" start > "seat-$seat.log" 2>&1 &
    pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
until [[ -f stop ]]; do kill -0 "$server"; sleep 0.1; done
kill -TERM "$server"
wait "$server"
trap - EXIT
/bin-load/kinetik-game-server --pending-result result.sqlite > result.json
