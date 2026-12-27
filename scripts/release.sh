#!/usr/bin/env bash
# Release helper for goldfish-nexus (scripted alternative to the "Release
# process" steps in docs/build.md).
#
#   bash scripts/release.sh prep <version-tag> [--skip-tests] [--two-builds] [annotation]
#       Preflight trees/pins, host tests/screenshots, create local annotated
#       tag (optional annotation text), run one clean tag-versioned release
#       build, and save it for the CI comparison.  --two-builds adds a second
#       clean local build and checks both are byte-identical (optional local
#       reproducibility test).
#
#   bash scripts/release.sh push <version-tag>
#       Push the already-prepared kernel/goldfish/outer master and local tag
#       to the remotes.  Does not require the cross toolchain or rerun prep.
#
#   bash scripts/release.sh fetch <version-tag>
#       Download the GitHub pre-release assets into
#       artifacts/ci-release/<tag>, verify SHA256SUMS and GitHub build
#       provenance attestations.  Needs gh, but no toolchain or local prep
#       build dir (can run on a remote host and the directory copied/synced
#       to the dev machine; override path with GOLDFISH_NEXUS_CI_DIR).
#
#   bash scripts/release.sh verify <version-tag>
#       Using the fetched CI assets and the local tag build saved by prep,
#       re-check SHA256SUMS and compare image/fingerprints/manifest fields.
#       Needs no gh and no cross toolchain.
#
#   bash scripts/release.sh promote <version-tag>
#       Clear the GitHub Pre-release flag after local/hardware validation.
#       Does not require the cross toolchain.
#
# prep intentionally does not run scripts/setup-toolchain.sh: the matching
# pinned toolchain must already be installed (see docs/build.md).  Hardware
# testing/delivery (fastboot boot/flash) remains manual.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

# shellcheck source=env.sh
source "$ROOT/scripts/env.sh"

usage() {
    awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
}

fail() { echo "release: $*" >&2; exit 1; }

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi
if [ $# -lt 2 ]; then
    usage >&2
    exit 2
fi
MODE="$1"
TAG="$2"
shift 2
SKIP_TESTS=0
TWO_BUILDS=0
ANNOTATION=""
ANNOTATION_SET=0
for arg in "$@"; do
    case "$arg" in
        --skip-tests)
            [ "$MODE" = "prep" ] || fail "--skip-tests is only valid with prep"
            SKIP_TESTS=1
            ;;
        --two-builds)
            [ "$MODE" = "prep" ] || fail "--two-builds is only valid with prep"
            TWO_BUILDS=1
            ;;
        -*)
            fail "unknown argument '$arg'"
            ;;
        *)
            [ "$MODE" = "prep" ] || fail "annotation is only valid with prep"
            [ "$ANNOTATION_SET" = "0" ] || fail "only one annotation text may be given"
            ANNOTATION="$arg"
            ANNOTATION_SET=1
            ;;
    esac
done
case "$MODE" in
    prep|push|fetch|verify|promote) ;;
    *) fail "unknown command '$MODE' (expected prep|push|fetch|verify|promote)" ;;
esac
if [[ ! "$TAG" =~ ^(v)?[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$ ]]; then
    fail "invalid tag '$TAG' (expected v?X.Y.Z or v?X.Y.Z-<suffix>)"
fi
[ "$TAG" != "v0.6.0-rc0" ] || fail "v0.6.0-rc0 is withdrawn; use a new version tag"

PREP_DIR="$GOLDFISH_NEXUS_TMP/artifacts/tests/release-prep/$TAG"
CI_DIR="${GOLDFISH_NEXUS_CI_DIR:-$ROOT/artifacts/ci-release/$TAG}"
GH_REPO="${GOLDFISH_NEXUS_GH_REPO:-eugenesan/goldfish-nexus}"
KERNEL_PUSH_REMOTE="${GOLDFISH_NEXUS_KERNEL_PUSH_REMOTE:-eugenesan}"
CREATED_TAG=0
SHOTS_DIR=""
cleanup() {
    local rc=$?
    if [ -n "${SHOTS_DIR:-}" ] && [ -d "$SHOTS_DIR" ]; then
        rm -rf "$SHOTS_DIR"
    fi
    if [ "$rc" -ne 0 ] && [ "${CREATED_TAG:-0}" = "1" ]; then
        git tag -d "$TAG" >/dev/null 2>&1 || true
        echo "release: removed locally created tag $TAG after failure" >&2
    fi
}
trap cleanup EXIT

require_clean() {
    local label="$1" repo="$2"
    if [ -n "$(git -C "$repo" status --porcelain --untracked-files=normal)" ]; then
        git -C "$repo" status --short >&2
        fail "$label working tree is not clean"
    fi
}

manifest_key_fields() {
    grep -E '^(outer_commit|goldfish_commit|kernel_commit|kernel_config|source_date_epoch|toolchain_id|toolchain_gcc|toolchain_ld|toolchain_make|toolchain_python|sha256|pack_args):' "$1"
}

verify_prep_artifacts_exist() {
    [ -f "$PREP_DIR/local.img" ] && [ -f "$PREP_DIR/local.img.manifest" ] || {
        fail "missing local prep artifacts in $PREP_DIR; run: bash scripts/release.sh prep $TAG"
    }
}

do_fetch() {
    command -v gh >/dev/null 2>&1 || fail "gh CLI is required for fetch"
    rm -rf "$CI_DIR"
    mkdir -p "$CI_DIR"
    echo "==> downloading GitHub pre-release $TAG to $CI_DIR"
    gh release download "$TAG" --dir "$CI_DIR" --clobber
    echo "==> verifying SHA256SUMS"
    (cd "$CI_DIR" && sha256sum -c SHA256SUMS)
    echo "==> verifying GitHub build-provenance attestations"
    local f
    for f in goldfish-nexus-release.img goldfish-nexus-release.img.manifest SHA256SUMS; do
        gh attestation verify "$CI_DIR/$f" --repo "$GH_REPO"
    done
    echo "release: fetched and verified CI pre-release $TAG"
    echo "  dir: $CI_DIR"
    echo "  next (where local prep artifacts exist): bash scripts/release.sh verify $TAG"
    echo "  (copy/sync $CI_DIR, or set GOLDFISH_NEXUS_CI_DIR to the shared path)"
}

do_verify() {
    verify_prep_artifacts_exist
    [ -d "$CI_DIR" ] || fail "missing fetched CI assets in $CI_DIR; run fetch on a gh-enabled host and copy/sync the directory (or set GOLDFISH_NEXUS_CI_DIR)"
    [ -f "$CI_DIR/goldfish-nexus-release.img" ] &&
    [ -f "$CI_DIR/goldfish-nexus-release.img.manifest" ] &&
    [ -f "$CI_DIR/SHA256SUMS" ] || fail "incomplete fetched CI assets in $CI_DIR; rerun: bash scripts/release.sh fetch $TAG"
    echo "==> re-checking fetched SHA256SUMS"
    (cd "$CI_DIR" && sha256sum -c SHA256SUMS)
    echo "==> comparing CI artifact with local tag build"
    cmp -s "$PREP_DIR/local.img" "$CI_DIR/goldfish-nexus-release.img" ||
        fail "local and CI release images differ"
    if ! diff -u \
        <(python3 "$ROOT/scripts/image-fingerprint.py" "$PREP_DIR/local.img" | sed '1d') \
        <(python3 "$ROOT/scripts/image-fingerprint.py" "$CI_DIR/goldfish-nexus-release.img" | sed '1d'); then
        fail "local and CI image fingerprints differ"
    fi
    if ! diff -u \
        <(manifest_key_fields "$PREP_DIR/local.img.manifest") \
        <(manifest_key_fields "$CI_DIR/goldfish-nexus-release.img.manifest"); then
        fail "local and CI manifests differ in commit/toolchain/hash fields"
    fi
    echo "release: CI pre-release matches the local tag build"
    echo "  image: $CI_DIR/goldfish-nexus-release.img"
    echo "  next: hardware-test/deliver manually (fastboot boot/flash), then:"
    echo "        bash scripts/release.sh promote $TAG"
}

do_promote() {
    command -v gh >/dev/null 2>&1 || fail "gh CLI is required for promote"
    echo "==> promoting GitHub release $TAG (clearing Pre-release)"
    gh release edit "$TAG" --prerelease=false
    echo "release: promoted $TAG"
}

do_prep() {
    command -v git >/dev/null 2>&1 || fail "git is required"
    local cmd
    for cmd in arm-linux-gnueabihf-gcc arm-linux-gnueabihf-g++ arm-linux-gnueabihf-ld \
               gcc g++ make cmake python3 ccache; do
        command -v "$cmd" >/dev/null 2>&1 || fail \
            "missing '$cmd'; install the matching pinned toolchain (scripts/setup-toolchain.sh is intentionally not run by this script)"
    done

    gf_kernel_resolve_tree
    echo "==> checking clean trees, kernel branch and pinned commit"
    require_clean "outer" "$ROOT"
    require_clean "goldfish" "$ROOT/goldfish"
    require_clean "kernel" "$KERNEL_TREE"
    local k_branch k_head k_pin
    k_branch="$(git -C "$KERNEL_TREE" branch --show-current)"
    [ "$k_branch" = "$KERNEL_BRANCH" ] ||
        fail "kernel branch is '$k_branch', expected '$KERNEL_BRANCH'"
    k_head="$(git -C "$KERNEL_TREE" rev-parse HEAD)"
    k_pin="$(tr -d '[:space:]' < "$ROOT/components/nexus5/kernel-commit")"
    [ "$k_head" = "$k_pin" ] ||
        fail "kernel HEAD $k_head does not match components/nexus5/kernel-commit $k_pin"
    echo "    outer $(git rev-parse --short HEAD), goldfish $(git -C "$ROOT/goldfish" rev-parse --short HEAD), kernel $(git -C "$KERNEL_TREE" rev-parse --short HEAD)"

    local head_commit
    head_commit="$(git rev-parse HEAD)"
    if git rev-parse -q --verify "refs/tags/$TAG" >/dev/null; then
        local tag_commit
        tag_commit="$(git rev-parse "$TAG^{commit}")"
        [ "$tag_commit" = "$head_commit" ] ||
            fail "tag $TAG already exists at $tag_commit, not HEAD $head_commit"
        if [ "$ANNOTATION_SET" = "1" ]; then
            echo "==> re-annotating existing local tag $TAG at $(git rev-parse --short "$TAG")"
            git tag -f -a "$TAG" -m "goldfish-nexus $TAG" -m "$ANNOTATION" >/dev/null
        else
            echo "==> reusing existing local tag $TAG at $(git rev-parse --short "$TAG")"
        fi
    fi

    if [ "$SKIP_TESTS" = "0" ]; then
        echo "==> building simulator"
        bash "$ROOT/scripts/build-sim.sh"
        echo "==> running host unit tests"
        bash "$ROOT/scripts/run-tests.sh"
        echo "==> running e2e tests"
        local e2e_py
        e2e_py="$(bash "$ROOT/scripts/setup-e2e.sh")"
        PYTHON="$e2e_py" bash "$ROOT/scripts/run-e2e.sh" -q
        echo "==> checking deterministic screenshots"
        SHOTS_DIR="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-release-shots.XXXXXX")"
        bash "$ROOT/scripts/run-sim.sh" --shots "$SHOTS_DIR/a" >/dev/null
        bash "$ROOT/scripts/run-sim.sh" --shots "$SHOTS_DIR/b" >/dev/null
        diff -r "$SHOTS_DIR/a" "$SHOTS_DIR/b"
        local frames
        frames="$(find "$SHOTS_DIR/a" -name '*.ppm' | wc -l | tr -d ' ')"
        [ "$frames" -gt 0 ] || fail "screenshot run produced no frames"
        echo "    screenshots deterministic: $frames frames"
        rm -rf "$SHOTS_DIR"; SHOTS_DIR=""
    else
        echo "==> skipping local test suites (--skip-tests)"
    fi

    if ! git rev-parse -q --verify "refs/tags/$TAG" >/dev/null; then
        if [ "$ANNOTATION_SET" = "1" ]; then
            echo "==> creating local annotated tag $TAG: $ANNOTATION"
            git tag -a "$TAG" -m "goldfish-nexus $TAG" -m "$ANNOTATION"
        else
            echo "==> creating local annotated tag $TAG"
            git tag -a "$TAG" -m "goldfish-nexus $TAG"
        fi
        CREATED_TAG=1
    fi

    mkdir -p "$PREP_DIR"
    rm -f "$PREP_DIR/build1.img" "$PREP_DIR/build1.img.manifest" \
          "$PREP_DIR/build2.img" "$PREP_DIR/build2.img.manifest" \
          "$PREP_DIR/local.img" "$PREP_DIR/local.img.manifest"
    if [ "$TWO_BUILDS" = "1" ]; then
        echo "==> clean release build 1/2 (tag $TAG)"
        bash "$ROOT/scripts/build-image.sh" --clean --release
        cp -f "$ROOT/artifacts/goldfish-nexus-release.img" "$PREP_DIR/build1.img"
        cp -f "$ROOT/artifacts/goldfish-nexus-release.img.manifest" "$PREP_DIR/build1.img.manifest"
        echo "==> clean release build 2/2 (tag $TAG)"
        bash "$ROOT/scripts/build-image.sh" --clean --release
        cp -f "$ROOT/artifacts/goldfish-nexus-release.img" "$PREP_DIR/build2.img"
        cp -f "$ROOT/artifacts/goldfish-nexus-release.img.manifest" "$PREP_DIR/build2.img.manifest"

        echo "==> checking reproducible clean builds"
        cmp -s "$PREP_DIR/build1.img" "$PREP_DIR/build2.img" ||
            fail "the two clean release builds differ"
        diff -u <(manifest_key_fields "$PREP_DIR/build1.img.manifest") \
                <(manifest_key_fields "$PREP_DIR/build2.img.manifest")
        cp -f "$PREP_DIR/build2.img" "$PREP_DIR/local.img"
        cp -f "$PREP_DIR/build2.img.manifest" "$PREP_DIR/local.img.manifest"
    else
        echo "==> clean release build (tag $TAG)"
        bash "$ROOT/scripts/build-image.sh" --clean --release
        cp -f "$ROOT/artifacts/goldfish-nexus-release.img" "$PREP_DIR/local.img"
        cp -f "$ROOT/artifacts/goldfish-nexus-release.img.manifest" "$PREP_DIR/local.img.manifest"
    fi
    local image_sha words
    image_sha="$(sha256sum "$PREP_DIR/local.img" | awk '{print $1}')"
    words="$(sed -n 's/^  logical words:  //p' "$PREP_DIR/local.img.manifest" | head -1)"
    if [ "$TWO_BUILDS" = "1" ]; then
        echo "release: local tag build is reproducible"
    else
        echo "release: local tag build ready (local reproducibility: use --two-builds)"
    fi
    echo "  image:  $PREP_DIR/local.img"
    echo "  sha256: $image_sha"
    echo "  words:  $words"
    echo "  tag:    $TAG -> $(git rev-parse --short "$TAG") (local only until pushed)"

    echo "  next: bash scripts/release.sh push $TAG"
    echo "        wait for CI, then: bash scripts/release.sh fetch $TAG"
    echo "        on the dev build host: bash scripts/release.sh verify $TAG"
}

do_push() {
    command -v git >/dev/null 2>&1 || fail "git is required"
    gf_kernel_resolve_tree
    echo "==> checking clean trees, kernel branch, pinned commit and local tag"
    require_clean "outer" "$ROOT"
    require_clean "goldfish" "$ROOT/goldfish"
    require_clean "kernel" "$KERNEL_TREE"
    local head_commit tag_commit
    head_commit="$(git rev-parse HEAD)"
    git rev-parse -q --verify "refs/tags/$TAG" >/dev/null ||
        fail "local tag $TAG not found; run prep first: bash scripts/release.sh prep $TAG"
    tag_commit="$(git rev-parse "$TAG^{commit}")"
    [ "$tag_commit" = "$head_commit" ] ||
        fail "local tag $TAG points to $tag_commit, not HEAD $head_commit"
    if [ ! -f "$PREP_DIR/local.img" ]; then
        echo "release: warning: no saved prep candidate at $PREP_DIR/local.img" >&2
    fi
    echo "==> pushing source commits and tag ($TAG)"
    git -C "$KERNEL_TREE" push "$KERNEL_PUSH_REMOTE" "$KERNEL_BRANCH"
    git -C "$ROOT/goldfish" push origin master
    git push origin master
    git push origin "$TAG"
    echo "release: pushed; wait for CI, then run:"
    echo "  bash scripts/release.sh fetch $TAG"
    echo "  (copy/sync artifacts/ci-release/$TAG to the dev host if needed)"
    echo "  bash scripts/release.sh verify $TAG"
}

case "$MODE" in
    prep) do_prep ;;
    push) do_push ;;
    fetch) do_fetch ;;
    verify) do_verify ;;
    promote) do_promote ;;
esac
