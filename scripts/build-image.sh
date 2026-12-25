#!/usr/bin/env bash
# Build a bare-init boot image for goldfish-nexus: goldfish-nexus (with
# in-process camd) as /init in a minimal initramfs on Linux 7.3.
# Packed by scripts/bootimg.py with the measured hammerhead header defaults.
#
#   bash scripts/build-image.sh [--dev|--release]
#                                    [--autostart] [--no-autostart]
#                                    [--no-busybox] [--no-publish] [--clean]
#
# Target kernel is Linux 7.3 only (LTS, supported until end of 2028) from the
# shared ../linux tree (KERNEL_TREE), branch qcom-msm8974-7.3.y-wipe.
#   --dev      shell + busybox, no-wipe kernel (poweroff does not detour
#              through the wipe boot; see 7.3-dev.config)
#              (default) -> artifacts/goldfish-nexus-bare-dev.img(+.manifest)
#   --release  no shell, no busybox, wipe-on-poweroff kernel
#              -> artifacts/goldfish-nexus-bare-release.img(+.manifest)
#   --autostart  skip the Vol+ gate (dev default; --no-autostart re-enables)
#   --no-publish build only into $GOLDFISH_NEXUS_BUILD/boot-goldfish-bare-{dev,release}.img
#   --clean  wipe this variant's kernel out dir, goldfish build dir,
#            ramdisk work dir and the ARM dep installs first, then build
#            from source.  Sibling entries below artifacts/ are preserved.
#
# Env still honored: KERNEL_TREE, KERNEL_ALLOW_DIRTY, GF_BARE_GATE_MS,
# SKIP_KERNEL, SKIP_GOLDFISH, JOBS.  The dev image is for
# `fastboot boot` testing; never flash it.  Release images go to recovery.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

usage() { awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"; }
VARIANT=dev
PUBLISH=1
CLEAN=0
while [ $# -gt 0 ]; do
    arg="$1"
    case "$arg" in
        --dev) VARIANT=dev ;;
        --release) VARIANT=release ;;
        --autostart) BARE_AUTOSTART=1 ;;
        --no-autostart) BARE_AUTOSTART=0 ;;
        --no-busybox) BARE_BUSYBOX=0 ;;
        --clean) CLEAN=1 ;;
        --no-publish) PUBLISH=0 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "build-image: unknown argument '$arg'" >&2; usage >&2; exit 2 ;;
    esac
    shift
done
export KERNEL_BRANCH="qcom-msm8974-7.3.y-wipe"
if [ "$VARIANT" = "release" ]; then
    if [ "${BARE_AUTOSTART:-0}" = "1" ]; then
        echo "build-image: --autostart conflicts with --release" >&2
        usage >&2; exit 2
    fi
    export BARE_AUTOSTART=0
else
    # Dev builds autostart by default (no button press needed to boot);
    # --no-autostart or BARE_AUTOSTART=0 re-enables the gate.
    export BARE_AUTOSTART="${BARE_AUTOSTART:-1}"
fi

SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || date +%s)}"
export SOURCE_DATE_EPOCH LC_ALL=C
PUBLISH_NAME="bare-$VARIANT"
KERNEL_OUT_BARE="${KERNEL_OUT_BARE:-$GOLDFISH_NEXUS_BUILD/ko-bare-$VARIANT}"
GOLDFISH_BIN="$GOLDFISH_NEXUS_BUILD/goldfish-nexus-$VARIANT"
GOLDFISH_BUILD_DIR="$GOLDFISH_NEXUS_BUILD/gf-$VARIANT"
WORK="$GOLDFISH_NEXUS_BUILD/bare-rd-$VARIANT"
OUT="$GOLDFISH_NEXUS_BUILD/boot-goldfish-bare-${VARIANT}.img"
MANIFEST="$OUT.manifest"

if [ "$CLEAN" = "1" ]; then
    if [ "${SKIP_KERNEL:-0}" = "1" ] || [ "${SKIP_GOLDFISH:-0}" = "1" ]; then
        echo "build-image: --clean conflicts with SKIP_KERNEL/SKIP_GOLDFISH (unsetting both)" >&2
        SKIP_KERNEL=0; SKIP_GOLDFISH=0
    fi
    gf_clean_target "$KERNEL_OUT_BARE" "$GOLDFISH_BUILD_DIR" "$WORK" \
        "$GOLDFISH_NEXUS_BUILD/busybox-armhf" \
        "$GOLDFISH_NEXUS_BUILD/busybox-src" \
        "$GOLDFISH_BIN" "$OUT"
    bash "$ROOT/scripts/build-deps.sh" --only arm --clean >/dev/null
fi
bash "$ROOT/scripts/build-deps.sh" --only arm >/dev/null

if [ "${SKIP_KERNEL:-0}" != "1" ]; then
    export KERNEL_OUT="$KERNEL_OUT_BARE"
    export KERNEL_TREE
    bash scripts/build-kernel.sh "--$VARIANT"
fi
KERNEL_IMG="$KERNEL_OUT_BARE/arch/arm/boot/zImage-dtb"
[ -f "$KERNEL_IMG" ] || { echo "no bare kernel at $KERNEL_IMG (unset SKIP_KERNEL)" >&2; exit 1; }
echo "bare kernel: 7.3 ($VARIANT)"

if [ "${SKIP_GOLDFISH:-0}" != "1" ]; then
    bash scripts/build-goldfish.sh "--$VARIANT"
fi
[ -x "$GOLDFISH_BIN" ] || { echo "no goldfish binary at $GOLDFISH_BIN (unset SKIP_GOLDFISH)" >&2; exit 1; }

# Minimal initramfs: goldfish-nexus as /init, empty mountpoints, and the few
# static nodes the kernel/console needs before PID 1 mounts devtmpfs.  cpio is
# written with the kernel's own gen_init_cpio so device-node entries need no
# root privileges.  Linux 7.3 uses the CAMSS raw camera path (no CPP firmware).
mkdir -p "$WORK"
if [ ! -x "$WORK/gen_init_cpio" ]; then
    GEN_TREE="${KERNEL_TREE:-$ROOT/../linux}"
    [ -f "$GEN_TREE/usr/gen_init_cpio.c" ] || {
        echo "no gen_init_cpio.c in $GEN_TREE (set KERNEL_TREE to the shared ../linux checkout)" >&2; exit 1; }
    gcc -O2 -o "$WORK/gen_init_cpio" "$GEN_TREE/usr/gen_init_cpio.c"
fi
LIST="$WORK/initramfs.list"
cat > "$LIST" <<EOL
dir /proc 755 0 0
dir /sys 755 0 0
dir /dev 755 0 0
nod /dev/console 600 0 0 c 5 1
nod /dev/null 666 0 0 c 1 3
nod /dev/zero 666 0 0 c 1 5
nod /dev/urandom 666 0 0 c 1 9
nod /dev/kmsg 666 0 0 c 1 11
dir /data 755 0 0
dir /data/local 755 0 0
dir /data/local/tmp 755 0 0
dir /tmp 755 0 0
dir /tmp/goldfish 700 0 0
file /init $GOLDFISH_BIN 755 0 0
EOL

BUSYBOX_BIN="$GOLDFISH_NEXUS_BUILD/busybox-armhf"
if [ "${BARE_BUSYBOX:-1}" = "1" ]; then
    [ -x "$BUSYBOX_BIN" ] || bash scripts/build-busybox.sh
    if [ -x "$BUSYBOX_BIN" ]; then
        if [ "$VARIANT" = "dev" ]; then
            {
                echo "dir /bin 755 0 0"
                echo "dir /root 700 0 0"
                echo "file /bin/busybox $BUSYBOX_BIN 755 0 0"
                echo "slink /bin/sh busybox 777 0 0"
                if [ -x "$GOLDFISH_NEXUS_BUILD/reboot-bootloader" ]; then
                    echo "file /bin/reboot-bootloader $GOLDFISH_NEXUS_BUILD/reboot-bootloader 755 0 0"
                fi
                for app in ls cat echo mount umount mkdir rm cp mv ln touch chmod \
                           dmesg ps free sync kill killall pidof id uname sleep \
                           hexdump md5sum sha256sum base64 hostname reboot poweroff halt \
                           grep dd head tail od sed awk xargs find stat du df wc \
                           timeout truncate uptime sysctl top vi tar gunzip unzip \
                           cpio hexedit i2cget i2cset devmem setsid seq yes rx sx \
                           gzip zcat bzip2 bunzip2 bzcat xz unxz lzma unlzma xzcat lzcat \
                           hd strings stty tty clear reset less more tee cmp diff env \
                           printenv whoami which readlink realpath basename dirname expr \
                           sort split tac uniq cut paste comm sha1sum sha512sum cksum \
                           chown chgrp mknod mkfifo mktemp rmdir unlink usleep date \
                           flock watchdog pgrep pkill mountpoint getopt lsusb blkid \
                           fallocate fstrim test true false printf; do
                    echo "slink /bin/$app busybox 777 0 0"
                done
            } >> "$LIST"
            echo "bare image: busybox included ($BUSYBOX_BIN)"
        else
            echo "bare image: release has no busybox (no shell, no storage tools)"
        fi
    fi
fi

"$WORK/gen_init_cpio" -t "$SOURCE_DATE_EPOCH" "$LIST" | gzip -9n > "$WORK/ramdisk.cpio.gz"

BARE_EXTRA_CMDLINE=""
[ "${BARE_AUTOSTART:-0}" = "1" ] && BARE_EXTRA_CMDLINE="goldfish_bare.autostart=1"
[ -n "${GF_BARE_GATE_MS:-}" ] && BARE_EXTRA_CMDLINE="$BARE_EXTRA_CMDLINE goldfish_bare.gate_ms=$GF_BARE_GATE_MS"
echo "bare cmdline extra: $BARE_EXTRA_CMDLINE"
PACK_ARGS=(--extra-cmdline "$BARE_EXTRA_CMDLINE")
if [ "$VARIANT" = "release" ]; then
    # Release: quiet console (warnings/errors only), no earlycon.
    PACK_ARGS+=(--cmdline "console=ttyMSM0,115200n8 androidboot.hardware=hammerhead loop.max_part=7 loglevel=3")
else
    PACK_ARGS+=(--cmdline "console=ttyMSM0,115200n8 earlycon androidboot.hardware=hammerhead loop.max_part=7 loglevel=7")
fi
python3 "$ROOT/scripts/bootimg.py" pack \
    "$KERNEL_IMG" "$WORK/ramdisk.cpio.gz" "$OUT" "${PACK_ARGS[@]}"

image_size=$(stat -c %s "$OUT")
MAX_SIZE=${MAX_SIZE:-23068672}
if [ "$image_size" -gt "$MAX_SIZE" ]; then
    echo "!! boot image is larger than the boot partition ($MAX_SIZE bytes)" >&2
    exit 1
fi
git_rev() {
    local dir="$1" rev
    rev="$(git -C "$dir" rev-parse HEAD 2>/dev/null)" || { echo unknown; return; }
    if [ -n "$(git -C "$dir" status --porcelain --untracked-files=no 2>/dev/null)" ]; then
        rev="$rev-dirty"
    fi
    echo "$rev"
}
if [ "$CLEAN" = "1" ]; then
    tc_gcc="$(${CROSS:-arm-linux-gnueabihf-}gcc --version 2>/dev/null | head -1 || true)"
    tc_ld="$(${CROSS:-arm-linux-gnueabihf-}ld --version 2>/dev/null | head -1 || true)"
    tc_make="$(make --version 2>/dev/null | head -1 || true)"
    tc_py="$(python3 --version 2>&1 || true)"
    tc_id="$(printf '%s\n%s\n%s\n%s\n' "$tc_gcc" "$tc_ld" "$tc_make" "$tc_py" | sha256sum | cut -d' ' -f1 | cut -c1-16)"
    {
        echo "image: $(basename "$OUT")"
        echo "kernel: 7.3 (qcom-msm8974-7.3.y-wipe)"
        echo "variant: $VARIANT"
        echo "outer_commit: $(git_rev "$ROOT")"
        echo "goldfish_commit: $(git_rev "$ROOT/goldfish")"
        echo "kernel_commit: $(git_rev "${KERNEL_TREE:-$ROOT/../linux}")"
        if [ "$VARIANT" = "dev" ]; then
            echo "kernel_config: 7.3-dev.config"
        else
            echo "kernel_config: 7.3.config"
        fi
        echo "source_date_epoch: $SOURCE_DATE_EPOCH"
        echo "toolchain_id: $tc_id"
        echo "toolchain_gcc: $tc_gcc"
        echo "toolchain_ld: $tc_ld"
        echo "toolchain_make: $tc_make"
        echo "toolchain_python: $tc_py"
        echo "sha256: $(sha256sum "$OUT" | cut -d" " -f1)"
        printf "pack_args:"
        for _arg in "${PACK_ARGS[@]}"; do
            printf " '%s'" "$_arg"
        done
        printf "\n"
        python3 "$ROOT/scripts/image-fingerprint.py" "$OUT"
    } > "$MANIFEST"
    echo "manifest: $MANIFEST (clean build)"
else
    rm -f "$MANIFEST"
    echo "manifest: skipped (only --clean builds produce a manifest)"
fi
python3 "$ROOT/scripts/image-fingerprint.py" "$OUT"

publish_image() {
    local name="$1" src="$2"
    local dest_dir="$ROOT/artifacts"
    local dest="$dest_dir/goldfish-nexus-${name}.img"
    local src_manifest="${src}.manifest"
    local dest_manifest="${dest}.manifest"
    [ -f "$src" ] || { echo "publish: no image at $src" >&2; return 1; }
    mkdir -p "$dest_dir"
    if [ -f "$dest" ] && cmp -s "$src" "$dest"; then
        echo "publish: artifacts/goldfish-nexus-${name}.img already current"
    else
        cp -f "$src" "$dest"
        echo "publish: artifacts/goldfish-nexus-${name}.img"
        sha256sum "$dest"
    fi
    if [ -f "$src_manifest" ]; then
        if [ -f "$dest_manifest" ] && cmp -s "$src_manifest" "$dest_manifest"; then
            echo "publish: artifacts/goldfish-nexus-${name}.img.manifest already current"
        else
            cp -f "$src_manifest" "$dest_manifest"
            echo "publish: artifacts/goldfish-nexus-${name}.img.manifest"
        fi
    else
        rm -f "$dest_manifest"
    fi
}

if [ "$PUBLISH" = "1" ]; then
    publish_image "$PUBLISH_NAME" "$OUT"
else
    sha256sum "$OUT"
    echo "bare image: $OUT"
    echo "manifest:   $MANIFEST"
fi
if [ "$VARIANT" = "release" ]; then
    echo "install with: fastboot flash recovery $OUT   (or fastboot boot to test)"
else
    echo "boot with:  fastboot boot $OUT   (never flash)"
fi
