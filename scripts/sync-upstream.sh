#!/usr/bin/env bash
# Import a newer upstream Goldfish firmware snapshot as vendor/goldfish and
# optionally merge it into the current branch.
#
#   bash scripts/sync-upstream.sh [--merge] [upstream-ref]
#
# Default upstream-ref: refs/remotes/upstream/master.
# Refresh that ref first, for example:
#   git fetch upstream master:refs/remotes/upstream/master
# or from the local reference clone:
#   git -C goldfish fetch origin master
#   git fetch ./goldfish master:refs/remotes/upstream/master
#
# vendor/goldfish holds only the upstream firmware/ subtree at the same path
# as our tree.  The first sync was merged with `-s ours` so that future
# merges are ordinary 3-way merges against the previous upstream snapshot:
# local goldfish-nexus deviations/port commits are "ours", upstream changes
# are "theirs", and conflicts only occur where both touched the same lines.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

MERGE=0
REF=""
while [ $# -gt 0 ]; do
    case "$1" in
        --merge) MERGE=1 ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        -*)
            echo "sync-upstream: unknown argument '$1'" >&2; exit 2 ;;
        *)
            if [ -n "$REF" ]; then echo "sync-upstream: too many arguments" >&2; exit 2; fi
            REF="$1" ;;
    esac
    shift
done
REF="${REF:-refs/remotes/upstream/master}"

if ! git rev-parse --verify "$REF^{commit}" >/dev/null 2>&1; then
    echo "sync-upstream: ref '$REF' not found; fetch upstream first (see header)" >&2
    exit 1
fi
up_commit="$(git rev-parse "$REF^{commit}")"
fw_tree="$(git rev-parse "$up_commit:firmware")"

if git show-ref --verify --quiet refs/heads/vendor/goldfish; then
    cur_tree="$(git rev-parse vendor/goldfish:firmware)"
    if [ "$cur_tree" = "$fw_tree" ]; then
        echo "sync-upstream: vendor/goldfish already has $REF (${up_commit:0:7})"
        exit 0
    fi
    parent="$(git rev-parse vendor/goldfish)"
else
    parent=""
fi

tmpidx="$(mktemp)"
trap 'rm -f "$tmpidx"' EXIT
GIT_INDEX_FILE="$tmpidx" git read-tree --empty
GIT_INDEX_FILE="$tmpidx" git read-tree --prefix=firmware/ "$fw_tree"
root_tree="$(GIT_INDEX_FILE="$tmpidx" git write-tree)"

subj="$(git log -1 --format=%s "$up_commit")"
msg="$(printf 'vendor: goldfish %s (upstream firmware subtree)\n\nSource: https://github.com/getAlby/goldfish.git\nUpstream commit: %s\nUpstream subject: %s\n' "${up_commit:0:7}" "$up_commit" "$subj")"
if [ -n "$parent" ]; then
    vendor_commit="$(printf '%s\n' "$msg" | git commit-tree "$root_tree" -p "$parent")"
else
    vendor_commit="$(printf '%s\n' "$msg" | git commit-tree "$root_tree")"
fi
git branch -f vendor/goldfish "$vendor_commit"
echo "sync-upstream: vendor/goldfish -> ${vendor_commit:0:7} (upstream ${up_commit:0:7})"

if [ "$MERGE" = "1" ]; then
    if [ -n "$(git status --porcelain)" ]; then
        echo "sync-upstream: working tree is dirty; commit/stash before --merge" >&2
        exit 1
    fi
    git merge --no-edit vendor/goldfish
    echo "sync-upstream: merged vendor/goldfish into $(git branch --show-current)"
else
    echo "sync-upstream: inspect with 'git diff HEAD vendor/goldfish' then 'git merge vendor/goldfish'"
fi
