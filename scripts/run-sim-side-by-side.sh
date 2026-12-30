#!/usr/bin/env bash
# Run two interactive simulator windows side by side on X11 for before/after
# screenshots.  Defaults: BEFORE = upstream/master, AFTER = goldfish master
# (the current outer/goldfish checkout).  Any ref in goldfish/ can be used;
# fork-master refs use scripts/build-sim.sh, upstream/PR refs use
# scripts/build-upstream-sim.sh.
#
#   bash scripts/run-sim-side-by-side.sh [BEFORE] [AFTER]
#   bash scripts/run-sim-side-by-side.sh --before REF --after REF
#        [--rebuild] [--no-build] [--no-place] [--build-only]
#
# The windows are titled with their ref/commit and placed side by side when
# xdotool is available (and DISPLAY works).  Ctrl-C or closing both windows
# ends both simulator processes.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

BEFORE_REF="upstream/master"
AFTER_REF="master"
REBUILD=0
NO_BUILD=0
NO_PLACE=0
BUILD_ONLY=0
while [ $# -gt 0 ]; do
    case "$1" in
        --before) shift; BEFORE_REF="${1:-}" ;;
        --before=*) BEFORE_REF="${1#*=}" ;;
        --after) shift; AFTER_REF="${1:-}" ;;
        --after=*) AFTER_REF="${1#*=}" ;;
        --rebuild) REBUILD=1 ;;
        --no-build) NO_BUILD=1 ;;
        --no-place) NO_PLACE=1 ;;
        --build-only) BUILD_ONLY=1 ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        -*) echo "run-sim-side-by-side: unknown argument '$1'" >&2; exit 2 ;;
        *)
            if [ "$BEFORE_REF" = "upstream/master" ] && [ "$AFTER_REF" = "master" ]; then
                BEFORE_REF="$1"
            else
                AFTER_REF="$1"
            fi
            ;;
    esac
    shift
done

MASTER_COMMIT="$(git -C "$ROOT/goldfish" rev-parse master)"

ref_commit() {
    git -C "$ROOT/goldfish" rev-parse --verify "$1^{commit}" 2>/dev/null || {
        echo "run-sim-side-by-side: ref '$1' not found in goldfish/" >&2
        exit 1
    }
}

resolve_and_build() {
    local side="$1" ref="$2" commit short safe bin
    commit="$(ref_commit "$ref")"
    short="$(git -C "$ROOT/goldfish" rev-parse --short=7 "$commit")"
    if [ "$commit" = "$MASTER_COMMIT" ]; then
        if [ "$NO_BUILD" = 0 ] && { [ "$REBUILD" = 1 ] || [ ! -x "$GOLDFISH_NEXUS_PIO_BUILD/sim/program" ]; }; then
            bash "$ROOT/scripts/build-sim.sh" >&2
        fi
        bin="$GOLDFISH_NEXUS_PIO_BUILD/sim/program"
    else
        safe="$(printf '%s' "$ref" | tr -c 'A-Za-z0-9._-' '_' | sed 's/_*$//')"
        bin="$GOLDFISH_NEXUS_BUILD/sim-refs/${safe}-${short}/program"
        if [ "$NO_BUILD" = 0 ]; then
            if [ "$REBUILD" = 1 ]; then
                bash "$ROOT/scripts/build-upstream-sim.sh" --rebuild "$ref" >&2
            else
                bash "$ROOT/scripts/build-upstream-sim.sh" "$ref" >&2
            fi
        fi
    fi
    [ -x "$bin" ] || { echo "run-sim-side-by-side: simulator binary not found for $side $ref: $bin" >&2; exit 1; }
    printf '%s\t%s\t%s\n' "$ref" "$short" "$bin"
}

IFS=$'\t' read -r BEFORE_REF BEFORE_SHORT BEFORE_BIN < <(resolve_and_build before "$BEFORE_REF")
IFS=$'\t' read -r AFTER_REF AFTER_SHORT AFTER_BIN < <(resolve_and_build after "$AFTER_REF")
BEFORE_LABEL="BEFORE: $BEFORE_REF ($BEFORE_SHORT)"
AFTER_LABEL="AFTER: $AFTER_REF ($AFTER_SHORT)"

if [ "$BUILD_ONLY" = 1 ]; then
    echo "before: $BEFORE_LABEL"
    echo "  $BEFORE_BIN"
    echo "after:  $AFTER_LABEL"
    echo "  $AFTER_BIN"
    exit 0
fi

if [ -z "${DISPLAY:-}" ]; then
    echo "run-sim-side-by-side: DISPLAY is not set; run from an X11 session or export DISPLAY (e.g. :50)" >&2
    exit 2
fi

find_windows() {
    command -v xdotool >/dev/null 2>&1 || return 0
    timeout 2 xdotool search --onlyvisible --name 'RP2350 signer' 2>/dev/null || true
}

wait_new_window() {
    local before_ids="$1" now new i
    command -v xdotool >/dev/null 2>&1 || return 0
    for i in $(seq 1 50); do
        now="$(find_windows)"
        new="$(comm -13 <(printf '%s\n' "$before_ids" | sort -u) <(printf '%s\n' "$now" | sort -u) | head -n1 || true)"
        if [ -n "$new" ]; then
            printf '%s\n' "$new"
            return 0
        fi
        sleep 0.1
    done
    return 0
}

# Both binaries resolve relative assets (sim/samples, sim/camera.png) against
# the firmware dir, same as scripts/run-sim.sh.
FW="$ROOT/goldfish/firmware"
cd "$FW"

BEFORE_IDS="$(find_windows)"
"$BEFORE_BIN" >/tmp/goldfish-sim-before.log 2>&1 &
PID1=$!
WIN1="$(wait_new_window "$BEFORE_IDS")"
sleep 0.2
AFTER_IDS="$(find_windows)"
"$AFTER_BIN" >/tmp/goldfish-sim-after.log 2>&1 &
PID2=$!
WIN2="$(wait_new_window "$AFTER_IDS")"

cleanup() {
    kill "$PID1" "$PID2" 2>/dev/null || true
    wait "$PID1" "$PID2" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

if [ "$NO_PLACE" = 0 ] && [ -n "$WIN1" ] && [ -n "$WIN2" ] && command -v xdotool >/dev/null 2>&1; then
    timeout 2 xdotool set_window --name "$BEFORE_LABEL" "$WIN1" 2>/dev/null || true
    timeout 2 xdotool set_window --name "$AFTER_LABEL" "$WIN2" 2>/dev/null || true
    GEOM="$(timeout 2 xdotool getdisplaygeometry 2>/dev/null || true)"
    if [ -n "$GEOM" ]; then
        read -r SW SH <<< "$GEOM"
        read -r W1 H1 <<< "$(timeout 2 xdotool getwindowgeometry --shell "$WIN1" 2>/dev/null | awk -F= '/^WIDTH=/{w=$2} /^HEIGHT=/{h=$2} END{print w" "h}')"
        read -r W2 H2 <<< "$(timeout 2 xdotool getwindowgeometry --shell "$WIN2" 2>/dev/null | awk -F= '/^WIDTH=/{w=$2} /^HEIGHT=/{h=$2} END{print w" "h}')"
        W1=${W1:-240}; H1=${H1:-320}; W2=${W2:-240}; H2=${H2:-320}
        GAP=24
        X0=$(( (SW - (W1 + W2 + GAP)) / 2 )); [ "$X0" -lt 0 ] && X0=0
        Y1=$(( (SH - H1) / 2 )); [ "$Y1" -lt 0 ] && Y1=0
        Y2=$(( (SH - H2) / 2 )); [ "$Y2" -lt 0 ] && Y2=0
        timeout 2 xdotool windowmove "$WIN1" "$X0" "$Y1" 2>/dev/null || true
        timeout 2 xdotool windowmove "$WIN2" "$((X0 + W1 + GAP))" "$Y2" 2>/dev/null || true
    fi
fi

echo "Side-by-side simulators running:"
echo "  left/before: $BEFORE_LABEL"
echo "  right/after: $AFTER_LABEL"
echo "close both windows or Ctrl-C to stop."
wait "$PID1" "$PID2" 2>/dev/null || true
