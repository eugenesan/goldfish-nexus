#!/usr/bin/env bash
# Build the hammerhead Linux 7.3 kernel (LTS, supported until end of 2028)
# from the shared ../linux tree using the tracked minimal defconfig
# components/nexus5/kernel-configs/7.3.config (borrowed from kern-nexus).
#
#   bash scripts/build-kernel.sh [--dev|--release] [--config]
#                                [--save-config] [--clean]
#                                [--out DIR] [--jobs N] [--tree DIR]
#
# --release (default) uses 7.3.config (wipe-on-poweroff kernel);
# --dev uses 7.3-dev.config (same but CONFIG_QCOM_RAM_WIPE_ON_POWEROFF
# off: dev poweroff/reboot must not detour through the wipe boot).
#
# Env: KERNEL_TREE, KERNEL_OUT, JOBS, CROSS, CCACHE_DISABLE,
#      KERNEL_ALLOW_DIRTY.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"

usage() { awk 'NR==1 {next} /^#/ {sub(/^#[ ]?/,""); print; next} {exit}' "$0"; }

CLEAN=0
VARIANT=release
CONFIG_ONLY=0
SAVE_CONFIG=0
OUT="${KERNEL_OUT:-}"
JOBS=""
while [ $# -gt 0 ]; do
    case "$1" in
        --clean) CLEAN=1 ;;
        --dev) VARIANT=dev ;;
        --release) VARIANT=release ;;
        --config) CONFIG_ONLY=1 ;;
        --save-config) SAVE_CONFIG=1 ;;
        --out) shift; OUT="${1:-}" ;;
        --out=*) OUT="${1#*=}" ;;
        --jobs) shift; JOBS="${1:-}" ;;
        --jobs=*) JOBS="${1#*=}" ;;
        --tree) shift; export KERNEL_TREE="${1:-}" ;;
        --tree=*) export KERNEL_TREE="${1#*=}" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "build-kernel: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

gf_kernel_resolve_tree || exit 1

# Reproducible kernel build inputs: fixed timestamp from the kernel
# commit, fixed user/host, C locale (KBUILD_BUILD_TIMESTAMP ends up in
# UTS_VERSION and the logical image hash).
SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$KERNEL_TREE" log -1 --format=%ct 2>/dev/null || date +%s)}"
export SOURCE_DATE_EPOCH LC_ALL=C
KBUILD_BUILD_TIMESTAMP="${KBUILD_BUILD_TIMESTAMP:-$(date -u -d "@$SOURCE_DATE_EPOCH" '+%a %b %d %H:%M:%S UTC %Y' 2>/dev/null || echo "@$SOURCE_DATE_EPOCH")}"
KBUILD_BUILD_USER="${KBUILD_BUILD_USER:-goldfish}"
KBUILD_BUILD_HOST="${KBUILD_BUILD_HOST:-goldfish}"
# Keep the kernel release string independent of git history/tags: CI clones the
# kernel shallow (no tags) while local dev trees have full history; with
# CONFIG_LOCALVERSION_AUTO off, an explicitly set LOCALVERSION also suppresses
# setlocalversion's "+" suffix for non-tagged commits.
LOCALVERSION=""
export KBUILD_BUILD_TIMESTAMP KBUILD_BUILD_USER KBUILD_BUILD_HOST LOCALVERSION
# ccache includes SOURCE_DATE_EPOCH in its cache key.  build-image.sh sets
# SOURCE_DATE_EPOCH from the outer commit and exports it, so every new outer
# commit changed the epoch and invalidated every kernel object, even though the
# kernel only uses it above to compute KBUILD_BUILD_TIMESTAMP (which ccache
# does not key on; only the version string objects change).  Keep the epoch
# out of the compiler environment; the parent build-image shell still uses its
# own SOURCE_DATE_EPOCH for the initramfs and manifest.
unset SOURCE_DATE_EPOCH

OUT="${OUT:-$GOLDFISH_NEXUS_BUILD/ko-$VARIANT}"
if [ "$VARIANT" = "dev" ]; then
    CFG="$ROOT/components/nexus5/kernel-configs/7.3-dev.config"
else
    CFG="$ROOT/components/nexus5/kernel-configs/7.3.config"
fi

CROSS="${CROSS:-arm-linux-gnueabihf-}"
CCACHE_BIN=""
if [ "${CCACHE_DISABLE:-0}" != "1" ] && command -v ccache >/dev/null 2>&1; then
    CCACHE_BIN="ccache "
fi
JOBS="${JOBS:-$(nproc)}"
# Keep Kconfig output independent of host-only probes: the kernel is C-only
# (no Rust), but Kconfig still records the host rustc version and hides
# DRM_MSM_VALIDATE_XML depending on whether python3 can import lxml.  Pin both
# probes so local (rustc/lxml present) and CI (different/absent tools) embed the
# same .config/IKCONFIG and produce byte-identical kernels.  python3 -S is fine
# here: build helpers only need stdlib (this config has LTO off).
# Also map the source/output paths in debug info: vmlinux is linked with
# --build-id=sha1, which hashes the debug sections, so absolute build paths
# would otherwise change the kernel even when all loadable code is identical.
KCFLAGS="-ffile-prefix-map=$KERNEL_TREE=/kernel -ffile-prefix-map=$OUT=/build"
MAKE_ARGS=(-C "$KERNEL_TREE" O="$OUT" ARCH=arm CROSS_COMPILE="$CROSS"
           CC="${CC:-${CCACHE_BIN}${CROSS}gcc}"
           HOSTCC="${HOSTCC:-${CCACHE_BIN}gcc}"
           RUSTC=false BINDGEN=false PAHOLE=false "PYTHON3=python3 -S"
           KCFLAGS="$KCFLAGS" KAFLAGS="$KCFLAGS")

if [ "$CLEAN" = "1" ]; then
    gf_clean_target "$OUT"
fi
mkdir -p "$OUT"

if [ "$SAVE_CONFIG" = "1" ]; then
    [ -f "$OUT/.config" ] || { echo "no $OUT/.config to save" >&2; exit 1; }
    make "${MAKE_ARGS[@]}" savedefconfig >"$OUT.savedefconfig.log" 2>&1
    cp -f "$OUT/defconfig" "$CFG"
    echo "saved minimal defconfig -> $CFG"
    exit 0
fi

[ -f "$CFG" ] || { echo "no kernel config at $CFG" >&2; exit 1; }
cp -f "$CFG" "$OUT/.config"
echo "kernel(7.3-$VARIANT): tree $KERNEL_TREE (branch $KERNEL_BRANCH)"
echo "kernel(7.3-$VARIANT): config $CFG -> $OUT"
make "${MAKE_ARGS[@]}" olddefconfig >"$OUT.config.log" 2>&1 \
    || { tail -25 "$OUT.config.log"; exit 1; }

# Enforce the air-gap kernel-config banlist on the resolved config.
BANLIST="$ROOT/components/nexus5/kernel-configs/all.banlist"
[ -f "$BANLIST" ] || { echo "build-kernel: missing $BANLIST" >&2; exit 1; }
banned="$(awk -F= '/^CONFIG_[A-Za-z0-9_]+=[ym]$/ {print $1}' "$OUT/.config" \
    | grep -E -f <(grep -Ev '^[[:space:]]*(#|$)' "$BANLIST") || true)"
if [ -n "$banned" ]; then
    echo "build-kernel: forbidden kernel config symbol(s) enabled (all.banlist):" >&2
    while IFS= read -r sym; do
        [ -n "$sym" ] || continue
        grep -E "^${sym}=" "$OUT/.config" >&2 || true
    done <<< "$banned"
    exit 1
fi

# Required wipe/memory-safety options: olddefconfig silently drops unknown
# or unavailable symbols, so verify them explicitly (a branch without the
# wipe code must not build a "release" image that believes it wipes).
[ -f "$KERNEL_TREE/arch/arm/mach-qcom/wipe.c" ] || {
    echo "build-kernel: $KERNEL_TREE has no arch/arm/mach-qcom/wipe.c (RAM wipe code missing)" >&2
    exit 1; }
grep -q "qcom_wipe_poweroff" "$KERNEL_TREE/arch/arm/mach-qcom/wipe.c" || {
    echo "build-kernel: wipe.c lacks qcom_wipe_poweroff" >&2
    exit 1; }
required=(CONFIG_QCOM_RAM_WIPE CONFIG_INIT_ON_FREE_DEFAULT_ON CONFIG_INIT_ON_ALLOC_DEFAULT_ON
          CONFIG_UNIX CONFIG_MEMFD_CREATE
          CONFIG_POWER_SUPPLY CONFIG_BATTERY_MAX17040 CONFIG_CHARGER_QCOM_SMBB
          CONFIG_CHARGER_BQ24190 CONFIG_EXTCON CONFIG_EXTCON_QCOM_SPMI_MISC
          CONFIG_SOFTLOCKUP_DETECTOR CONFIG_HARDLOCKUP_DETECTOR
          CONFIG_HARDLOCKUP_DETECTOR_BUDDY CONFIG_BOOTPARAM_HARDLOCKUP_PANIC)
if [ "$VARIANT" = "release" ]; then
    required+=(CONFIG_QCOM_RAM_WIPE_ON_POWEROFF CONFIG_PANIC_ON_OOPS)
fi
for sym in "${required[@]}"; do
    grep -qx "$sym=y" "$OUT/.config" || {
        echo "build-kernel: required kernel option $sym is not enabled in $OUT/.config" >&2
        exit 1; }
done
for opt in CONFIG_BOOTPARAM_SOFTLOCKUP_PANIC=1; do
    grep -qx "$opt" "$OUT/.config" || {
        echo "build-kernel: required kernel option $opt is not set in $OUT/.config" >&2
        exit 1; }
done
grep -qx '# CONFIG_LOCALVERSION_AUTO is not set' "$OUT/.config" || {
    echo "build-kernel: CONFIG_LOCALVERSION_AUTO must be disabled for reproducible kernel version strings" >&2
    exit 1; }
# Guard the host-only Kconfig probes pinned above: otherwise a developer
# machine with rustc/lxml and a CI runner with different versions embed
# different .config data (IKCONFIG) and produce different kernel bytes.
grep -qx 'CONFIG_RUSTC_VERSION=0' "$OUT/.config" || {
    echo "build-kernel: host rustc probe leaked into .config (RUSTC_VERSION)" >&2
    exit 1; }
grep -qx 'CONFIG_PAHOLE_VERSION=0' "$OUT/.config" || {
    echo "build-kernel: host pahole probe leaked into .config" >&2
    exit 1; }
if grep -qx '# CONFIG_DRM_MSM_VALIDATE_XML is not set' "$OUT/.config"; then
    echo "build-kernel: host python lxml probe leaked into .config (DRM_MSM_VALIDATE_XML)" >&2
    exit 1
fi

if [ "$VARIANT" = "release" ]; then
    grep -qx "# CONFIG_QCOM_RAM_WIPE_TEST_TRIGGER is not set" "$OUT/.config" || {
        echo "build-kernel: release build must not enable the wipe test trigger" >&2
        exit 1; }
fi

if [ "$CONFIG_ONLY" = "1" ]; then
    echo "kernel(7.3-$VARIANT): config only -> $OUT/.config"
    exit 0
fi

make "${MAKE_ARGS[@]}" -j"$JOBS" zImage dtbs >"$OUT.build.log" 2>&1 \
    || { tail -30 "$OUT.build.log"; exit 1; }
ZIMAGE="$OUT/arch/arm/boot/zImage"
DTB="$OUT/arch/arm/boot/dts/qcom/qcom-msm8974-lge-nexus5-hammerhead.dtb"
[ -f "$ZIMAGE" ] || { echo "missing $ZIMAGE (see $OUT.build.log)" >&2; exit 1; }
[ -f "$DTB" ] || { echo "missing $DTB (see $OUT.build.log)" >&2; exit 1; }
cat "$ZIMAGE" "$DTB" > "$OUT/arch/arm/boot/zImage-dtb"
[ -f "$OUT/arch/arm/boot/zImage-dtb" ] || {
    echo "missing $OUT/arch/arm/boot/zImage-dtb (see $OUT.build.log)" >&2
    exit 1
}
echo "kernel(7.3-$VARIANT): $OUT/arch/arm/boot/zImage-dtb"
