#!/usr/bin/env bash
# Build the desktop simulator for an upstream-side ref in goldfish/ (for
# example upstream/master or an upstream/pr* branch) in a detached worktree
# without touching the goldfish/ submodule checkout.  The worktree is removed
# after the build; the binary stays under the target root.
#
#   bash scripts/build-upstream-sim.sh [REF] [--rebuild] [--clean]
#
# REF defaults to upstream/master.  Output:
#   $GOLDFISH_NEXUS_BUILD/sim-refs/<safe-ref>-<short>/program
# The build uses the firmware's own PlatformIO config and a persistent
# upstream libdeps cache under $GOLDFISH_NEXUS_DEPS/pio-libdeps-upstream.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

REF="upstream/master"
REBUILD=0
CLEAN=0
while [ $# -gt 0 ]; do
    case "$1" in
        --rebuild) REBUILD=1 ;;
        --clean) CLEAN=1; REBUILD=1 ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        -*) echo "build-upstream-sim: unknown argument '$1'" >&2; exit 2 ;;
        *) REF="$1" ;;
    esac
    shift
done

COMMIT="$(git -C "$ROOT/goldfish" rev-parse --verify "$REF^{commit}")" || {
    echo "build-upstream-sim: ref '$REF' not found in goldfish/ (fetch first?)" >&2
    exit 1
}
SHORT="$(git -C "$ROOT/goldfish" rev-parse --short=7 "$COMMIT")"
SAFE="$(printf '%s' "$REF" | tr -c 'A-Za-z0-9._-' '_' | sed 's/_*$//')"
OUT="$GOLDFISH_NEXUS_BUILD/sim-refs/${SAFE}-${SHORT}"
BIN="$OUT/program"
BUD="$GOLDFISH_NEXUS_BUILD/sim-refs/build-${SAFE}-${SHORT}"
LIBDEPS="$GOLDFISH_NEXUS_DEPS/pio-libdeps-upstream"

if [ "$REBUILD" = 0 ] && [ -x "$BIN" ]; then
    echo "build-upstream-sim: cached $REF ($SHORT): $BIN"
    exit 0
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

if [ "$CLEAN" = 1 ]; then
    rm -rf -- "$BUD" "$OUT"
fi

WT="$GOLDFISH_NEXUS_BUILD/sim-ref-worktree-$$"
cleanup() {
    git -C "$ROOT/goldfish" worktree remove --force "$WT" 2>/dev/null || rm -rf -- "$WT"
    git -C "$ROOT/goldfish" worktree prune 2>/dev/null || true
}
trap cleanup EXIT INT TERM

mkdir -p "$LIBDEPS" "$OUT" "$(dirname "$BUD")"
# Remove a stale worktree path from an interrupted run.
rm -rf -- "$WT"
git -C "$ROOT/goldfish" worktree add -q --detach "$WT" "$COMMIT"
echo "build-upstream-sim: ref $REF ($SHORT) -> $BIN"

export PLATFORMIO_BUILD_DIR="$BUD"
export PLATFORMIO_LIBDEPS_DIR="$LIBDEPS"
(
    cd "$WT/firmware"
    "$PIO" run -e sim
)

if [ ! -x "$BUD/sim/program" ]; then
    echo "build-upstream-sim: no simulator binary at $BUD/sim/program" >&2
    exit 1
fi
cp -f "$BUD/sim/program" "$BIN.tmp"
chmod +x "$BIN.tmp"
mv -f "$BIN.tmp" "$BIN"
echo "build-upstream-sim: $BIN"
