# Build, test and device workflow

All generated output goes under the selected target root
`GOLDFISH_NEXUS_TMP` (default `/tmp/goldfish-nexus`) in
`artifacts/{build,deps,tests}`; persistent SHA-256-pinned downloads
live in the checkout's `artifacts/downloads/` (see `artifacts/README.md`,
`scripts/README.md`).  Never leave generated files in the source tree.

## Host (simulator-first)

```sh
bash scripts/build-deps.sh        # pinned LVGL/libwally/mbedTLS/busybox/e2fsck
bash scripts/build-sim.sh         # -> $GOLDFISH_NEXUS_TMP/artifacts/build/pio/sim/program
bash scripts/run-sim.sh           # interactive X11 window (set DISPLAY)
bash scripts/run-sim.sh --shots   # 223 deterministic PPM frames
bash scripts/run-tests.sh         # SeedKeeper C tests + 182 PlatformIO unit tests
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 122 e2e
bash scripts/test-sync-upstream.sh   # disposable upstream-sync regression tests
```

Wrappers source `scripts/env.sh`; set `GOLDFISH_NEXUS_PIO_BIN` to reuse
an existing PlatformIO.  Non-build callers can set
`GOLDFISH_NEXUS_ENV_NO_MKDIR=1` when sourcing `env.sh`.

## Nexus 5 target (Linux 7.3 only)

The kernel comes from the shared `../linux` tree (`KERNEL_TREE`) driven
through `scripts/build-kernel.sh` (branch
`qcom-msm8974-7.3.y-wipe`, `components/nexus5/kernel-configs/7.3.config`,
`all.banlist` enforced).  The signer is a static ARM CMake build
(`components/goldfish/`).

```sh
bash scripts/build-image.sh --dev       # goldfish-nexus-bare-7.3-dev.img
bash scripts/build-image.sh --release   # goldfish-nexus-bare-7.3-release.img
SKIP_KERNEL=1 bash scripts/build-image.sh --dev   # reuse the built kernel
fastboot boot artifacts/goldfish-nexus-bare-7.3-dev.img   # dev: NEVER flash boot
```

Release images are delivered to `recovery` only, and only when told.
Dev images include the bare serial shell, busybox, `--selftest`
(`vectors`, `cam`, `sk <PIN>`) and `/tmp/kern/ui_cmd` FIFO hooks
(`goto`, `screen`, `short`, `long`, `scanstats`, `preview`, SeedKeeper
flow commands).  Start the delivered signer only from a complete
power-off with USB disconnected; heavy dev uses no-wipe kernels.

Returning a running dev device to fastboot: clear the wipe marker
first (`devmem 0x100f0000 32 0` in the busybox shell), then use
`scripts/dev/reboot-fastboot.sh` (native reboot with adb fallback).
Device helpers from kern-nexus, adapted for goldfish fastboot/recovery
images, live in `scripts/dev/` (see its README).

## Upstream sync

`firmware/` follows upstream Goldfish via `git subtree` with the full
repo kept as a bare mirror in `artifacts/downloads/goldfish.git`:

```sh
bash scripts/sync-upstream.sh [--fetch] [--ref REF]   # merge, never reset
bash scripts/goldfish-worktree.sh [ref]               # temporary full-tree worktree
```

Split commits live in the project's private ref
`refs/goldfish-nexus/firmware-split`; repeated/older/outside-only
syncs are no-ops and conflicts leave standard Git merge state.  Full
semantics and recovery steps: `provenance.md`.
