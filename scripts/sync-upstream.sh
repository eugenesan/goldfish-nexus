#!/usr/bin/env bash
# Merge a newer upstream Goldfish firmware/ snapshot using git subtree.
#
#   bash scripts/sync-upstream.sh [--fetch] [--ref <ref>]
#
# The full upstream repo is kept as a bare mirror at
# artifacts/downloads/goldfish.git (never a working clone in the checkout).
# Each sync spawns a temporary worktree under /tmp, runs
#   git subtree split --prefix=firmware HEAD
# on the selected upstream commit to get the firmware-only history, stores
# that split commit in this project under the private ref
#   refs/goldfish-nexus/firmware-split
# (never in the mirror, whose mirror fetch/prune owns all its refs), and
# merges it into firmware/ with
#   git subtree merge --prefix=firmware <split-commit>
# Local modifications in firmware/ remain on our side; conflicts occur only
# where both sides changed the same lines.  Repeating a sync against the same
# upstream commit is a no-op and creates no new commit.
#
# --ref selects a revision to MERGE, not a version to reset to: an older
# commit or one already merged is a no-op, while a divergent/rewritten
# upstream history may conflict or be refused for review.  It is never
# force-reset and never merged with --allow-unrelated-histories.
# --fetch refreshes the bare mirror from upstream origin first.
# Requires a clean working tree, including no untracked files, and no
# unfinished merge/rebase/cherry-pick/revert operation.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

GOLDFISH_NEXUS_ENV_NO_MKDIR=1
# shellcheck source=scripts/env.sh
source "$ROOT/scripts/env.sh"

die() {
    echo "sync-upstream: $*" >&2
    exit 1
}

FETCH=0
REF="master"
while [ $# -gt 0 ]; do
    case "$1" in
        --fetch) FETCH=1 ;;
        --ref)
            shift
            [ -n "${1:-}" ] || die "--ref wants a ref"
            REF="$1" ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        *)
            die "unknown argument '$1'" ;;
    esac
    shift
done

git rev-parse --is-inside-work-tree >/dev/null 2>&1 ||
    die "$ROOT is not a Git working tree"

# Detect unfinished Git operations in this worktree (including linked
# worktrees) without assuming a .git directory layout.
for marker in MERGE_HEAD CHERRY_PICK_HEAD REVERT_HEAD; do
    marker_path="$(git rev-parse --git-path "$marker")"
    [ -e "$marker_path" ] &&
        die "unfinished Git operation ($marker at $marker_path); finish or abort it first"
done
for marker in rebase-merge rebase-apply sequencer; do
    marker_path="$(git rev-parse --git-path "$marker")"
    [ -d "$marker_path" ] &&
        die "unfinished Git operation ($marker at $marker_path); finish or abort it first"
done

if [ -n "$(git status --porcelain=v1 --untracked-files=normal)" ]; then
    die "working tree is dirty (including untracked files); commit/stash or remove them first"
fi

if [ "$FETCH" = "1" ]; then
    gf_upstream_fetch || die "upstream fetch failed; project checkout unchanged"
else
    gf_upstream_ensure_bare || die "upstream bare mirror unavailable; project checkout unchanged"
fi

wt=""
tmp_mirror_ref=""
split_ref="refs/goldfish-nexus/firmware-split"

cleanup_worktree() {
    [ -n "$wt" ] || return 0
    git --git-dir="$GF_UPSTREAM_BARE" worktree remove --force "$wt" >/dev/null 2>&1 || true
    git --git-dir="$GF_UPSTREAM_BARE" worktree prune >/dev/null 2>&1 || true
    # $wt is the directory created by our mktemp below, never a caller-owned path.
    rm -rf -- "$wt"
    wt=""
}

cleanup_all() {
    local rc=$?
    trap - EXIT INT TERM HUP
    if [ -n "$tmp_mirror_ref" ]; then
        git --git-dir="$GF_UPSTREAM_BARE" update-ref -d "$tmp_mirror_ref" >/dev/null 2>&1 || true
        tmp_mirror_ref=""
    fi
    cleanup_worktree
    exit "$rc"
}

trap cleanup_all EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

wt="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-upstream.XXXXXX")" ||
    die "cannot create temporary worktree directory"

if ! git --git-dir="$GF_UPSTREAM_BARE" worktree add --quiet --detach "$wt" "$REF"; then
    die "cannot add worktree for upstream ref '$REF' in $GF_UPSTREAM_BARE"
fi

up_commit="$(git -C "$wt" rev-parse --verify 'HEAD^{commit}')" ||
    die "upstream ref '$REF' did not resolve to a commit"
up_subject="$(git -C "$wt" log -1 --format=%s HEAD)"
echo "sync-upstream: upstream $REF=$up_commit ($up_subject)"

# Keep split errors visible and never update refs or merge after a failure.
if ! split="$(git -C "$wt" subtree split --prefix=firmware HEAD)"; then
    die "git subtree split --prefix=firmware failed for $REF ($up_commit)"
fi
split="${split//[[:space:]]/}"
if [ "${#split}" -ne 40 ] || [[ "$split" == *[!0-9a-f]* ]]; then
    die "git subtree split produced no valid commit id (got '$split') for $REF ($up_commit)"
fi
git --git-dir="$GF_UPSTREAM_BARE" cat-file -e "${split}^{commit}" 2>/dev/null ||
    die "split commit $split is missing from $GF_UPSTREAM_BARE"

# Transient bridge ref in the mirror's custom namespace; the project copies
# the commit under refs/goldfish-nexus/firmware-split and the bridge is
# removed immediately (and by the EXIT trap on failures).  A mirror
# fetch --prune may drop custom refs too, but nothing here depends on it
# surviving a fetch.
tmp_mirror_ref="refs/goldfish-nexus/tmp-split-$$"
git --git-dir="$GF_UPSTREAM_BARE" update-ref "$tmp_mirror_ref" "$split" ||
    die "cannot expose split commit $split from the mirror"
if ! git fetch --quiet --no-tags "$GF_UPSTREAM_BARE" "+$tmp_mirror_ref:$split_ref"; then
    die "fetching split commit $split into $split_ref failed"
fi
git --git-dir="$GF_UPSTREAM_BARE" update-ref -d "$tmp_mirror_ref" >/dev/null 2>&1 || true
tmp_mirror_ref=""
cleanup_worktree
git cat-file -e "${split}^{commit}" 2>/dev/null ||
    die "split commit $split was not fetched into the project object store"

echo "sync-upstream: firmware split $split stored in $split_ref"
before="$(git rev-parse HEAD)"
if git merge-base --is-ancestor "$split" HEAD; then
    echo "sync-upstream: already up to date at $(git rev-parse --short HEAD) ($split_ref)"
    exit 0
fi
if git subtree merge --prefix=firmware "$split" \
    -m "Merge upstream Goldfish firmware ${up_commit:0:7}"; then
    after="$(git rev-parse HEAD)"
    if [ "$after" = "$before" ]; then
        echo "sync-upstream: no new commit; HEAD remains $(git rev-parse --short HEAD)"
    else
        echo "sync-upstream: merged into $(git branch --show-current) at $(git rev-parse --short HEAD)"
    fi
else
    die "subtree merge failed; inspect with 'git status'. Resolve conflicts and commit, or run 'git merge --abort'. Split commit remains at $split_ref ($split)."
fi
