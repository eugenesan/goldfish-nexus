#!/usr/bin/env bash
# Run the desktop simulator.
#
#   bash scripts/run-sim.sh                 interactive / X11 window
#   bash scripts/run-sim.sh --shots [DIR]   scripted headless screenshots
#                                           (default artifacts/build/sim-shots)
#   bash scripts/run-sim.sh --control       headless SIM_CONTROL=1 stdin mode
#
# Builds the simulator first when the binary is missing.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

BIN="$GOLDFISH_NEXUS_PIO_BUILD/sim/program"
MODE="interactive"
SHOTS_DIR=""
case "${1:-}" in
    --shots)
        MODE="shots"
        SHOTS_DIR="${2:-$GOLDFISH_NEXUS_BUILD/sim-shots}"
        [ $# -gt 0 ] && shift
        [ $# -gt 0 ] && shift
        ;;
    --control)
        MODE="control"
        shift
        ;;
    -h|--help)
        awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
        exit 0 ;;
esac

if [ ! -x "$BIN" ]; then
    bash "$ROOT/scripts/build-sim.sh"
fi

cd "$ROOT/goldfish/firmware"
case "$MODE" in
    shots)
        mkdir -p "$SHOTS_DIR"
        SIM_SHOTS="$SHOTS_DIR" "$BIN"
        count=$(find "$SHOTS_DIR" -maxdepth 1 -type f -name '*.ppm' | wc -l)
        echo "run-sim: wrote $count screenshots to $SHOTS_DIR"
        ;;
    control)
        SIM_CONTROL=1 "$BIN" "$@"
        ;;
    *)
        "$BIN" "$@"
        ;;
esac
