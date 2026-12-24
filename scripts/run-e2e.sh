#!/usr/bin/env bash
# Run the simulator end-to-end pytest suite against the project sim build.
#
#   bash scripts/run-e2e.sh [pytest args...]
#
# Uses PYTHON (default: python3); install firmware/e2e/requirements.txt in
# that interpreter first (or use scripts/setup-e2e.sh); submodule: scripts/setup-upstream.sh.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

BIN="$GOLDFISH_NEXUS_PIO_BUILD/sim/program"
if [ ! -x "$BIN" ]; then
    bash "$ROOT/scripts/build-sim.sh"
fi
export GOLDFISH_NEXUS_SIM_BINARY="$BIN"
PY="${PYTHON:-python3}"
exec "$PY" -m pytest "$ROOT/goldfish/firmware/e2e" "$@"
