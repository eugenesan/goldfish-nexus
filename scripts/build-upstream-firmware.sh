#!/usr/bin/env bash
# Build upstream Goldfish firmware for the original RP2350 Waveshare
# board from a ref in the goldfish/ fork, in a detached worktree under
# the target root.  The goldfish/ submodule checkout, its branch and
# the outer tree are never touched; the worktree is reused across runs
# (recreated when REF changes or with --clean).
#
#   bash scripts/build-upstream-firmware.sh [REF] [--env ENV] [--clean]
#
# REF defaults to upstream/pr4-unified-sighash (local PR branch);
# upstream/master and any other branch/commit in goldfish/ work too.
# Output: firmware.uf2 copied to
# $GOLDFISH_NEXUS_BUILD/goldfish-upstream-<shortref>.uf2 (+ sha256).
# Flash by copying the .uf2 onto the board's BOOT drive (BOOTSEL).
# First run downloads the Pico SDK platform/toolchain via PlatformIO
# (cached under ~/.platformio).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

REF="upstream/pr4-unified-sighash"
PIO_ENV="rp2350_touch_lcd_2"
CLEAN=0
while [ $# -gt 0 ]; do
    case "$1" in
        --env) shift; PIO_ENV="${1:-}" ;;
        --env=*) PIO_ENV="${1#*=}" ;;
        --clean) CLEAN=1 ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        -*) echo "build-upstream-firmware: unknown argument '$1'" >&2; exit 2 ;;
        *) REF="$1" ;;
    esac
    shift
done

COMMIT="$(git -C "$ROOT/goldfish" rev-parse --verify "$REF^{commit}")" || {
    echo "build-upstream-firmware: ref '$REF' not found in goldfish/ (fetch first?)" >&2
    exit 1
}
SHORT="$(git -C "$ROOT/goldfish" rev-parse --short "$COMMIT")"
WT="$GOLDFISH_NEXUS_BUILD/upstream-fw"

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
export PLATFORMIO_BUILD_DIR="$GOLDFISH_NEXUS_BUILD/upstream-pio-build"

# Detached worktree, removed again on exit (it is registered in the
# goldfish/.git worktree metadata; leaving it behind looks like a ghost
# submodule).  --clean only forces a fresh kernel/build dir.
cleanup() {
    git -C "$ROOT/goldfish" worktree remove --force "$WT" 2>/dev/null || rm -rf -- "$WT"
    git -C "$ROOT/goldfish" worktree prune 2>/dev/null || true
}
trap cleanup EXIT
current=""
if [ -d "$WT/.git" ] || [ -f "$WT/.git" ]; then
    current="$(git -C "$WT" rev-parse HEAD 2>/dev/null || true)"
fi
if [ "$CLEAN" = "1" ] || [ "$current" != "$COMMIT" ]; then
    cleanup
    git -C "$ROOT/goldfish" worktree add -q --detach "$WT" "$COMMIT"
fi
echo "build-upstream-firmware: ref $REF ($SHORT) worktree $WT"

(cd "$WT/firmware" && "$PIO" run -e "$PIO_ENV")

UF2="$PLATFORMIO_BUILD_DIR/$PIO_ENV/firmware.uf2"
[ -f "$UF2" ] || { echo "build-upstream-firmware: no firmware at $UF2" >&2; exit 1; }
OUT="$GOLDFISH_NEXUS_BUILD/goldfish-upstream-$SHORT.uf2"
cp -f "$UF2" "$OUT"
echo "build-upstream-firmware: $OUT"
sha256sum "$OUT"
