#!/usr/bin/env bash
# Shared build locations for goldfish-nexus.
#
# GOLDFISH_NEXUS_TMP is the caller-selected target root (system /tmp by
# default, or a project-local directory).  All generated output is
# localized below it in exactly three roots, modeled on kern-nexus:
#
#   $GOLDFISH_NEXUS_TMP/artifacts/build
#   $GOLDFISH_NEXUS_TMP/artifacts/deps
#   $GOLDFISH_NEXUS_TMP/artifacts/tests
#
# Other entries below the target's artifacts/ belong to that target
# directory's artifact store and are preserved by --clean.
#
# Persistent third-party downloads live in the checkout at
# $ROOT/artifacts/downloads/ (SHA-256 checked), surviving /tmp wipes.
#
# Example project-local use:
#   GOLDFISH_NEXUS_TMP="$PWD/.gf-build" bash scripts/build-sim.sh

ROOT="${ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
GOLDFISH_NEXUS_TMP="${GOLDFISH_NEXUS_TMP:-${TMPDIR:-/tmp}/goldfish-nexus}"
GOLDFISH_NEXUS_TMP="$(realpath -m -- "$GOLDFISH_NEXUS_TMP")"
case "${GOLDFISH_NEXUS_ARTIFACTS:-}" in
    "") ;;
    *) GOLDFISH_NEXUS_ARTIFACTS="$(realpath -m -- "$GOLDFISH_NEXUS_ARTIFACTS")" ;;
esac
GOLDFISH_NEXUS_ARTIFACTS="${GOLDFISH_NEXUS_ARTIFACTS:-$GOLDFISH_NEXUS_TMP/artifacts}"
GOLDFISH_NEXUS_BUILD="${GOLDFISH_NEXUS_BUILD:-$GOLDFISH_NEXUS_ARTIFACTS/build}"
GOLDFISH_NEXUS_DEPS="${GOLDFISH_NEXUS_DEPS:-$GOLDFISH_NEXUS_ARTIFACTS/deps}"
GOLDFISH_NEXUS_TESTS="${GOLDFISH_NEXUS_TESTS:-$GOLDFISH_NEXUS_ARTIFACTS/tests}"
for var in GOLDFISH_NEXUS_BUILD GOLDFISH_NEXUS_DEPS GOLDFISH_NEXUS_TESTS; do
    eval "val=\${$var}"
    eval "$var=\"\$(realpath -m -- \"\$val\")\""
done

GOLDFISH_NEXUS_DOWNLOADS="${GOLDFISH_NEXUS_DOWNLOADS:-$ROOT/artifacts/downloads}"
GOLDFISH_NEXUS_DOWNLOADS="$(realpath -m -- "$GOLDFISH_NEXUS_DOWNLOADS")"

# Full upstream Goldfish reference lives as a bare mirror in the persistent
# downloads cache (never as a working clone in the checkout); temporary
# worktrees are spawned on demand under /tmp.
GF_UPSTREAM_URL="${GF_UPSTREAM_URL:-https://github.com/getAlby/goldfish.git}"
GF_UPSTREAM_BARE="${GF_UPSTREAM_BARE:-$GOLDFISH_NEXUS_DOWNLOADS/goldfish.git}"
GF_UPSTREAM_BARE="$(realpath -m -- "$GF_UPSTREAM_BARE")"

# Pinned dependency versions / hashes.  LVGL's hash matches the upstream
# firmware/toolchain.sha256 entry; libwally-core is the f7b0a15 commit
# upstream pins in firmware/platformio.ini, fetched as a hash-pinned archive
# (PlatformIO's git fetch does no hash check).
GF_LVGL_VERSION="9.2.2"
GF_LVGL_COMMIT="7f07a129e8d77f4984fff8e623fd5be18ff42e74"
GF_LVGL_TARBALL="lvgl-$GF_LVGL_VERSION-$GF_LVGL_COMMIT.tar.gz"
GF_LVGL_SHA256="8a5e30223fd5b08cdeccb060f45b37a29868d6b1fdfc5bdbdf0dd89aaefb5a0e"
GF_LIBWALLY_COMMIT="f7b0a15b8d6fc79a5c4ed0123955dd482934483e"
GF_LIBWALLY_TARBALL="libwally-core-${GF_LIBWALLY_COMMIT:0:7}.tar.gz"
GF_LIBWALLY_SHA256="e748f7ba76b7e9b297223272e43d1ae93245e70df95f05ee12a2167db905b04e"
# libwally-core's only submodule at f7b0a15 (recorded in its git tree).
GF_SECP_COMMIT="8e1f96c20e16bf960be6caec7f3c94acb360cdf2"
GF_SECP_TARBALL="secp256k1-zkp-${GF_SECP_COMMIT:0:7}.tar.gz"
GF_SECP_SHA256="4a59dd9f1a05e16ce89d7925fee18dbe86112606c34acd4cfcce9b615f0d08a3"
# mbedTLS 3.6.7 (same archive/hash as kern-nexus): SeedKeeper secure channel
# (SHA-256/HMAC-SHA1/AES-CBC) and the PSA streaming SHA-256 shim used by the
# unified sighash. Built host-static (mbedcrypto) and ARM-static.
GF_MBEDTLS_VERSION="3.6.7"
GF_MBEDTLS_TARBALL="mbedtls-$GF_MBEDTLS_VERSION.tar.bz2"
GF_MBEDTLS_SHA256="a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6"

# busybox / e2fsck (same pinned archives as kern-nexus) carried in the bare
# initramfs as /bin/busybox (dev shell) and /sbin/fsck.ext2 (persist wipe).
GF_BUSYBOX_VERSION="1.36.1"
GF_BUSYBOX_TARBALL="busybox-$GF_BUSYBOX_VERSION.tar.bz2"
GF_BUSYBOX_SHA256="b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314"
GF_E2FSPROGS_VERSION="1.47.2"
GF_E2FSPROGS_TARBALL="e2fsprogs-$GF_E2FSPROGS_VERSION.tar.xz"
GF_E2FSPROGS_SHA256="08242e64ca0e8194d9c1caad49762b19209a06318199b63ce74ae4ef2d74e63c"

GOLDFISH_NEXUS_LVGL_DIR="${GOLDFISH_NEXUS_LVGL_DIR:-$GOLDFISH_NEXUS_DEPS/lvgl-$GF_LVGL_VERSION}"
GOLDFISH_NEXUS_LIBWALLY_DIR="${GOLDFISH_NEXUS_LIBWALLY_DIR:-$GOLDFISH_NEXUS_DEPS/libwally-core}"
GOLDFISH_NEXUS_MBEDTLS_HOST="${GOLDFISH_NEXUS_MBEDTLS_HOST:-$GOLDFISH_NEXUS_DEPS/mbedtls-host}"
GOLDFISH_NEXUS_MBEDTLS_ARM="${GOLDFISH_NEXUS_MBEDTLS_ARM:-$GOLDFISH_NEXUS_DEPS/mbedtls-armhf}"
GOLDFISH_NEXUS_GENERATED_INCLUDE="${GOLDFISH_NEXUS_GENERATED_INCLUDE:-$GOLDFISH_NEXUS_BUILD/generated/include}"
GOLDFISH_NEXUS_PIO_VENV="${GOLDFISH_NEXUS_PIO_VENV:-$GOLDFISH_NEXUS_DEPS/pio-venv}"
GOLDFISH_NEXUS_PIO_BUILD="${GOLDFISH_NEXUS_PIO_BUILD:-$GOLDFISH_NEXUS_BUILD/pio}"
GOLDFISH_NEXUS_PIO_LIBDEPS="${GOLDFISH_NEXUS_PIO_LIBDEPS:-$GOLDFISH_NEXUS_DEPS/pio-libdeps}"

export ROOT GOLDFISH_NEXUS_TMP GOLDFISH_NEXUS_ARTIFACTS \
    GOLDFISH_NEXUS_BUILD GOLDFISH_NEXUS_DEPS GOLDFISH_NEXUS_TESTS \
    GOLDFISH_NEXUS_DOWNLOADS GF_UPSTREAM_URL GF_UPSTREAM_BARE \
    GF_LVGL_VERSION GF_LVGL_COMMIT GF_LVGL_TARBALL GF_LVGL_SHA256 \
    GF_LIBWALLY_COMMIT GF_LIBWALLY_TARBALL GF_LIBWALLY_SHA256 \
    GF_SECP_COMMIT GF_SECP_TARBALL GF_SECP_SHA256 \
    GF_MBEDTLS_VERSION GF_MBEDTLS_TARBALL GF_MBEDTLS_SHA256 \
    GF_BUSYBOX_VERSION GF_BUSYBOX_TARBALL GF_BUSYBOX_SHA256 \
    GF_E2FSPROGS_VERSION GF_E2FSPROGS_TARBALL GF_E2FSPROGS_SHA256 \
    GOLDFISH_NEXUS_LVGL_DIR GOLDFISH_NEXUS_LIBWALLY_DIR \
    GOLDFISH_NEXUS_MBEDTLS_HOST GOLDFISH_NEXUS_MBEDTLS_ARM \
    GOLDFISH_NEXUS_GENERATED_INCLUDE GOLDFISH_NEXUS_PIO_VENV \
    GOLDFISH_NEXUS_PIO_BUILD GOLDFISH_NEXUS_PIO_LIBDEPS

# Build wrappers inherit this default mkdir behavior; non-build callers
# (sync-upstream, Git maintenance, tests) can set GOLDFISH_NEXUS_ENV_NO_MKDIR=1
# to source only the path/version definitions without creating directories.
if [ "${GOLDFISH_NEXUS_ENV_NO_MKDIR:-0}" != "1" ]; then
    mkdir -p "$GOLDFISH_NEXUS_BUILD" "$GOLDFISH_NEXUS_DEPS" "$GOLDFISH_NEXUS_TESTS" \
        "$GOLDFISH_NEXUS_GENERATED_INCLUDE"
fi

# Remove build trees for --clean: refuses anything not strictly inside the
# three generated roots.
gf_clean_target() {
    local p
    for p in "$@"; do
        case "$p" in
            "$GOLDFISH_NEXUS_BUILD"/* | "$GOLDFISH_NEXUS_DEPS"/* | "$GOLDFISH_NEXUS_TESTS"/*)
                echo "clean: removing $p"
                rm -rf -- "$p"
                ;;
            *)
                echo "clean: refusing to remove outside generated roots: $p" >&2
                return 1
                ;;
        esac
    done
}

# Remove and recreate exactly the generated build/deps/tests roots.  Sibling
# artifacts (including the checkout's artifacts/downloads/) are untouched.
gf_clean_generated_roots() {
    local root
    for root in "$GOLDFISH_NEXUS_BUILD" "$GOLDFISH_NEXUS_DEPS" "$GOLDFISH_NEXUS_TESTS"; do
        echo "clean: removing $root"
        rm -rf -- "$root"
    done
    mkdir -p "$GOLDFISH_NEXUS_BUILD" "$GOLDFISH_NEXUS_DEPS" "$GOLDFISH_NEXUS_TESTS" \
        "$GOLDFISH_NEXUS_GENERATED_INCLUDE"
}

# Ensure the full upstream bare mirror exists (clone on first use).
gf_upstream_ensure_bare() {
    if [ ! -d "$GF_UPSTREAM_BARE" ]; then
        echo "upstream: cloning bare mirror $GF_UPSTREAM_URL -> $GF_UPSTREAM_BARE" >&2
        mkdir -p "$(dirname "$GF_UPSTREAM_BARE")"
        if ! git clone --quiet --mirror "$GF_UPSTREAM_URL" "$GF_UPSTREAM_BARE"; then
            echo "upstream: clone failed: $GF_UPSTREAM_URL -> $GF_UPSTREAM_BARE" >&2
            return 1
        fi
    elif ! git --git-dir="$GF_UPSTREAM_BARE" rev-parse --git-dir >/dev/null 2>&1; then
        echo "upstream: $GF_UPSTREAM_BARE exists but is not a Git repository" >&2
        return 1
    fi
}

# Refresh the bare mirror from upstream origin.  Mirror semantics are
# intentional: the bare clone fetches +refs/*:refs/* with pruning, so
# project-owned split commits never live here (see scripts/sync-upstream.sh).
gf_upstream_fetch() {
    gf_upstream_ensure_bare || return 1
    if ! git -C "$GF_UPSTREAM_BARE" fetch --quiet --prune origin; then
        echo "upstream: fetch --prune origin failed in $GF_UPSTREAM_BARE" >&2
        return 1
    fi
}

# Kernel selection (shared by build-kernel.sh, build-image.sh).  goldfish-nexus
# targets Linux 7.3 only (declared LTS, support until end of 2028); the single
# source tree is the shared checkout at ../linux (override: KERNEL_TREE) on
# branch qcom-msm8974-7.3.y-wipe.  The tree must be at that branch tip with no
# tracked modifications (KERNEL_ALLOW_DIRTY=1 overrides).
gf_kernel_resolve_tree() {
    KERNEL_KIND="7.3"
    KERNEL_BRANCH="qcom-msm8974-7.3.y-wipe"
    local root="${ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
    KERNEL_TREE="${KERNEL_TREE:-$root/../linux}"
    [ -f "$KERNEL_TREE/Makefile" ] || {
        echo "kernel: no kernel tree at $KERNEL_TREE (set KERNEL_TREE to the shared ../linux checkout)" >&2
        return 1; }
    KERNEL_TREE="$(realpath -m -- "$KERNEL_TREE")"
    local top expected actual
    top="$(git -C "$KERNEL_TREE" rev-parse --show-toplevel 2>/dev/null)" || {
        echo "kernel: $KERNEL_TREE is not a git worktree" >&2; return 1; }
    KERNEL_TREE="$(realpath -m -- "$top")"
    expected="$(git -C "$KERNEL_TREE" rev-parse --verify "refs/heads/$KERNEL_BRANCH^{commit}" 2>/dev/null)" || {
        echo "kernel: branch $KERNEL_BRANCH not found in $KERNEL_TREE" >&2; return 1; }
    actual="$(git -C "$KERNEL_TREE" rev-parse HEAD^{commit})"
    if [ "$actual" != "$expected" ]; then
        echo "kernel: $KERNEL_TREE is not at $KERNEL_BRANCH tip" >&2
        echo "  wanted $KERNEL_BRANCH ($expected)" >&2
        echo "  found  HEAD ($actual)" >&2
        echo "  fix: git -C $KERNEL_TREE switch $KERNEL_BRANCH" >&2
        return 1
    fi
    if [ "${KERNEL_ALLOW_DIRTY:-0}" != "1" ] &&
       [ -n "$(git -C "$KERNEL_TREE" status --porcelain --untracked-files=no)" ]; then
        echo "kernel: $KERNEL_TREE has tracked modifications; commit/stash or set KERNEL_ALLOW_DIRTY=1" >&2
        git -C "$KERNEL_TREE" status --short
        return 1
    fi
    export KERNEL_TREE KERNEL_KIND KERNEL_BRANCH
}
