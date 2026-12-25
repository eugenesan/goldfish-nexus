#!/usr/bin/env bash
# Run the Goldfish host unit tests (pio test -e test) with pinned deps.
#
#   bash scripts/run-tests.sh [extra pio test args...]
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"
[ -f "$ROOT/goldfish/firmware/platformio.ini" ] || { echo "goldfish submodule not initialized; run scripts/setup-upstream.sh" >&2; exit 1; }

if [ ! -e "$GOLDFISH_NEXUS_LVGL_DIR/lvgl.h" ] || \
   [ ! -e "$GOLDFISH_NEXUS_LIBWALLY_DIR/src/amalgamation/combined.c" ] || \
   [ ! -e "$GOLDFISH_NEXUS_MBEDTLS_HOST/lib/libmbedcrypto.a" ]; then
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

# SeedKeeper host tests (kern-nexus port): mbedTLS-only mock transport suite.
# The secure-channel suite runs under PlatformIO below (it links libwally).
echo "Running SeedKeeper applet/flow host tests..."
make -C "$ROOT/components/seedkeeper/test" \
    GOLDFISH_NEXUS_TMP="$GOLDFISH_NEXUS_TMP" \
    GOLDFISH_NEXUS_DEPS="$GOLDFISH_NEXUS_DEPS" \
    GOLDFISH_NEXUS_TESTS="$GOLDFISH_NEXUS_TESTS" \
    MBEDTLS_HOST_ROOT="$GOLDFISH_NEXUS_MBEDTLS_HOST" test

echo "Running Nexus 5 device-verify (GPT validation) host tests..."
make -C "$ROOT/components/nexus5/test" \
    GOLDFISH_NEXUS_TMP="$GOLDFISH_NEXUS_TMP" \
    GOLDFISH_NEXUS_DEPS="$GOLDFISH_NEXUS_DEPS" \
    GOLDFISH_NEXUS_TESTS="$GOLDFISH_NEXUS_TESTS" \
    MBEDTLS_HOST_ROOT="$GOLDFISH_NEXUS_MBEDTLS_HOST" \
    LIBWALLY_ROOT="$GOLDFISH_NEXUS_LIBWALLY_DIR" test

export PLATFORMIO_BUILD_DIR="$GOLDFISH_NEXUS_PIO_BUILD"
export PLATFORMIO_LIBDEPS_DIR="$GOLDFISH_NEXUS_PIO_LIBDEPS"
export GOLDFISH_NEXUS_VERSION_HEADER="$GOLDFISH_NEXUS_GENERATED_INCLUDE/version.h"

"$PIO" test -d "$ROOT/goldfish/firmware" -e test "$@"
