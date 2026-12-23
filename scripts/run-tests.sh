#!/usr/bin/env bash
# Run the Goldfish host unit tests (pio test -e test) with pinned deps.
#
#   bash scripts/run-tests.sh [extra pio test args...]
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

if [ ! -e "$GOLDFISH_NEXUS_LVGL_DIR/lvgl.h" ] || \
   [ ! -e "$GOLDFISH_NEXUS_LIBWALLY_DIR/src/amalgamation/combined.c" ]; then
    bash "$ROOT/scripts/build-deps.sh"
fi

if [ -n "${GOLDFISH_NEXUS_PIO_BIN:-}" ]; then
    PIO="$GOLDFISH_NEXUS_PIO_BIN"
elif command -v pio >/dev/null 2>&1; then
    PIO="$(command -v pio)"
elif [ -x "$GOLDFISH_NEXUS_PIO_VENV/bin/pio" ]; then
    PIO="$GOLDFISH_NEXUS_PIO_VENV/bin/pio"
else
    bash "$ROOT/scripts/setup-pio.sh" >&2
    PIO="$GOLDFISH_NEXUS_PIO_VENV/bin/pio"
fi

export PLATFORMIO_BUILD_DIR="$GOLDFISH_NEXUS_PIO_BUILD"
export PLATFORMIO_LIBDEPS_DIR="$GOLDFISH_NEXUS_PIO_LIBDEPS"
export GOLDFISH_NEXUS_VERSION_HEADER="$GOLDFISH_NEXUS_GENERATED_INCLUDE/version.h"

"$PIO" test -d "$ROOT/firmware" -e test "$@"
