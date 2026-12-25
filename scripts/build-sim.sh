#!/usr/bin/env bash
# Build the desktop simulator in artifacts/build/pio/sim/program.
#
#   bash scripts/build-sim.sh [--clean] [--pcsc] [extra pio run args...]
#
# --pcsc also links the PC/SC SeedKeeper backend (real CCID reader via
# pcscd); select it at runtime with GOLDFISH_NFC_PCSC=1.  The default
# sim build uses the in-memory virtual card (mock backend, PIN 123456).
#
# Dependencies are fetched from the pinned downloads cache on first use.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"
[ -f "$ROOT/goldfish/firmware/platformio.ini" ] || { echo "goldfish submodule not initialized; run scripts/setup-upstream.sh" >&2; exit 1; }

CLEAN=0
PIO_EXTRA=()
PCSC=0
while [ $# -gt 0 ]; do
    case "$1" in
        --clean) CLEAN=1 ;;
        --pcsc) PCSC=1 ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        *) PIO_EXTRA+=("$1") ;;
    esac
    shift
done
if [ "$PCSC" = "1" ]; then
    export GOLDFISH_NEXUS_PCSC=1
fi

if [ "$CLEAN" = "1" ]; then
    gf_clean_generated_roots
fi

if [ ! -e "$GOLDFISH_NEXUS_LVGL_DIR/lvgl.h" ] || \
   [ ! -e "$GOLDFISH_NEXUS_LIBWALLY_DIR/src/amalgamation/combined.c" ] || \
   [ ! -e "$GOLDFISH_NEXUS_MBEDTLS_HOST/lib/libmbedcrypto.a" ]; then
    bash "$ROOT/scripts/build-deps.sh"
fi

resolve_pio() {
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
}
resolve_pio

export PLATFORMIO_BUILD_DIR="$GOLDFISH_NEXUS_PIO_BUILD"
export PLATFORMIO_LIBDEPS_DIR="$GOLDFISH_NEXUS_PIO_LIBDEPS"
export GOLDFISH_NEXUS_VERSION_HEADER="$GOLDFISH_NEXUS_GENERATED_INCLUDE/version.h"

"$PIO" run -d "$ROOT/goldfish/firmware" -e sim "${PIO_EXTRA[@]}"
echo "build-sim: $PLATFORMIO_BUILD_DIR/sim/program"
