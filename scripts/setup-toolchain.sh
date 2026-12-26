#!/usr/bin/env bash
# Install (or update) the pinned Ubuntu 26.04 release-build toolchain from
# the snapshot.ubuntu.com archive using scripts/setup-toolchain.conf.
#
#   bash scripts/setup-toolchain.sh            install pinned packages
#   bash scripts/setup-toolchain.sh --update   refresh snapshot/requested pins
#                                              and the resolved full dependency
#                                              lock in setup-toolchain.conf
#                                              from a fresh snapshot (conf only;
#                                              run again without --update to
#                                              install the new pins)
#
# The config stores both the requested toolchain packages and their complete
# resolved dependency closure with exact versions.  Passing the closure
# explicitly to apt-get is required so apt will downgrade/upgrade preinstalled
# runner dependencies instead of keeping newer versions (e.g. PPA git) that
# conflict with the pinned snapshot packages.
#
# UBUNTU_SNAPSHOT may override the snapshot ID for --update; otherwise the
# current UTC time is used.  GOLDFISH_SETUP_TOOLCHAIN_CONF may point at an
# alternate config file.
set -euo pipefail
export LC_ALL=C
export DEBIAN_FRONTEND=noninteractive

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONF="${GOLDFISH_SETUP_TOOLCHAIN_CONF:-$SCRIPT_DIR/setup-toolchain.conf}"

usage() {
    awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"
}

fail() { echo "setup-toolchain: $*" >&2; exit 1; }

UPDATE=0
case "${1:-}" in
    "") ;;
    --update) UPDATE=1 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "setup-toolchain: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
esac
[ -f "$CONF" ] || fail "missing config $CONF"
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

candidate_version() {
    local pkg="$1"
    "${SUDO[@]}" apt-cache "${APT_OPTS[@]}" policy "$pkg" | \
        sed -n 's/^  Candidate: //p' | head -1
}

# Resolve the complete dependency closure for exact requested pins using an
# empty dpkg status so the solver works only from the pinned snapshot (not
# from whatever newer packages happen to be installed on the runner).
resolve_lock() {
    local empty_status="$APT_ROOT/empty.status"
    local sim_out="$APT_ROOT/plan.txt"
    : > "$empty_status"
    chmod a+r "$empty_status"
    "${SUDO[@]}" apt-get "${APT_OPTS[@]}" \
        -o "Dir::State::status=$empty_status" \
        --simulate --yes --no-install-recommends install "$@" > "$sim_out"

    declare -gA RESOLVED_LOCK=()
    local pkg ver
    while read -r pkg ver; do
        [ -n "$pkg" ] || continue
        pkg="${pkg%%:*}"
        if [ -n "${RESOLVED_LOCK[$pkg]:-}" ] && [ "${RESOLVED_LOCK[$pkg]}" != "$ver" ]; then
            fail "conflicting resolved versions for $pkg: ${RESOLVED_LOCK[$pkg]} vs $ver"
        fi
        RESOLVED_LOCK["$pkg"]="$ver"
    done < <(sed -n 's/^Inst \([^ ]*\) (\([^ ]*\).*/\1 \2/p' "$sim_out")

    [ "${#RESOLVED_LOCK[@]}" -gt 0 ] || fail "apt resolver returned an empty package plan"
    local spec req_pkg req_ver
    for spec in "$@"; do
        req_pkg="${spec%%=*}"
        req_ver="${spec#*=}"
        [ "${RESOLVED_LOCK[$req_pkg]:-}" = "$req_ver" ] ||
            fail "resolved lock mismatch for $req_pkg (want $req_ver, got ${RESOLVED_LOCK[$req_pkg]:-none})"
    done
}

if [ "$UPDATE" = "1" ]; then
    new_snapshot="${env_snapshot:-$(date -u +%Y%m%dT%H%M%SZ)}"
    write_sources "$new_snapshot"
    apt_update

    requested=()
    if declare -p TOOLCHAIN_REQUESTED >/dev/null 2>&1; then
        requested=("${TOOLCHAIN_REQUESTED[@]}")
    else
        for spec in "${TOOLCHAIN_PACKAGES[@]}"; do
            requested+=("${spec%%=*}")
        done
    fi
    [ "${#requested[@]}" -gt 0 ] || fail "no requested toolchain packages in $CONF"

    root_pins=()
    for pkg in "${requested[@]}"; do
        ver="$(candidate_version "$pkg")"
        if [ -z "$ver" ] || [ "$ver" = "(none)" ]; then
            fail "no candidate for $pkg in snapshot $new_snapshot"
        fi
        root_pins+=("$pkg=$ver")
    done
    resolve_lock "${root_pins[@]}"

    {
        cat <<'HDR'
# Pinned Ubuntu 26.04 release-build toolchain.
# Refresh snapshot/requested pins and resolved dependency lock with:
#   bash scripts/setup-toolchain.sh --update
# TOOLCHAIN_PACKAGES is the full exact dependency closure of
# TOOLCHAIN_REQUESTED from this snapshot (required for reliable apt downgrades
# on preinstalled CI runners; do not edit the closure manually).
HDR
        printf 'UBUNTU_SNAPSHOT="%s"\n' "$new_snapshot"
        printf 'UBUNTU_SUITES="%s"\n' "$UBUNTU_SUITES"
        printf 'UBUNTU_COMPONENTS="%s"\n' "$UBUNTU_COMPONENTS"
        echo 'TOOLCHAIN_REQUESTED=('
        for pkg in "${requested[@]}"; do
            printf '    "%s"\n' "$pkg"
        done
        echo ')'
        echo 'TOOLCHAIN_PACKAGES=('
        mapfile -t lock_names < <(printf '%s\n' "${!RESOLVED_LOCK[@]}" | sort)
        for pkg in "${lock_names[@]}"; do
            printf '    "%s=%s"\n' "$pkg" "${RESOLVED_LOCK[$pkg]}"
        done
        echo ')'
    } > "$CONF.tmp"
    mv -f "$CONF.tmp" "$CONF"
    echo "setup-toolchain: updated $CONF to snapshot $new_snapshot (${#lock_names[@]} locked packages)"
    echo "setup-toolchain: review/install with: bash scripts/setup-toolchain.sh"
    exit 0
else
    write_sources "$UBUNTU_SNAPSHOT"
    apt_update
fi

# Install the full closure explicitly so apt may change preinstalled dependency
# versions (downgrade/upgrade) to the exact snapshot pins.
"${SUDO[@]}" apt-get "${APT_OPTS[@]}" \
    -o APT::Get::allow-downgrades=true \
    -o Dpkg::Options::=--force-confdef \
    -o Dpkg::Options::=--force-confold \
    install -y --no-install-recommends "${TOOLCHAIN_PACKAGES[@]}"

# Verify every exact pinned version rather than trusting apt output.
for spec in "${TOOLCHAIN_PACKAGES[@]}"; do
    pkg="${spec%%=*}"
    want="${spec#*=}"
    got="$(dpkg-query -W -f='${Version}' "$pkg")"
    if [ "$got" != "$want" ]; then
        fail "$pkg is $got, expected $want"
    fi
done

echo "toolchain pinned: Ubuntu 26.04 snapshot $UBUNTU_SNAPSHOT (${#TOOLCHAIN_PACKAGES[@]} packages)"
arm-linux-gnueabihf-gcc --version | head -1
arm-linux-gnueabihf-ld --version | head -1
make --version | head -1
python3 --version
