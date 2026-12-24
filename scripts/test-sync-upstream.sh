#!/usr/bin/env bash
# Disposable-fixture regression tests for scripts/sync-upstream.sh.
# Creates synthetic upstream/bare/project repos under a mktemp directory and
# never touches artifacts/downloads/goldfish.git or the real checkout.
set -euo pipefail

SRC_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-sync-test.XXXXXX")"
cleanup() { rm -rf -- "$WORK"; }
trap cleanup EXIT

export GIT_AUTHOR_NAME=SyncTest GIT_AUTHOR_EMAIL=sync@test
export GIT_COMMITTER_NAME=SyncTest GIT_COMMITTER_EMAIL=sync@test
export TMPDIR="$WORK/tmp"
mkdir -p "$TMPDIR"
export GOLDFISH_NEXUS_TMP="$WORK/gf-build"
export GOLDFISH_NEXUS_ENV_NO_MKDIR=1

UP="$WORK/upstream"
BARE="$WORK/bare.git"
PROJ="$WORK/project"
export GF_UPSTREAM_URL="$UP"
export GF_UPSTREAM_BARE="$BARE"

pass() { echo "PASS: $*"; }
fail() { echo "FAIL: $*" >&2; exit 1; }
git_path_abs() {
    local repo="$1" name="$2" p
    p="$(git -C "$repo" rev-parse --git-path "$name")"
    case "$p" in /*) printf '%s\n' "$p" ;; *) printf '%s/%s\n' "$repo" "$p" ;; esac
}

git init -q -b master "$UP"
git -C "$UP" config user.name SyncTest
git -C "$UP" config user.email sync@test
mkdir -p "$UP/firmware" "$UP/unrelated"
echo "fw1" > "$UP/firmware/a.txt"
echo "outside1" > "$UP/unrelated/x.txt"
git -C "$UP" add .
git -C "$UP" commit -qm "upstream 1"
up1="$(git -C "$UP" rev-parse HEAD)"
echo "fw2" > "$UP/firmware/a.txt"
git -C "$UP" commit -qam "upstream 2"
up2="$(git -C "$UP" rev-parse HEAD)"
git clone -q --mirror "$UP" "$BARE"

git init -q -b main "$PROJ"
git -C "$PROJ" config user.name SyncTest
git -C "$PROJ" config user.email sync@test
mkdir -p "$PROJ/scripts"
cp "$SRC_ROOT/scripts/env.sh" "$SRC_ROOT/scripts/sync-upstream.sh" "$PROJ/scripts/"
echo "project" > "$PROJ/README.md"
git -C "$PROJ" add .
git -C "$PROJ" commit -qm "project base"

# Initial import through the ordinary git-subtree command (as the real project
# did), using a split generated in the disposable mirror.
init_wt="$(mktemp -d "$WORK/init.XXXXXX")"
git --git-dir="$BARE" worktree add -q --detach "$init_wt" master
init_split="$(git -C "$init_wt" subtree split --prefix=firmware HEAD 2>/dev/null)"
git --git-dir="$BARE" update-ref refs/heads/init-split "$init_split"
git -C "$PROJ" subtree add --prefix=firmware "$BARE" init-split -m "import upstream firmware" >/dev/null
git --git-dir="$BARE" update-ref -d refs/heads/init-split
git --git-dir="$BARE" worktree remove --force "$init_wt" >/dev/null
rm -rf "$init_wt"
[ ! -e "$PROJ/unrelated/x.txt" ] && [ ! -e "$PROJ/unrelated" ] || fail "unrelated upstream path entered project"
[ -f "$PROJ/firmware/a.txt" ] || fail "initial import missing firmware"
pass "initial import contains firmware only, no unrelated upstream paths"

run_sync() {
    (cd "$PROJ" && env GF_UPSTREAM_URL="$GF_UPSTREAM_URL" \
        GF_UPSTREAM_BARE="$GF_UPSTREAM_BARE" \
        GOLDFISH_NEXUS_TMP="$GOLDFISH_NEXUS_TMP" \
        GOLDFISH_NEXUS_ENV_NO_MKDIR=1 \
        TMPDIR="$TMPDIR" bash scripts/sync-upstream.sh "$@")
}

# 1 + 6: upstream firmware change, unrelated change, --fetch with mirror prune.
echo "fw3" > "$UP/firmware/a.txt"
echo "outside2" >> "$UP/unrelated/x.txt"
git -C "$UP" commit -qam "upstream 3"
up3="$(git -C "$UP" rev-parse HEAD)"
# A generated branch in the mirror that mirror-fetch prune will remove; the
# sync must not depend on it or leave project data there.
git --git-dir="$BARE" update-ref refs/heads/firmware-split "$init_split"
run_sync --fetch --ref master >/dev/null
grep -qx "fw3" "$PROJ/firmware/a.txt" || fail "upstream firmware change did not merge"
[ ! -e "$PROJ/unrelated/x.txt" ] || fail "unrelated upstream path entered project on sync"
[ "$(git -C "$PROJ" rev-parse refs/goldfish-nexus/firmware-split)" = "$(git -C "$PROJ" rev-parse HEAD^2)" ] ||
    fail "project private split ref does not point at merged split"
[ "$(git -C "$PROJ" ls-tree --name-only refs/goldfish-nexus/firmware-split | tr '\n' ' ')" = "a.txt " ] ||
    fail "split commit does not have firmware contents at its root"
! git --git-dir="$BARE" show-ref | grep -qE 'firmware-split|goldfish-nexus' ||
    fail "generated split ref was left in the mirror"
[ "$(git -C "$PROJ" log -1 --format=%s)" = "Merge upstream Goldfish firmware ${up3:0:7}" ] ||
    fail "merge commit message does not carry upstream commit"
pass "--fetch merges upstream firmware, prunes stale mirror ref, keeps private project ref"

# 4: repeated sync at the same upstream commit is a strict no-op.
head_before="$(git -C "$PROJ" rev-parse HEAD)"
run_sync --ref master >/dev/null
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "repeated sync created a commit"
pass "repeated sync to identical upstream split creates no commit"

# 2: local firmware edit and non-conflicting upstream edit both survive.
echo "local" > "$PROJ/firmware/local.txt"
git -C "$PROJ" add firmware/local.txt
git -C "$PROJ" commit -qm "local firmware file"
echo "fw4" > "$UP/firmware/b.txt"
git -C "$UP" add firmware/b.txt
git -C "$UP" commit -qm "upstream 4"
run_sync --fetch --ref master >/dev/null
grep -qx "local" "$PROJ/firmware/local.txt" || fail "local firmware edit lost"
grep -qx "fw4" "$PROJ/firmware/b.txt" || fail "upstream non-conflicting edit missing"
pass "local and upstream non-conflicting firmware edits both survive"

# 1b: first-use mirror clone and --help flag.
freshbare="$WORK/freshbare.git"
head_before="$(git -C "$PROJ" rev-parse HEAD)"
(cd "$PROJ" && env GF_UPSTREAM_BARE="$freshbare" GF_UPSTREAM_URL="$UP" \
    GOLDFISH_NEXUS_TMP="$GOLDFISH_NEXUS_TMP" GOLDFISH_NEXUS_ENV_NO_MKDIR=1 \
    TMPDIR="$TMPDIR" bash scripts/sync-upstream.sh --ref master >/dev/null)
[ -d "$freshbare" ] || fail "first-use bare mirror clone did not happen"
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "fresh mirror same-split sync created a commit"
run_sync --help | grep -q -- '--ref' || fail "--help output missing --ref"
pass "first-use mirror clone works and --help preserves CLI documentation"

# D: env.sh opt-out avoids creating target directories for non-build callers.
envroot="$WORK/env-no-mkdir"
env -u GOLDFISH_NEXUS_TMP GOLDFISH_NEXUS_TMP="$envroot" GOLDFISH_NEXUS_ENV_NO_MKDIR=1 \
    bash -uc 'source "$1/scripts/env.sh"' _ "$SRC_ROOT"
[ ! -e "$envroot" ] || fail "GOLDFISH_NEXUS_ENV_NO_MKDIR did not skip directory creation"
pass "env.sh mkdir opt-out leaves non-build callers side-effect free"

# 5: upstream change outside firmware/ only creates no project commit.
echo "outside3" >> "$UP/unrelated/x.txt"
git -C "$UP" commit -qam "outside only"
head_before="$(git -C "$PROJ" rev-parse HEAD)"
run_sync --fetch --ref master >/dev/null
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "outside-only upstream change created a commit"
pass "upstream change outside firmware/ produces no firmware commit"

# 7: --ref at a tag/older commit merges nothing and never resets.
git -C "$UP" tag v-old "$up2"
run_sync --fetch --ref v-old >/dev/null
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "older --ref reset or committed project"
grep -qx "fw3" "$PROJ/firmware/a.txt" || fail "older --ref rolled firmware back"
pass "--ref at older tag is a no-op, not a reset"

# 8a: split failure (ref with no firmware/ directory) is visible and clean.
git -C "$UP" checkout -q --orphan nofw
git -C "$UP" rm -rfq --cached .
rm -rf "$UP/firmware"
echo "outside-only tree" > "$UP/unrelated/x.txt"
git -C "$UP" add -A
git -C "$UP" commit -qm "no firmware branch"
git -C "$UP" checkout -q master
head_before="$(git -C "$PROJ" rev-parse HEAD)"
set +e
out="$(run_sync --fetch --ref nofw 2>&1)"
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "split failure exited 0"
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "split failure changed HEAD"
grep -qi "subtree split" <<<"$out" || fail "split failure diagnostics missing: $out"
[ -z "$(git --git-dir="$BARE" worktree list --porcelain | grep -i goldfish-upstream || true)" ] ||
    fail "split failure left a mirror worktree"
[ -z "$(find "$TMPDIR" -maxdepth 1 -name 'goldfish-upstream.*' 2>/dev/null)" ] ||
    fail "split failure left temp worktree directory"
pass "split failure is reported and cleans temporary worktree"

# 8b: fetch failure leaves project unchanged.
badbare="$WORK/badbare.git"
git clone -q --mirror "$UP" "$badbare"
git -C "$badbare" remote set-url origin "$WORK/does-not-exist"
set +e
out="$(cd "$PROJ" && env GF_UPSTREAM_BARE="$badbare" GF_UPSTREAM_URL="$WORK/does-not-exist" \
    GOLDFISH_NEXUS_TMP="$GOLDFISH_NEXUS_TMP" GOLDFISH_NEXUS_ENV_NO_MKDIR=1 \
    TMPDIR="$TMPDIR" bash scripts/sync-upstream.sh --fetch 2>&1)"
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "fetch failure exited 0"
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "fetch failure changed HEAD"
pass "fetch failure exits nonzero and leaves project unchanged"

# 9: dirty checkout (tracked/untracked) and in-progress Git ops are rejected.
echo "dirty" >> "$PROJ/README.md"
set +e; out="$(run_sync --ref master 2>&1)"; rc=$?; set -e
[ "$rc" -ne 0 ] && grep -qi "dirty" <<<"$out" || fail "dirty tracked checkout not rejected"
git -C "$PROJ" checkout -q -- README.md
echo "untracked" > "$PROJ/untracked.tmp"
set +e; out="$(run_sync --ref master 2>&1)"; rc=$?; set -e
[ "$rc" -ne 0 ] && grep -qi "dirty" <<<"$out" || fail "untracked file not rejected"
rm -f "$PROJ/untracked.tmp"
merge_head="$(git_path_abs "$PROJ" MERGE_HEAD)"
touch "$merge_head"
set +e; out="$(run_sync --ref master 2>&1)"; rc=$?; set -e
rm -f "$merge_head"
[ "$rc" -ne 0 ] && grep -qi "unfinished Git operation" <<<"$out" || fail "MERGE_HEAD state not rejected"
rebase_dir="$(git_path_abs "$PROJ" rebase-merge)"
mkdir -p "$rebase_dir"
set +e; out="$(run_sync --ref master 2>&1)"; rc=$?; set -e
rmdir "$rebase_dir"
[ "$rc" -ne 0 ] && grep -qi "unfinished Git operation" <<<"$out" || fail "rebase state not rejected"
pass "dirty checkout and in-progress merge/rebase operations are rejected"

# 8c: SIGTERM during split removes the temporary worktree and bridge ref.
fakebin="$WORK/fakebin"
mkdir -p "$fakebin"
cat > "$fakebin/git" <<'SH'
#!/usr/bin/env bash
for arg in "$@"; do
    if [ "$arg" = "subtree" ]; then
        /bin/sleep 10
        break
    fi
done
exec /usr/bin/git "$@"
SH
chmod +x "$fakebin/git"
head_before="$(git -C "$PROJ" rev-parse HEAD)"
setsid env PATH="$fakebin:$PATH" GF_UPSTREAM_BARE="$BARE" GF_UPSTREAM_URL="$UP" \
    GOLDFISH_NEXUS_TMP="$GOLDFISH_NEXUS_TMP" GOLDFISH_NEXUS_ENV_NO_MKDIR=1 \
    TMPDIR="$TMPDIR" bash -c "cd '$PROJ' && exec bash scripts/sync-upstream.sh --ref master" \
    >"$WORK/interrupt.log" 2>&1 &
ipid=$!
sleep 0.5
kill -TERM -- "-$ipid" 2>/dev/null || true
set +e
wait "$ipid"
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "interrupted sync exited 0"
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "interrupted sync changed HEAD"
[ -z "$(git --git-dir="$BARE" worktree list --porcelain | grep -i goldfish-upstream || true)" ] ||
    fail "interrupted sync left a mirror worktree"
[ -z "$(find "$TMPDIR" -maxdepth 1 -name 'goldfish-upstream.*' 2>/dev/null)" ] ||
    fail "interrupted sync left a temp worktree directory"
! git --git-dir="$BARE" show-ref | grep -q 'refs/goldfish-nexus/tmp-split' ||
    fail "interrupted sync left a bridge ref in the mirror"
pass "interrupted split is interrupted cleanly and removes temporary worktree/refs"

# 7b: divergent/rewritten upstream history is never reset or force-merged.
git -C "$UP" checkout -q --orphan rewritten
rm -rf "$UP/firmware" "$UP/unrelated"
mkdir -p "$UP/firmware"
echo "rewritten" > "$UP/firmware/a.txt"
git -C "$UP" add -A
git -C "$UP" commit -qm "rewritten root"
git -C "$UP" checkout -q master
head_before="$(git -C "$PROJ" rev-parse HEAD)"
set +e
out="$(run_sync --fetch --ref rewritten 2>&1)"
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "unrelated rewritten upstream history was merged automatically"
[ "$(git -C "$PROJ" rev-parse HEAD)" = "$head_before" ] || fail "rewritten history moved HEAD"
grep -qx "fw3" "$PROJ/firmware/a.txt" || fail "rewritten history changed firmware"
if [ -e "$(git_path_abs "$PROJ" MERGE_HEAD)" ]; then
    git -C "$PROJ" merge --abort
fi
grep -qi "subtree merge failed" <<<"$out" || fail "rewrite failure diagnostics missing"
pass "divergent rewritten upstream history fails safely for manual review"

# 3: conflict exits nonzero, leaves recoverable merge state, and merge --abort works.
git -C "$PROJ" checkout -q -b conflict-test
echo "local conflict" > "$PROJ/firmware/a.txt"
git -C "$PROJ" commit -qam "local conflict"
echo "upstream conflict" > "$UP/firmware/a.txt"
git -C "$UP" commit -qam "upstream conflict"
set +e
out="$(run_sync --fetch --ref master 2>&1)"
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "conflicting sync exited 0"
git -C "$PROJ" status --porcelain | grep -q '^UU firmware/a.txt' ||
    fail "conflict did not leave unmerged firmware/a.txt: $out"
[ -e "$(git_path_abs "$PROJ" MERGE_HEAD)" ] || fail "conflict did not leave MERGE_HEAD"
grep -qi "subtree merge failed" <<<"$out" || fail "conflict diagnostics missing"
git -C "$PROJ" merge --abort
[ -z "$(git -C "$PROJ" status --porcelain)" ] || fail "merge --abort did not restore clean tree"
pass "conflict exits nonzero and leaves recoverable Git merge state"

echo "all sync-upstream fixture tests passed"
