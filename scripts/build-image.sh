#!/usr/bin/env bash
# Build a bare-init boot image for goldfish-nexus: goldfish-nexus (with
# in-process camd) as /init in a minimal initramfs on the selected kernel.
# Packed by scripts/bootimg.py with the measured hammerhead header defaults.
#
#   bash scripts/build-image.sh [--dev|--release] [--kernel 3.4|6.16|7.3]
#                                    [--autostart] [--no-autostart]
#                                    [--no-busybox] [--no-publish] [--clean]
#
#   --kernel 3.4|6.16|7.3 (or branch name)  kernel to build and boot
#                          (default 7.3, or GF_KERNEL).  All kernels live in
#                          the shared ../linux tree (KERNEL_TREE) on their
#                          branch (airgap-cam-wipe /
#                          qcom-msm8974-6.16.y-wipe /
#                          qcom-msm8974-7.3.y-wipe).
#   --dev      shell + busybox, 3.4 no-wipe / 6.16+7.3 early-wipe kernel
#              (default) -> artifacts/goldfish-nexus-bare-<kind>-dev.img(+.manifest)
#   --release  no shell, no busybox shell, wipe-enabled kernel
#              -> artifacts/goldfish-nexus-bare-<kind>-release.img(+.manifest)
#   --autostart  skip the Vol+ gate (dev default; --no-autostart re-enables)
#   --no-publish build only into $GOLDFISH_NEXUS_BUILD/boot-goldfish-bare-<kind>-{dev,release}.img
#   --clean  wipe this variant's kernel out dir, goldfish build dir,
#            ramdisk work dir and the ARM dep installs first, then build
#            from source.  Sibling entries below artifacts/ are preserved.
#
# Env still honored: KERNEL_TREE, KERNEL_ALLOW_DIRTY, GF_BARE_PERSIST,
# GF_BARE_GATE_MS, SKIP_KERNEL, SKIP_GOLDFISH, JOBS.  The dev image is for
# `fastboot boot` testing; never flash it.  Release images go to recovery.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

usage() { awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"; }
VARIANT=dev
PUBLISH=1
CLEAN=0
KERNEL_KIND="${GF_KERNEL:-7.3}"
while [ $# -gt 0 ]; do
    arg="$1"
    case "$arg" in
        --dev) VARIANT=dev ;;
        --release) VARIANT=release ;;
        --kernel) shift; KERNEL_KIND="${1:-}" ;;
        --kernel=*) KERNEL_KIND="${arg#*=}" ;;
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
gf_kernel_kind_normalize "$KERNEL_KIND" || exit 2
export KERNEL_BRANCH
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

FW_SRC="$ROOT/components/camera/fw/cpp_firmware_v1_2_0.fw"
KSUFFIX="-$KERNEL_KIND"
PUBLISH_NAME="bare-$KERNEL_KIND-$VARIANT"
KERNEL_OUT_BARE="${KERNEL_OUT_BARE:-$GOLDFISH_NEXUS_BUILD/ko-bare$KSUFFIX}"
GOLDFISH_BIN="$GOLDFISH_NEXUS_BUILD/goldfish-nexus-$VARIANT-$KERNEL_KIND"
GOLDFISH_BUILD_DIR="$GOLDFISH_NEXUS_BUILD/gf$KSUFFIX-$VARIANT"
WORK="$GOLDFISH_NEXUS_BUILD/bare-rd$KSUFFIX-$VARIANT"
OUT="$GOLDFISH_NEXUS_BUILD/boot-goldfish-bare$KSUFFIX-${VARIANT}.img"
MANIFEST="$OUT.manifest"

if [ "$CLEAN" = "1" ]; then
    if [ "${SKIP_KERNEL:-0}" = "1" ] || [ "${SKIP_GOLDFISH:-0}" = "1" ]; then
        echo "build-image: --clean conflicts with SKIP_KERNEL/SKIP_GOLDFISH (unsetting both)" >&2
        SKIP_KERNEL=0; SKIP_GOLDFISH=0
    fi
    gf_clean_target "$KERNEL_OUT_BARE" "$GOLDFISH_BUILD_DIR" "$WORK" \
        "$GOLDFISH_NEXUS_BUILD/busybox-armhf" "$GOLDFISH_NEXUS_BUILD/fsck-armhf" \
        "$GOLDFISH_NEXUS_BUILD/busybox-src" "$GOLDFISH_NEXUS_BUILD/e2fsprogs-src" \
        "$GOLDFISH_BIN" "$OUT"
    bash "$ROOT/scripts/build-deps.sh" --only arm --clean >/dev/null
fi
bash "$ROOT/scripts/build-deps.sh" --only arm >/dev/null

if [ "${SKIP_KERNEL:-0}" != "1" ]; then
    export KERNEL_OUT="$KERNEL_OUT_BARE"
    export KERNEL_TREE
    if [ "$KERNEL_KIND" = "3.4" ]; then
        if [ "$VARIANT" = "release" ]; then
            bash scripts/build-kernel.sh --kernel 3.4 --wipe
        else
            bash scripts/build-kernel.sh --kernel 3.4 --no-wipe
        fi
    else
        bash scripts/build-kernel.sh --kernel "$KERNEL_KIND"
    fi
fi
KERNEL_IMG="$KERNEL_OUT_BARE/arch/arm/boot/zImage-dtb"
[ -f "$KERNEL_IMG" ] || { echo "no bare kernel at $KERNEL_IMG (unset SKIP_KERNEL)" >&2; exit 1; }
echo "bare kernel: $KERNEL_KIND ($VARIANT)"

if [ "${SKIP_GOLDFISH:-0}" != "1" ]; then
    bash scripts/build-goldfish.sh --kernel "$KERNEL_KIND" "--$VARIANT"
fi
[ -x "$GOLDFISH_BIN" ] || { echo "no goldfish binary at $GOLDFISH_BIN (unset SKIP_GOLDFISH)" >&2; exit 1; }

# Minimal initramfs: goldfish-nexus as /init, the CPP firmware where the
# kernel's firmware loader looks (/lib/firmware in the rootfs), empty
# mountpoints, and the few static nodes the kernel/console needs before
# PID 1 mounts devtmpfs.  cpio is written with the kernel's own
# gen_init_cpio so device-node entries need no root privileges.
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
dir /data/kern 700 0 0
dir /data/local 755 0 0
dir /data/local/tmp 755 0 0
dir /tmp 755 0 0
dir /tmp/kern 700 0 0
dir /lib 755 0 0
dir /lib/firmware 755 0 0
file /init $GOLDFISH_BIN 755 0 0
EOL
if [ -f "$FW_SRC" ]; then
    echo "file /lib/firmware/cpp_firmware_v1_2_0.fw $FW_SRC 644 0 0" >> "$LIST"
    echo "bare firmware: CPP firmware included ($FW_SRC)"
else
    echo "bare firmware: $FW_SRC missing" >&2; exit 1
fi

BUSYBOX_BIN="$GOLDFISH_NEXUS_BUILD/busybox-armhf"
FSCK_BIN="$GOLDFISH_NEXUS_BUILD/fsck-armhf"
if [ "${BARE_BUSYBOX:-1}" = "1" ] && [ ! -x "$FSCK_BIN" ]; then
    bash "$ROOT/scripts/build-fsck.sh"
fi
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
                           cpio hexedit i2cget i2cset devmem setsid seq yes rx sx mkfs.ext2 \
                           gzip zcat bzip2 bunzip2 bzcat xz unxz lzma unlzma xzcat lzcat \
                           hd strings stty tty clear reset less more tee cmp diff env \
                           printenv whoami which readlink realpath basename dirname expr \
                           sort split tac uniq cut paste comm sha1sum sha512sum cksum \
                           chown chgrp mknod mkfifo mktemp rmdir unlink usleep date \
                           flock watchdog pgrep pkill mountpoint getopt lsusb blkid \
                           fallocate fstrim test true false printf; do
                    echo "slink /bin/$app busybox 777 0 0"
                done
                if [ -x "$FSCK_BIN" ]; then
                    echo "file /bin/fsck.ext2 $FSCK_BIN 755 0 0"
                fi
            } >> "$LIST"
            echo "bare image: busybox included ($BUSYBOX_BIN)"
        else
            {
                echo "dir /sbin 755 0 0"
                echo "file /sbin/busybox $BUSYBOX_BIN 755 0 0"
                echo "slink /sbin/mkfs.ext2 busybox 777 0 0"
                if [ -x "$FSCK_BIN" ]; then
                    echo "file /sbin/fsck.ext2 $FSCK_BIN 755 0 0"
                fi
            } >> "$LIST"
            echo "bare image: busybox mkfs/fsck-only included"
        fi
    fi
fi

"$WORK/gen_init_cpio" "$LIST" | gzip -9 > "$WORK/ramdisk.cpio.gz"

BARE_EXTRA_CMDLINE="kern_bare.persist=${GF_BARE_PERSIST:-cache}"
[ "${BARE_AUTOSTART:-0}" = "1" ] && BARE_EXTRA_CMDLINE="$BARE_EXTRA_CMDLINE kern_bare.autostart=1"
[ -n "${GF_BARE_GATE_MS:-}" ] && BARE_EXTRA_CMDLINE="$BARE_EXTRA_CMDLINE kern_bare.gate_ms=$GF_BARE_GATE_MS"
echo "bare cmdline extra: $BARE_EXTRA_CMDLINE"
PACK_ARGS=(--extra-cmdline "$BARE_EXTRA_CMDLINE")
if [ "$KERNEL_KIND" != "3.4" ]; then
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
{
    echo "image: $(basename "$OUT")"
    echo "kernel: $KERNEL_KIND"
    echo "variant: $VARIANT"
    echo "sha256: $(sha256sum "$OUT" | cut -d" " -f1)"
    printf "pack_args:"
    for _arg in "${PACK_ARGS[@]}"; do
        printf " '%s'" "$_arg"
    done
    printf "\n"
    python3 "$ROOT/scripts/image-fingerprint.py" "$OUT"
} > "$MANIFEST"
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
