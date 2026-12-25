#!/usr/bin/env bash
# Build the Dove companion desktop app (Tauri) from a temporary sparse
# checkout of our goldfish fork (companion/ only), without touching the
# goldfish/ submodule checkout.
#
#   bash scripts/build-companion.sh [--release] [--clean]
#
# Checkout: $GOLDFISH_NEXUS_BUILD/companion-src (sparse companion/,
# cloned from the fork URL in .gitmodules, checked out at the outer
# repo's goldfish gitlink commit; reused and refreshed on re-runs).
# Target dir: $CARGO_TARGET_DIR or
# $GOLDFISH_NEXUS_BUILD/companion-target.  Tauri builds are multi-GB:
# a disk-backed GOLDFISH_NEXUS_TMP or CARGO_TARGET_DIR on disk is
# recommended over a small tmpfs.
# Binary: <target>/<profile>/goldfish-companion (debug unless --release).
#
# Prereqs: cargo; on Linux also libwebkit2gtk-4.1-dev, libgtk-3-dev
# and libclang (bindgen generates the V4L2 camera bindings;
# LIBCLANG_PATH is auto-detected from /usr/lib/llvm-*/lib when unset).
# Env: GF_FORK_URL (default: .gitmodules url), GF_COMPANION_SRC
# (use an existing checkout instead of cloning), CARGO_TARGET_DIR.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

PROFILE=debug
RELEASE_FLAG=""
CLEAN=0
while [ $# -gt 0 ]; do
    case "$1" in
        --release) PROFILE=release; RELEASE_FLAG="--release" ;;
        --clean) CLEAN=1 ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        *) echo "build-companion: unknown argument '$1'" >&2; exit 2 ;;
    esac
    shift
done

command -v cargo >/dev/null 2>&1 || {
    echo "build-companion: cargo not found (install Rust from https://rustup.rs)" >&2
    exit 1
}
for pkg in webkit2gtk-4.1 gtk+-3.0; do
    pkg-config --exists "$pkg" 2>/dev/null || {
        echo "build-companion: missing pkg-config package '$pkg'" >&2
        echo "  install e.g.: sudo apt install libwebkit2gtk-4.1-dev libgtk-3-dev libclang-dev" >&2
        exit 1
    }
done
if [ -z "${LIBCLANG_PATH:-}" ]; then
    for d in /usr/lib/llvm-*/lib; do
        if [ -e "$d/libclang.so" ] || ls "$d"/libclang.so.* >/dev/null 2>&1; then
            export LIBCLANG_PATH="$d"
            break
        fi
    done
fi

FORK_URL="${GF_FORK_URL:-$(git config -f .gitmodules submodule.goldfish.url 2>/dev/null || echo https://github.com/eugenesan/goldfish.git)}"
TARGET_COMMIT="$(git rev-parse HEAD:goldfish)"
SRC="${GF_COMPANION_SRC:-$GOLDFISH_NEXUS_BUILD/companion-src}"
CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$GOLDFISH_NEXUS_BUILD/companion-target}"
export CARGO_TARGET_DIR

if [ -z "${GF_COMPANION_SRC:-}" ]; then
    if [ ! -d "$SRC/.git" ]; then
        echo "build-companion: sparse-cloning $FORK_URL (companion/ only) -> $SRC"
        rm -rf -- "$SRC"
        git clone -q --filter=blob:none --sparse --single-branch \
            --branch master "$FORK_URL" "$SRC"
        git -C "$SRC" sparse-checkout set companion
    else
        git -C "$SRC" fetch -q --filter=blob:none origin master "$TARGET_COMMIT" 2>/dev/null || \
            git -C "$SRC" fetch -q --filter=blob:none origin master
    fi
    git -C "$SRC" checkout -q "$TARGET_COMMIT" 2>/dev/null || {
        git -C "$SRC" fetch -q --filter=blob:none origin "$TARGET_COMMIT"
        git -C "$SRC" checkout -q "$TARGET_COMMIT"
    }
fi
# Accept either the repo checkout root (companion/src-tauri) or the
# companion directory itself (src-tauri).
if [ -f "$SRC/src-tauri/Cargo.toml" ]; then
    COMPANION_DIR="$SRC"
elif [ -f "$SRC/companion/src-tauri/Cargo.toml" ]; then
    COMPANION_DIR="$SRC/companion"
else
    echo "build-companion: no companion checkout at $SRC (set GF_COMPANION_SRC)" >&2
    exit 1
fi
echo "build-companion: source $COMPANION_DIR @ $(git -C "$COMPANION_DIR" rev-parse --short HEAD)"

if [ "$CLEAN" = "1" ]; then
    echo "build-companion: removing $CARGO_TARGET_DIR"
    rm -rf -- "$CARGO_TARGET_DIR"
fi

(cd "$COMPANION_DIR/src-tauri" && cargo build $RELEASE_FLAG)

BIN="$CARGO_TARGET_DIR/$PROFILE/goldfish-companion"
[ -x "$BIN" ] || { echo "build-companion: expected binary missing at $BIN" >&2; exit 1; }
echo "build-companion: $BIN"
sha256sum "$BIN"
