#!/usr/bin/env bash
# Install (or update) the pinned Ubuntu 26.04 release-build toolchain from
# the snapshot.ubuntu.com archive using scripts/setup-toolchain.conf.
#
#   bash scripts/setup-toolchain.sh            install pinned packages
#   bash scripts/setup-toolchain.sh --update   refresh snapshot/package pins
#                                              in setup-toolchain.conf from a
#                                              fresh snapshot (conf only; run
#                                              again without --update to
#                                              install the new pins)
#
# UBUNTU_SNAPSHOT may override the snapshot ID for --update; otherwise the
# current UTC time is used.  GOLDFISH_SETUP_TOOLCHAIN_CONF may point at an
# alternate config file.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONF="${GOLDFISH_SETUP_TOOLCHAIN_CONF:-$SCRIPT_DIR/setup-toolchain.conf}"

usage() {
    awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
}

UPDATE=0
case "${1:-}" in
    "") ;;
    --update) UPDATE=1 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "setup-toolchain: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
esac
[ -f "$CONF" ] || { echo "setup-toolchain: missing config $CONF" >&2; exit 1; }
env_snapshot="${UBUNTU_SNAPSHOT:-}"
# shellcheck source=setup-toolchain.conf
source "$CONF"

APT_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-toolchain-apt.XXXXXX")"
trap 'rm -rf "$APT_ROOT"' EXIT
mkdir -p "$APT_ROOT/lists/partial" "$APT_ROOT/cache/archives/partial"
chmod -R a+rwX "$APT_ROOT"

SUDO=()
if [ "$(id -u)" -ne 0 ]; then
    SUDO=(sudo)
fi

apt_opts() {
    APT_OPTS=(
        -o "Dir::Etc::sourcelist=$APT_ROOT/sources.list"
        -o "Dir::Etc::sourceparts=-"
        -o "Dir::State::lists=$APT_ROOT/lists"
        -o "Dir::Cache=$APT_ROOT/cache"
        -o "APT::Get::List-Cleanup=0"
    )
}

write_sources() {
    local snapshot="$1" suite
    : > "$APT_ROOT/sources.list"
    for suite in $UBUNTU_SUITES; do
        printf 'deb [signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/%s/ %s %s\n' \
            "$snapshot" "$suite" "$UBUNTU_COMPONENTS" >> "$APT_ROOT/sources.list"
    done
    chmod a+r "$APT_ROOT/sources.list"
    apt_opts
}

apt_update() {
    "${SUDO[@]}" apt-get "${APT_OPTS[@]}" update
}

if [ "$UPDATE" = "1" ]; then
    new_snapshot="${env_snapshot:-$(date -u +%Y%m%dT%H%M%SZ)}"
    write_sources "$new_snapshot"
    apt_update
    new_packages=()
    for spec in "${TOOLCHAIN_PACKAGES[@]}"; do
        pkg="${spec%%=*}"
        ver="$("${SUDO[@]}" apt-cache "${APT_OPTS[@]}" policy "$pkg" | \
            sed -n 's/^  Candidate: //p' | head -1)"
        if [ -z "$ver" ] || [ "$ver" = "(none)" ]; then
            echo "setup-toolchain: no candidate for $pkg in snapshot $new_snapshot" >&2
            exit 1
        fi
        new_packages+=("$pkg=$ver")
    done
    {
        cat <<'HDR'
# Pinned Ubuntu 26.04 release-build toolchain.
# Refresh package pins/snapshot with: bash scripts/setup-toolchain.sh --update
HDR
        printf 'UBUNTU_SNAPSHOT="%s"\n' "$new_snapshot"
        printf 'UBUNTU_SUITES="%s"\n' "$UBUNTU_SUITES"
        printf 'UBUNTU_COMPONENTS="%s"\n' "$UBUNTU_COMPONENTS"
        echo 'TOOLCHAIN_PACKAGES=('
        for spec in "${new_packages[@]}"; do
            printf '    "%s"\n' "$spec"
        done
        echo ')'
    } > "$CONF.tmp"
    mv -f "$CONF.tmp" "$CONF"
    echo "setup-toolchain: updated $CONF to snapshot $new_snapshot"
    echo "setup-toolchain: review/install with: bash scripts/setup-toolchain.sh"
    exit 0
else
    write_sources "$UBUNTU_SNAPSHOT"
    apt_update
fi

"${SUDO[@]}" apt-get "${APT_OPTS[@]}" install -y --no-install-recommends \
    "${TOOLCHAIN_PACKAGES[@]}"

# Verify exact package versions rather than trusting apt output.
for spec in "${TOOLCHAIN_PACKAGES[@]}"; do
    pkg="${spec%%=*}"
    want="${spec#*=}"
    got="$(dpkg-query -W -f='${Version}' "$pkg")"
    if [ "$got" != "$want" ]; then
        echo "toolchain: $pkg is $got, expected $want" >&2
        exit 1
    fi
done

echo "toolchain pinned: Ubuntu 26.04 snapshot $UBUNTU_SNAPSHOT"
arm-linux-gnueabihf-gcc --version | head -1
arm-linux-gnueabihf-ld --version | head -1
make --version | head -1
python3 --version
