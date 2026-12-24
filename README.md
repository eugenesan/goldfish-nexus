# goldfish-nexus

Separate project bootstrapping [Goldfish](https://github.com/getAlby/goldfish)
(`ea64363`, stateless native-segwit signer) onto the LG Nexus 5 as parallel
bare images (`goldfish-nexus-bare-{dev,release}.img`), borrowing
platform code and knowledge from kern-nexus. Not a component inside
kern-nexus; kern images stay untouched and default.

Start with [`docs/status.md`](docs/status.md) (current picture and open
items); build/device recipes are in [`docs/build.md`](docs/build.md),
the camera pipeline in [`docs/camera.md`](docs/camera.md), and
architecture/design decisions, upstream snapshot and deviations in
[`docs/design.md`](docs/design.md).  Historical bootstrap and early
development reports are archived under [`docs/archive/`](docs/archive/).

## Current state

The project builds and runs both the desktop simulator and a bootable Nexus 5
dev image; the target is complete for day-to-day signing use (simulator,
device, SeedKeeper card, camera QR).  See `docs/status.md` for the
current picture, verification baseline and remaining gaps:

- `goldfish/` — Goldfish submodule (sparse, blobless clone of our fork
  `eugenesan/goldfish`, branch `master`); `goldfish/firmware/` holds the
  application, sim, tests and e2e based on upstream `ea64363` (MIT).
- `scripts/` — target-root helpers, pinned dependency fetcher, PlatformIO
  wrappers for the sim/tests/e2e, and the Nexus kernel/goldfish/image
  builders (`build-kernel.sh`, `build-goldfish.sh`, `build-image.sh`).
- `components/` — Nexus 5 platform subset borrowed from kern-nexus (BSP,
  bare PID1/supervisor shell, camera/camd, SeedKeeper/NFC C stack) and the
  `goldfish` target entry/platform/CMake files.
- `artifacts/downloads/` — persistent SHA-256-pinned source archives
  (LVGL 9.2.2, libwally-core `f7b0a15`, secp256k1-zkp `8e1f96c`, mbedTLS
  3.6.7, busybox 1.36.1) (ignored by git).
- Upstream tracking uses a submodule: `goldfish/` is a sparse (firmware/
  only), blobless, single-branch clone of our fork
  (`eugenesan/goldfish`, branch `master`) with `upstream`
  (`getAlby/goldfish`) as a fetch-only remote inside it.  Initialize it
  with `bash scripts/setup-upstream.sh` after cloning — do **not** use
  `--recurse-submodules` (full objects, all refs).  Daily firmware work,
  rebasing onto upstream and PRs happen inside `goldfish/` with normal
  git tools; the outer repo only bumps the gitlink.  See
  `docs/design.md` and `docs/build.md`.

The Nexus 5 target is a static ARM CMake build (`components/goldfish/`) with
in-process camd, full-res camera frames for quirc, AE/AF trigger, real
SeedKeeper/NFC (BCM2079x), unified sighash 0x21 support and the §4.9 UI
revisions (hamburger menu on Home/Wallet, Power-off page + short/long power
button, SeedKeeper hub/load/new/save, New / Load seed menu, Back up save row).
The target renders the 240×426 logical UI at uniform 4.5× to fill the
1080×1920 panel, with custom touch mapping and a kern-style native
camera preview (full-resolution frames blitted straight to fb0,
background decode worker).  Native 1080×1920 UI metrics/fonts are an
open item tracked in `docs/status.md`.

## Quick start

```sh
git clone <this-repo> && cd goldfish-nexus
bash scripts/setup-upstream.sh      # init goldfish/ submodule (sparse+blobless; NOT --recurse-submodules)
bash scripts/build-deps.sh          # verify/fetch pinned archives into the checkout
bash scripts/build-sim.sh           # build simulator -> /tmp/goldfish-nexus/artifacts/build/pio/sim/program
bash scripts/run-sim.sh --shots     # deterministic headless screenshot flow (223 PPMs)
bash scripts/run-tests.sh           # 182 host unit tests (SeedKeeper C + pio test -e test)
PYTHON=$(bash scripts/setup-e2e.sh) \
  PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 123 e2e tests against the project sim

# Nexus 5 (shared ../linux kernel tree; dev image via fastboot boot, never flash boot)
bash scripts/build-image.sh --dev
fastboot boot artifacts/goldfish-nexus-bare-dev.img
```

`DISPLAY=:51 bash scripts/run-sim.sh` opens the interactive 240×320 X11
window (use whichever display is available in your environment). Builds use
the pinned PlatformIO venv from `scripts/setup-pio.requirements`; wrappers
create it automatically under `artifacts/deps/pio-venv` when no `pio` is
found. See `scripts/README.md` for every wrapper.

## Target roots and generated output

Generated output is localized under `GOLDFISH_NEXUS_TMP` (default
`/tmp/goldfish-nexus`) in exactly three roots:

```
$GOLDFISH_NEXUS_TMP/artifacts/build
$GOLDFISH_NEXUS_TMP/artifacts/deps
$GOLDFISH_NEXUS_TMP/artifacts/tests
```

Use a project-local target with `GOLDFISH_NEXUS_TMP="$PWD/.gf-build"`.
`--clean` removes and recreates only those three roots; sibling artifacts
under the target's `artifacts/` and the checkout's `artifacts/downloads/`
are preserved. Upstream source files are never written by the build
(`version.h` goes under `artifacts/build/generated/include`).
