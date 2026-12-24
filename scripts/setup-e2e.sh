#!/usr/bin/env bash
# Create a venv with the e2e test requirements and print its python path.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

VENV="${GOLDFISH_NEXUS_E2E_VENV:-$GOLDFISH_NEXUS_DEPS/e2e-venv}"
if [ ! -x "$VENV/bin/python" ]; then
    echo "setup-e2e: creating $VENV" >&2
    python3 -m venv "$VENV"
    "$VENV/bin/python" -m pip install --quiet --upgrade pip
    "$VENV/bin/python" -m pip install --quiet -r "$ROOT/goldfish/firmware/e2e/requirements.txt"
fi
echo "$VENV/bin/python"
