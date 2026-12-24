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
# Remotes inside goldfish/: origin = fork (pushable, branch master),
# upstream = getAlby/goldfish (fetch-only, push disabled).  Daily work:
# commit in goldfish/ on master, push to the fork, then bump the gitlink
# in the outer repo.  Rebase onto upstream/master in goldfish/ with
# normal tools (lazygit/meld).  Note: .gitmodules currently uses the
# HTTPS fork URL for this machine (no SSH keys); switch it to
# git@github.com:eugenesan/goldfish.git + `git submodule sync goldfish`
# on a machine with SSH access when pushing from there.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

FORK_URL="${GF_FORK_URL:-https://github.com/eugenesan/goldfish.git}"
UPSTREAM_URL="${GF_UPSTREAM_URL:-https://github.com/getAlby/goldfish.git}"

target="$(git rev-parse -q --verify HEAD:goldfish 2>/dev/null || true)"
if [ -z "$target" ] && [ ! -e goldfish/.git ]; then
    echo "setup-upstream: no goldfish gitlink in HEAD and no existing goldfish/ clone;" >&2
    echo "  run this after the submodule migration commit" >&2
    exit 1
fi
if [ -z "$target" ]; then
    target="$(git -C goldfish rev-parse HEAD)"
    echo "setup-upstream: no gitlink in HEAD yet (migration in progress); using checked-out $target" >&2
fi

if [ ! -e goldfish/.git ]; then
    mkdir -p .git/modules
    git clone --separate-git-dir=.git/modules/goldfish --single-branch \
        --filter=blob:none --sparse --branch master "$FORK_URL" goldfish
    git -C goldfish sparse-checkout set firmware
    if ! git -C goldfish cat-file -e "$target^{commit}" 2>/dev/null; then
        if ! git -C goldfish fetch --quiet origin "$target" 2>/dev/null; then
            # Gitlink not on the fork yet (fork push pending): re-create the
            # local commits by applying this repo's firmware patches.
            echo "setup-upstream: gitlink $target not fetchable from fork yet;" >&2
            echo "  re-applying local patches from outer history (recreated SHAs will differ until fork master is pushed)" >&2
            patches="$(mktemp -d "${TMPDIR:-/tmp}/nexus-patches.XXXXXX")"
            # Patches come from the pre-rewrite backup branch (the rewritten
            # master history no longer contains firmware/ commits).  Push
            # that branch alongside master until fork master is pushed.
            backup_ref=""
            for r in refs/heads/backup/pre-submodule-rewrite-2026-12-24 \
                     refs/remotes/origin/backup/pre-submodule-rewrite-2026-12-24; do
                if git rev-parse -q --verify "$r" >/dev/null 2>&1; then
                    backup_ref="$r"; break
                fi
            done
            [ -n "$backup_ref" ] || { echo "setup-upstream: gitlink $target unfetchable and no backup branch with pre-rewrite history found; push fork master first" >&2; exit 1; }
            # End the range before the migration commit that deleted the
            # in-tree firmware/ (its patches would empty the tree again).
            del="$(git log --format=%H --diff-filter=D -1 "$backup_ref" -- firmware/platformio.ini)"
            git format-patch --binary -o "$patches" 1bcff9d..${del}^ -- firmware/
            git -C goldfish am --3way "$patches"/*.patch
            rm -rf -- "$patches"
            # Recreate the post-migration path fix (goldfish/firmware is one
            # level deeper than the old firmware/ layout):
            if grep -q 'join(project_dir, "..")' goldfish/firmware/nexus_stack.py; then
                sed -i 's|join(project_dir, "..")|join(project_dir, "..", "..")|' goldfish/firmware/nexus_stack.py
                sed -i 's|# Sources live in ../../components|# Sources live in ../../../components|' goldfish/firmware/nexus_stack.py
                sed -i 's|-I../components/nexus5|-I../../components/nexus5|' goldfish/firmware/platformio.ini
                git -C goldfish add firmware/nexus_stack.py firmware/platformio.ini
                git -C goldfish commit -q -m "goldfish-nexus: fix component paths for goldfish/firmware layout"
            fi
        fi
    fi
    if git -C goldfish cat-file -e "$target^{commit}" 2>/dev/null; then
        git -C goldfish checkout --quiet "$target"
    fi
else
    git -C goldfish sparse-checkout set firmware
    git -C goldfish fetch --quiet --filter=blob:none origin '+refs/heads/master:refs/remotes/origin/master' || true
fi

git -C goldfish remote add upstream "$UPSTREAM_URL" 2>/dev/null ||
    git -C goldfish remote set-url upstream "$UPSTREAM_URL"
git -C goldfish config remote.upstream.pushurl DISABLED
git -C goldfish config remote.origin.fetch '+refs/heads/master:refs/remotes/origin/master'
git submodule init goldfish >/dev/null 2>&1 || true

echo "setup-upstream: goldfish submodule ready at $(git -C goldfish rev-parse --short HEAD) (gitlink $target)"
du -sh .git/modules/goldfish goldfish 2>/dev/null || true
