#!/usr/bin/env bash
# Merge a newer upstream Goldfish firmware/ snapshot using git subtree.
#
#   bash scripts/sync-upstream.sh [--fetch] [--ref <ref>]
#
# The full upstream repo is kept as a bare mirror at
# artifacts/downloads/goldfish.git (never a working clone in the checkout).
# Each sync spawns a temporary worktree under /tmp, runs
#   git subtree split --prefix=firmware
# on the upstream ref to get the upstream firmware/ history, then updates
# firmware/ with
#   git subtree pull --prefix=firmware <bare> firmware-split
# Local modifications in firmware/ remain on our side; conflicts occur only
# where both sides changed the same lines.
#
# --fetch refreshes the bare mirror from upstream origin first.
# --ref selects an upstream ref in the bare mirror (default: master).
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

FETCH=0
REF="master"
while [ $# -gt 0 ]; do
    case "$1" in
        --fetch) FETCH=1 ;;
        --ref)
            shift
            [ -n "${1:-}" ] || { echo "sync-upstream: --ref wants a ref" >&2; exit 2; }
            REF="$1" ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        *)
            echo "sync-upstream: unknown argument '$1'" >&2; exit 2 ;;
    esac
    shift
done

if [ -n "$(git status --porcelain)" ]; then
    echo "sync-upstream: working tree is dirty; commit/stash first" >&2
    exit 1
fi

if [ "$FETCH" = "1" ]; then
    gf_upstream_fetch
else
    gf_upstream_ensure_bare
fi

wt="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-upstream.XXXXXX")"
cleanup() {
    git --git-dir="$GF_UPSTREAM_BARE" worktree remove --force "$wt" >/dev/null 2>&1 || true
    rm -rf -- "$wt"
}
trap cleanup EXIT

git --git-dir="$GF_UPSTREAM_BARE" worktree add --quiet --detach "$wt" "$REF"
up_commit="$(git -C "$wt" rev-parse HEAD)"
split="$(git -C "$wt" subtree split --prefix=firmware HEAD 2>/dev/null)"
cleanup
trap - EXIT
if [ -z "$split" ]; then
    echo "sync-upstream: git subtree split produced no commit" >&2
    exit 1
fi

git --git-dir="$GF_UPSTREAM_BARE" update-ref refs/heads/firmware-split "$split"
echo "sync-upstream: upstream $REF=$up_commit -> firmware split ${split:0:7}"
git subtree pull --prefix=firmware "$GF_UPSTREAM_BARE" firmware-split \
    -m "Merge upstream Goldfish firmware ${up_commit:0:7}"
echo "sync-upstream: merged into $(git branch --show-current)"
