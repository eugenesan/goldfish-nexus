#!/usr/bin/env bash
# Initialize/update the goldfish/ submodule (our fork of getAlby/goldfish).
#
#   bash scripts/setup-upstream.sh
#
# The submodule is a blobless, single-branch (master), sparse clone
# (firmware/ only): full commit graph, blobs backfilled on demand from
# the fork remote.  Do NOT use `git clone --recurse-submodules` or
# `git submodule update --init` alone: they fetch full objects for all
# refs (~289-437 MiB) without sparse checkout.  Run this script after
# cloning the outer project instead.
#
# Prerequisite: fork `master` must be pushed (the gitlink commit must be
# fetchable from the fork); the script fails clearly if it is not.
#
# Remotes inside goldfish/: origin = fork (pushable, branch master),
# upstream = getAlby/goldfish (fetch-only, push disabled).  Daily work:
# commit in goldfish/ on master, push to the fork, then bump the gitlink
# in the outer repo.  Rebase onto upstream/master in goldfish/ with
# normal tools (lazygit/meld).  Note: .gitmodules currently uses the
# HTTPS fork URL for this machine (no SSH keys); switch it to
# git@github.com:eugenesan/goldfish.git + `git submodule sync goldfish`
# on a machine with SSH access when pushing from there.
#
# Fetch refspec note: a fresh clone is single-branch, so origin's fetch
# refspec is master-only.  If you fetch or push PR topic branches, widen it
# so origin/<pr-branch> tracking refs exist (--force-with-lease needs them;
# without it a force push fails with "stale info"):
#
#   git -C goldfish config remote.origin.fetch \
#       '+refs/heads/*:refs/remotes/origin/*'
#   git -C goldfish fetch origin
#
# This script preserves an already-widened origin fetch refspec; only a
# fresh/empty refspec is left at master-only.  The reminder below is printed
# after setup so the fix is not lost when setting up a new clone.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

FORK_URL="${GF_FORK_URL:-https://github.com/eugenesan/goldfish.git}"
UPSTREAM_URL="${GF_UPSTREAM_URL:-https://github.com/getAlby/goldfish.git}"

target="$(git rev-parse -q --verify HEAD:goldfish)" || {
    echo "setup-upstream: no goldfish gitlink in HEAD" >&2
    exit 1
}

if [ ! -e goldfish/.git ]; then
    mkdir -p .git/modules
    git clone --separate-git-dir=.git/modules/goldfish --single-branch \
        --filter=blob:none --sparse --branch master "$FORK_URL" goldfish
    git -C goldfish sparse-checkout set firmware
    if ! git -C goldfish cat-file -e "$target^{commit}" 2>/dev/null; then
        git -C goldfish fetch --quiet origin "$target" 2>/dev/null || {
            echo "setup-upstream: gitlink $target not fetchable from fork;" >&2
            echo "  push goldfish/ master to the fork first, then re-run" >&2
            exit 1
        }
    fi
    git -C goldfish checkout --quiet "$target"
else
    git -C goldfish sparse-checkout set firmware
    git -C goldfish fetch --quiet --filter=blob:none origin '+refs/heads/master:refs/remotes/origin/master' || true
fi

git -C goldfish remote add upstream "$UPSTREAM_URL" 2>/dev/null ||
    git -C goldfish remote set-url upstream "$UPSTREAM_URL"
git -C goldfish config remote.upstream.pushurl DISABLED
# A fresh --single-branch clone is master-only.  Do not clobber a refspec the
# user widened for PR branches; only seed master-only when none is configured.
if [ -z "$(git -C goldfish config --get-all remote.origin.fetch 2>/dev/null || true)" ]; then
    git -C goldfish config remote.origin.fetch '+refs/heads/master:refs/remotes/origin/master'
fi
git submodule init goldfish >/dev/null 2>&1 || true

echo "setup-upstream: goldfish submodule ready at $(git -C goldfish rev-parse --short HEAD) (gitlink $target)"
echo "setup-upstream: note: fresh clones fetch origin master-only; for PR branches run:"
echo "  git -C goldfish config remote.origin.fetch '+refs/heads/*:refs/remotes/origin/*' && git -C goldfish fetch origin"
du -sh .git/modules/goldfish goldfish 2>/dev/null || true
