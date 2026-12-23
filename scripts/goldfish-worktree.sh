#!/usr/bin/env bash
# Spawn a temporary full-upstream reference worktree in /tmp from the bare
# mirror artifacts/downloads/goldfish.git.
#
#   bash scripts/goldfish-worktree.sh [ref]         create; prints the path
#   bash scripts/goldfish-worktree.sh --remove DIR  remove a worktree
#
# The bare mirror holds the complete upstream tree and history; worktrees
# are disposable and live under /tmp.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

if [ "${1:-}" = "--remove" ]; then
    dir="${2:-}"
    [ -n "$dir" ] || { echo "goldfish-worktree: --remove wants a directory" >&2; exit 2; }
    git --git-dir="$GF_UPSTREAM_BARE" worktree remove --force "$dir"
    echo "removed $dir"
    exit 0
fi
case "${1:-}" in
    -h|--help)
        awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
        exit 0 ;;
esac

gf_upstream_ensure_bare
ref="${1:-master}"
dir="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-upstream.XXXXXX")"
git --git-dir="$GF_UPSTREAM_BARE" worktree add --quiet --detach "$dir" "$ref"
echo "$dir"
echo "goldfish-worktree: remove with: bash scripts/goldfish-worktree.sh --remove $dir" >&2
