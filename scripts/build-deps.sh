#!/usr/bin/env bash
# Fetch and verify pinned dependencies into artifacts/downloads/ and extract
# them under $GOLDFISH_NEXUS_DEPS.
#
#   bash scripts/build-deps.sh [--clean] [--only lvgl|libwally|mbedtls|host|arm]
#
# Downloads are cached persistently in the checkout at artifacts/downloads/
# and checked against SHA-256 pins in scripts/env.sh.  Extracted trees are
# generated under the selected target root's artifacts/deps/.
# --clean removes the extracted trees/builds/installs (never the cached
# downloads) before building.
#
# Targets:
#   lvgl, libwally  sources used by the PlatformIO sim/test builds and the
#                   Nexus target
#   mbedtls         mbedTLS 3.6.7 host-static (mbedcrypto) and ARM-static
#                   static installs (host: host tests/simulator; arm: Nexus)
#   host, arm       only the corresponding mbedTLS variant
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

CLEAN=0
WANT_LVGL=1
WANT_WALLY=1
WANT_MBED_HOST=1
WANT_MBED_ARM=1
while [ $# -gt 0 ]; do
    case "$1" in
        --clean) CLEAN=1 ;;
        --only)
            shift
            case "${1:-}" in
                lvgl) WANT_LVGL=1; WANT_WALLY=0; WANT_MBED_HOST=0; WANT_MBED_ARM=0 ;;
                libwally) WANT_LVGL=0; WANT_WALLY=1; WANT_MBED_HOST=0; WANT_MBED_ARM=0 ;;
                mbedtls) WANT_LVGL=0; WANT_WALLY=0; WANT_MBED_HOST=1; WANT_MBED_ARM=1 ;;
                host) WANT_LVGL=0; WANT_WALLY=0; WANT_MBED_HOST=1; WANT_MBED_ARM=0 ;;
                arm) WANT_LVGL=0; WANT_WALLY=0; WANT_MBED_HOST=0; WANT_MBED_ARM=1 ;;
                *) echo "build-deps: --only wants 'lvgl', 'libwally', 'mbedtls', 'host' or 'arm'" >&2; exit 2 ;;
            esac ;;
        -h|--help)
            awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
            exit 0 ;;
        *) echo "build-deps: unknown argument '$1'" >&2; exit 2 ;;
    esac
    shift
done

MBEDTLS_SRC_DIR="$GOLDFISH_NEXUS_BUILD/mbedtls-src/mbedtls-$GF_MBEDTLS_VERSION"
MBEDTLS_HOST_BUILD="$GOLDFISH_NEXUS_BUILD/mbedtls-host"
MBEDTLS_ARM_BUILD="$GOLDFISH_NEXUS_BUILD/mbedtls-arm"

if [ "$CLEAN" = "1" ]; then
    targets=()
    [ "$WANT_LVGL" = "1" ] && targets+=("$GOLDFISH_NEXUS_LVGL_DIR")
    [ "$WANT_WALLY" = "1" ] && targets+=("$GOLDFISH_NEXUS_LIBWALLY_DIR")
    if [ "$WANT_MBED_HOST" = "1" ]; then
        targets+=("$GOLDFISH_NEXUS_MBEDTLS_HOST" "$MBEDTLS_HOST_BUILD")
    fi
    if [ "$WANT_MBED_ARM" = "1" ]; then
        targets+=("$GOLDFISH_NEXUS_MBEDTLS_ARM" "$MBEDTLS_ARM_BUILD")
    fi
    [ "${#targets[@]}" -gt 0 ] && gf_clean_target "${targets[@]}"
fi

fetch_pinned() {
    local name="$1" url="$2" tarball="$3" want="$4" dest="$5" marker="$6"
    local tarflag="${7:-z}"
    mkdir -p "$GOLDFISH_NEXUS_DOWNLOADS"
    if [ ! -f "$tarball" ]; then
        echo "deps: fetching $url"
        curl -fL "$url" -o "$tarball.tmp"
        mv -f "$tarball.tmp" "$tarball"
    fi
    if [ -n "$want" ]; then
        echo "$want  $tarball" | sha256sum -c - >/dev/null || {
            echo "deps: $name tarball checksum mismatch: $tarball" >&2
            echo "  expected $want" >&2
            echo "  actual   $(sha256sum "$tarball" | cut -d' ' -f1)" >&2
            exit 1
        }
    else
        echo "deps: $name has no pinned SHA-256 yet! tarball: $tarball" >&2
        exit 1
    fi
    if [ ! -e "$dest/$marker" ]; then
        rm -rf -- "$dest"
        mkdir -p "$dest"
        tar -x${tarflag}f "$tarball" --strip-components=1 -C "$dest"
    fi
    echo "deps: $name ready at $dest"
}

if [ "$WANT_LVGL" = "1" ]; then
    fetch_pinned "LVGL $GF_LVGL_VERSION" \
        "https://github.com/lvgl/lvgl/archive/$GF_LVGL_COMMIT.tar.gz" \
        "$GOLDFISH_NEXUS_DOWNLOADS/$GF_LVGL_TARBALL" "$GF_LVGL_SHA256" \
        "$GOLDFISH_NEXUS_LVGL_DIR" "lvgl.h"
fi

if [ "$WANT_WALLY" = "1" ]; then
    fetch_pinned "libwally-core ${GF_LIBWALLY_COMMIT:0:7}" \
        "https://github.com/ElementsProject/libwally-core/archive/$GF_LIBWALLY_COMMIT.tar.gz" \
        "$GOLDFISH_NEXUS_DOWNLOADS/$GF_LIBWALLY_TARBALL" "$GF_LIBWALLY_SHA256" \
        "$GOLDFISH_NEXUS_LIBWALLY_DIR" "src/amalgamation/combined.c"
    # GitHub archives omit submodules; populate libwally's secp256k1-zkp.
    fetch_pinned "secp256k1-zkp ${GF_SECP_COMMIT:0:7}" \
        "https://github.com/BlockstreamResearch/secp256k1-zkp/archive/$GF_SECP_COMMIT.tar.gz" \
        "$GOLDFISH_NEXUS_DOWNLOADS/$GF_SECP_TARBALL" "$GF_SECP_SHA256" \
        "$GOLDFISH_NEXUS_LIBWALLY_DIR/src/secp256k1" "include/secp256k1.h"
fi

if [ "$WANT_MBED_HOST" = "1" ] || [ "$WANT_MBED_ARM" = "1" ]; then
    fetch_pinned "mbedTLS $GF_MBEDTLS_VERSION" \
        "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$GF_MBEDTLS_VERSION/mbedtls-$GF_MBEDTLS_VERSION.tar.bz2" \
        "$GOLDFISH_NEXUS_DOWNLOADS/$GF_MBEDTLS_TARBALL" "$GF_MBEDTLS_SHA256" \
        "$MBEDTLS_SRC_DIR" "CMakeLists.txt" "j"
fi

build_mbedtls_variant() {
    local build="$1" prefix="$2"
    shift 2
    if [ -f "$prefix/lib/libmbedcrypto.a" ]; then
        echo "deps: mbedTLS already built at $prefix"
        return
    fi
    if [ -f "$build/CMakeCache.txt" ]; then
        local cached_src
        cached_src="$(grep '^CMAKE_HOME_DIRECTORY:' "$build/CMakeCache.txt" | cut -d= -f2-)"
        if [ "$cached_src" != "$MBEDTLS_SRC_DIR" ]; then
            echo "deps: stale mbedTLS build cache ($cached_src), wiping $build"
            rm -rf "$build"
        fi
    fi
    cmake -S "$MBEDTLS_SRC_DIR" -B "$build" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DENABLE_TESTING=OFF \
        -DENABLE_PROGRAMS=OFF \
        -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
        -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
        "$@"
    cmake --build "$build" -j"${JOBS:-$(nproc)}"
    cmake --install "$build"
    echo "deps: mbedTLS ready at $prefix"
}

if [ "$WANT_MBED_HOST" = "1" ]; then
    build_mbedtls_variant "$MBEDTLS_HOST_BUILD" "$GOLDFISH_NEXUS_MBEDTLS_HOST"
fi

if [ "$WANT_MBED_ARM" = "1" ]; then
    build_mbedtls_variant "$MBEDTLS_ARM_BUILD" "$GOLDFISH_NEXUS_MBEDTLS_ARM" \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/components/nexus5/toolchain-armhf.cmake"
fi
