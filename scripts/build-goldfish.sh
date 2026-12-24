#!/usr/bin/env bash
# Cross-build the goldfish-nexus ARM binary for the LG Nexus 5.
#
#   bash scripts/build-goldfish.sh [--dev|--release] [--clean] [--out FILE]
#
# Target kernel is Linux 7.3 only (LTS, supported until end of 2028), using
# the mainline V4L2 camd camera backend.  --dev (default) enables the bare
# serial shell; --release disables it.  The resulting static ARM binary is
# copied to $GOLDFISH_NEXUS_BUILD/goldfish-nexus-<variant>-7.3 and printed.
# Env: GOLDFISH_NEXUS_* roots, JOBS, CCACHE_DISABLE.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

usage() { awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"; }

VARIANT=dev
CLEAN=0
OUT=""
while [ $# -gt 0 ]; do
    case "$1" in
        --dev) VARIANT=dev ;;
        --release) VARIANT=release ;;
        --clean) CLEAN=1 ;;
        --out) shift; OUT="${1:-}" ;;
        --out=*) OUT="${1#*=}" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "build-goldfish: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

KERNEL_KIND="7.3"
BUILD_DIR="$GOLDFISH_NEXUS_BUILD/gf-7.3-$VARIANT"
OUT="${OUT:-$GOLDFISH_NEXUS_BUILD/goldfish-nexus-$VARIANT-7.3}"

if [ "$CLEAN" = "1" ]; then
    gf_clean_target "$BUILD_DIR" "$OUT"
fi

# Ensure pinned dependencies are extracted/installed (idempotent).
bash "$ROOT/scripts/build-deps.sh" >/dev/null

SHELL_OPT=ON
[ "$VARIANT" = "release" ] && SHELL_OPT=OFF
CMAKE_ARGS=(
    -S components/goldfish -B "$BUILD_DIR"
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/components/nexus5/toolchain-armhf.cmake"
    -DCMAKE_BUILD_TYPE=Release
    -DGOLDFISH_BARE_INIT=ON
    -DGOLDFISH_BARE_SHELL="$SHELL_OPT"
)
cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD_DIR" -j"${JOBS:-$(nproc)}"
cp -f "$BUILD_DIR/goldfish-nexus" "$OUT"
cp -f "$BUILD_DIR/reboot-bootloader" "$GOLDFISH_NEXUS_BUILD/reboot-bootloader" 2>/dev/null || true
file "$OUT" | grep -q 'statically linked' || {
    echo "!! $OUT is not statically linked:" >&2; file "$OUT" >&2; exit 1; }
echo "goldfish: $OUT ($(stat -c %s "$OUT") bytes)"
