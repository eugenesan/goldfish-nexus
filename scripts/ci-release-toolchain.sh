#!/usr/bin/env bash
# Install the pinned Ubuntu 26.04 release-build toolchain from the
# snapshot.ubuntu.com archive.  Used by the CI release matrix jobs and by
# anyone reproducing a published release hash locally.
#
# The snapshot timestamp and explicit package versions pin the compiler
# (gcc/binutils), make, Python and build dependencies so two independent CI
# runners cannot pull different packages between them.
set -euo pipefail

SNAPSHOT="${UBUNTU_SNAPSHOT:-20261225T000000Z}"
PACKAGES=(
    "build-essential=12.12ubuntu2.26.04.2"
    "ca-certificates=20261130ubuntu0.26.04.1"
    "cmake=4.2.3-2ubuntu2"
    "curl=8.18.0-1ubuntu2.9"
    "git=1:2.53.0-1ubuntu1.2"
    "pkg-config=2.5.1-4"
    "ccache=4.12.3-1"
    "gcc-arm-linux-gnueabihf=4:15.2.0-5ubuntu1"
    "g++-arm-linux-gnueabihf=4:15.2.0-5ubuntu1"
    "gcc-15-arm-linux-gnueabihf=15.2.0-16ubuntu1cross1"
    "g++-15-arm-linux-gnueabihf=15.2.0-16ubuntu1cross1"
    "binutils=2.46-3ubuntu2.2"
    "binutils-arm-linux-gnueabihf=2.46-3ubuntu2.2"
    "make=4.4.1-3"
    "libc6-dev-armhf-cross=2.43-2ubuntu2cross1"
    "bc=1.07.1-4build1"
    "bison=2:3.8.2+dfsg-1ubuntu0.26.04.1"
    "flex=2.6.4-8.2build2"
    "libssl-dev=3.5.5-1ubuntu3.8"
    "libelf-dev=0.194-4"
    "libncurses-dev=6.6+20251231-1"
    "python3=3.14.3-0ubuntu2"
    "bzip2=1.0.8-6ubuntu0.1"
    "gzip=1.14-1~exp2ubuntu1.1"
    "xz-utils=5.8.3-1ubuntu0.1"
    "unzip=6.0-29ubuntu1"
    "cpio=2.15+dfsg-2.1ubuntu0.1"
)

APT_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/goldfish-release-apt.XXXXXX")"
trap 'rm -rf "$APT_ROOT"' EXIT
mkdir -p "$APT_ROOT/lists/partial" "$APT_ROOT/cache/archives/partial"
chmod -R a+rwX "$APT_ROOT"
cat > "$APT_ROOT/sources.list" <<EOF
deb [signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/$SNAPSHOT/ resolute main universe restricted multiverse
deb [signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/$SNAPSHOT/ resolute-updates main universe restricted multiverse
deb [signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/$SNAPSHOT/ resolute-security main universe restricted multiverse
EOF
chmod a+r "$APT_ROOT/sources.list"

APT_OPTS=(
    -o "Dir::Etc::sourcelist=$APT_ROOT/sources.list"
    -o "Dir::Etc::sourceparts=-"
    -o "Dir::State::lists=$APT_ROOT/lists"
    -o "Dir::Cache=$APT_ROOT/cache"
    -o "APT::Get::List-Cleanup=0"
)
if [ "$(id -u)" -eq 0 ]; then
    SUDO=()
else
    SUDO=(sudo)
fi

"${SUDO[@]}" apt-get "${APT_OPTS[@]}" update
"${SUDO[@]}" apt-get "${APT_OPTS[@]}" install -y --no-install-recommends "${PACKAGES[@]}"

# Verify the exact toolchain package versions rather than trusting apt output.
for spec in "${PACKAGES[@]}"; do
    pkg="${spec%%=*}"
    want="${spec#*=}"
    got="$(dpkg-query -W -f='${Version}' "$pkg")"
    if [ "$got" != "$want" ]; then
        echo "toolchain: $pkg is $got, expected $want" >&2
        exit 1
    fi
done

echo "toolchain pinned: Ubuntu 26.04 snapshot $SNAPSHOT"
arm-linux-gnueabihf-gcc --version | head -1
arm-linux-gnueabihf-ld --version | head -1
make --version | head -1
python3 --version
