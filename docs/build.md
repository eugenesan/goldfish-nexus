# Build, test and device workflow

All generated output goes under the selected target root
`GOLDFISH_NEXUS_TMP` in exactly `artifacts/{build,deps,tests}`; persistent
SHA-256-pinned downloads live in the checkout's `artifacts/downloads/` (see
`artifacts/README.md`, `scripts/README.md`).  The default target root is
`/tmp/goldfish-nexus`; it may also be inside the checkout, e.g.
`GOLDFISH_NEXUS_TMP=.` confines output to `./artifacts/{build,deps,tests}`
and `GOLDFISH_NEXUS_TMP="$PWD/.gf-build"` uses `.gf-build/artifacts/...`.
`--clean` removes only those generated roots/targets and preserves sibling
artifacts.  Generated headers/objects are never written loose into source
files; upstream sources are never modified (`version.h` is under the target
root).

## Host (simulator-first)

```sh
bash scripts/build-deps.sh        # pinned LVGL/libwally/mbedTLS/busybox
bash scripts/build-sim.sh         # -> $GOLDFISH_NEXUS_TMP/artifacts/build/pio/sim/program
bash scripts/run-sim.sh           # interactive X11 window (set DISPLAY)
bash scripts/run-sim.sh --shots   # 228 deterministic PPM frames
bash scripts/run-tests.sh         # 183 Unity tests + SeedKeeper/nexus5 host suites
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 136 e2e
```

The simulator's SeedKeeper card is virtual by default: an in-memory
mock backend (deterministic card, PIN `123456`) under the real
SeedKeeper protocol stack, so the menus work with no reader attached.
For a real card in a USB CCID reader (via pcscd), build with
`bash scripts/build-sim.sh --pcsc` and run with
`GOLDFISH_NFC_PCSC=1 bash scripts/run-sim.sh`.  The Nexus build uses
the phone's BCM2079x NFC directly.

Wrappers source `scripts/env.sh`; set `GOLDFISH_NEXUS_PIO_BIN` to reuse
an existing PlatformIO.  Non-build callers can set
`GOLDFISH_NEXUS_ENV_NO_MKDIR=1` when sourcing `env.sh`.

## GitHub Actions CI

`.github/workflows/ci.yml` runs only on version tag pushes (`v*` or numeric like `0.0.1-rc1`) and manual dispatch (not on every branch push or PR):
- `host`: sparse `goldfish` checkout, simulator build, host unit and e2e
  suites, and two deterministic screenshot runs compared with `diff`;
- `classify`: final release tags matching `v?X.Y.Z` (e.g. `v1.2.3` or
  `1.2.3`) select two isolated builds with ccache disabled; pre-release tags
  such as `v6.0.0-rc2` and manual runs select one build with ccache enabled
  and are **not reproducibility-gated**; malformed version tags fail.
- `release-image`: clones `eugenesan/linux-msm8974` branch
  `qcom-msm8974-7.3.y-wipe`, verifies its HEAD matches the pinned commit in
  `components/nexus5/kernel-commit`, runs `scripts/ci-release-toolchain.sh`
  to install the pinned Ubuntu 26.04 snapshot toolchain, builds
  `--clean --release` per matrix entry on a fresh runner, checks manifest vs
  image SHA-256, uploads `goldfish-nexus-release.img`, its `.manifest`, and
  `SHA256SUMS`, and creates GitHub build-provenance attestations.  For final
  tags the matrix produces two independent artifacts; a separate `publish`
  job compares image, manifest and `SHA256SUMS` byte-for-byte and attests the
  exact compared bytes from build 1 before uploading/publishing.  Actions
  are pinned by commit hash in the workflow.  Tag pushes (including numeric
  tags like `0.0.1-rc1`) also create a GitHub Release; target version
  detection accepts both `v*` and numeric tags.  Pre-release/manual artifacts
  are not reproducibility-gated and may use ccache.  Verify a downloaded artifact with
  `gh attestation verify goldfish-nexus-release.img --repo eugenesan/goldfish-nexus`
  (and likewise for the manifest/SHA256SUMS) plus `sha256sum -c SHA256SUMS`.
  The workflow needs the current outer, goldfish fork, and kernel branch
  commits pushed so it can fetch them.  The manifest records exact
  gcc/ld/make/python versions.  Release runners install the pinned Ubuntu
  26.04 snapshot toolchain (`scripts/ci-release-toolchain.sh`, snapshot
  `20261225T000000Z` and explicit package versions); the base runner image
  itself is not digest-pinned, so for local reproduction run
  `bash scripts/ci-release-toolchain.sh` on Ubuntu 26.04 (or match its
  package versions).  `CCACHE_DISABLE=1` is used only by CI's final-tag
  reproducible jobs; local builds may use ccache normally.  `v0.6.0-rc0` is
  not for use; publish a new release after hardware validation.

## Nexus 5 target (Linux 7.3 only)

The kernel comes from the [`eugenesan/linux-msm8974` branch
`qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe) (clone next to this checkout as
`../linux` or set `KERNEL_TREE`) and must match the commit pinned in
`components/nexus5/kernel-commit` (`env.sh`/`build-kernel.sh` enforce both
the branch tip and the pin; update the pin file after reviewing a kernel
change).  It is driven through `scripts/build-kernel.sh`
(`components/nexus5/kernel-configs/7.3.config`, `all.banlist` enforced;
release requires `CONFIG_UNIX` and `CONFIG_MEMFD_CREATE` for the camera
process, plus the power-supply/battery/extcon drivers used by the battery
indicator: `CONFIG_POWER_SUPPLY`, `CONFIG_BATTERY_MAX17040`,
`CONFIG_CHARGER_QCOM_SMBB`, `CONFIG_CHARGER_BQ24190`, `CONFIG_EXTCON`,
`CONFIG_EXTCON_QCOM_SPMI_MISC`).  The signer is a static ARM CMake build (`components/goldfish/`).

```sh
bash scripts/build-image.sh --dev       # goldfish-nexus-dev.img
bash scripts/build-image.sh --release   # goldfish-nexus-release.img
SKIP_KERNEL=1 bash scripts/build-image.sh --dev   # reuse the built kernel
fastboot boot artifacts/goldfish-nexus-dev.img   # dev: NEVER flash boot
```

Release images are delivered to `recovery` only, and only when told.
A manifest is written only by `--clean` builds and records full
outer/goldfish/kernel commit IDs, kernel config variant, `SOURCE_DATE_EPOCH`
and toolchain identity/versions (gcc/ld/make/python); non-clean builds skip
the manifest.  Deterministic kernel timestamp/user/host, initramfs mtimes
(`gen_init_cpio -t`) and `gzip -9n` are used for reproducibility.  For a
reproducible release check use `bash scripts/ci-release-toolchain.sh` (or an
environment matching the manifest toolchain) and
`bash scripts/build-image.sh --clean --release` (ccache is fine locally; CI
sets `CCACHE_DISABLE=1` only for final-tag reproducibility jobs).  Compare
a flashed image against its published manifest (full SHA-256; see
`security.md`).  Release boot cmdline is quiet (`loglevel=3`, no
earlycon) and the release kernel disables DEVMEM/DEVPORT/DEBUG_FS with
usercopy/slab/dmesg hardening; the dev kernel keeps dev interfaces.
Dev images include the bare serial shell, busybox, `--selftest`
(`sha`, `vectors`, `cam`, `sk <PIN>`), `/tmp/goldfish/ui_cmd` FIFO hooks
(`goto`, `screen`, `short`, `long`, `scanstats`, `preview`, SeedKeeper
flow commands) and a three-endpoint ACM gadget (shell / transfer /
log; see `scripts/dev/README.md`).  The dev kernel is the no-wipe
variant (`7.3-dev.config`: no poweroff-wipe intercept); release keeps
`7.3.config`.  The session timeout defaults to off in dev builds.  Start the delivered signer only from a complete
power-off with USB disconnected; heavy dev uses no-wipe kernels.

Returning a running dev device to fastboot: clear the wipe marker
first (`devmem 0x100f0000 32 0` in the busybox shell), then use
`scripts/dev/reboot-fastboot.sh` (native reboot with adb fallback).
Device helpers from kern-nexus, adapted for goldfish fastboot/recovery
images, live in `scripts/dev/` (see its README).

## Upstream tracking (submodule)

`goldfish/` is a submodule of our fork (`eugenesan/goldfish`, branch
`master`, based on upstream `v0.6.0` (`1f3aa8b`)) with getAlby/goldfish as fetch-only remote
`upstream` inside it.  Initialize a fresh clone with:

```sh
bash scripts/setup-upstream.sh   # sparse (firmware/ only) + blobless clone
```

**Do not use `--recurse-submodules`** (or plain `git submodule update
--init`): they fetch full objects for all refs (~289-437 MiB) without
sparse checkout.  The setup script clones blobless+single-branch into
`.git/modules/goldfish`, applies sparse checkout, and wires remotes.

```sh
# daily firmware work (inside goldfish/)
git -C goldfish fetch upstream
git -C goldfish rebase upstream/master        # meld/lazygit work normally here
git -C goldfish push origin master            # fork (SSH machine)
git add goldfish && git commit -m "firmware: bump submodule"   # outer gitlink
# upstream PRs: branch off upstream/master in goldfish/, cherry-pick the
# portable commits from master, push a topic branch to the fork, open PR.
```

Fork `master` and the outer repo are pushed (SSH remotes in both).
`.gitmodules` still carries the HTTPS fork URL — flip it to
`git@github.com:eugenesan/goldfish.git` + `git submodule sync goldfish`
when convenient.  Full rationale/history: `design.md`.
