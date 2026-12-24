#!/usr/bin/env bash
# Create the pinned PlatformIO virtualenv from scripts/setup-pio.requirements
# (hash-checked).  Wrapper scripts call this automatically when no pio is
# found, unless GOLDFISH_NEXUS_PIO_BIN points at an existing one.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

VENV="$GOLDFISH_NEXUS_PIO_VENV"
if [ ! -x "$VENV/bin/pio" ]; then
    echo "setup-pio: creating $VENV"
    python3 -m venv "$VENV"
    "$VENV/bin/python" -m pip install --quiet --upgrade pip
    "$VENV/bin/python" -m pip install --quiet --require-hashes \
        -r "$ROOT/scripts/setup-pio.requirements"
fi
"$VENV/bin/pio" --version
