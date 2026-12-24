# goldfish-nexus

Separate project bootstrapping [Goldfish](https://github.com/getAlby/goldfish)
(`ea64363`, stateless native-segwit signer) onto the LG Nexus 5 as parallel
bare images (`goldfish-nexus-bare-<kind>-{dev,release}.img`), borrowing
platform code and knowledge from kern-nexus. Not a component inside
kern-nexus; kern images stay untouched and default.

Planning, decisions and the fresh-session port prompt live in
[`docs/bootstrap.md`](docs/bootstrap.md). Task 0 status and gaps are in
[`docs/task0-report.md`](docs/task0-report.md); upstream snapshot and local
deviations in [`docs/provenance.md`](docs/provenance.md).

## Current state — Phase 1 complete (Phase 2 UI adaptation next)

The project builds and runs both the desktop simulator and a bootable Nexus 5
dev image; see `docs/phase1-report.md` for verification and remaining gaps:

- `firmware/` — Goldfish application, sim, tests and e2e populated from
  upstream commit `ea64363` (MIT, copied to `LICENSE`).
- `scripts/` — target-root helpers, pinned dependency fetcher, PlatformIO
  wrappers for the sim/tests/e2e, and the Nexus kernel/goldfish/image
  builders (`build-kernel.sh`, `build-goldfish.sh`, `build-image.sh`).
- `components/` — Nexus 5 platform subset borrowed from kern-nexus (BSP,
  bare PID1/supervisor shell, camera/camd, SeedKeeper/NFC C stack) and the
  `goldfish` target entry/platform/CMake files.
- `artifacts/downloads/` — persistent SHA-256-pinned source archives
  (LVGL 9.2.2, libwally-core `f7b0a15`, secp256k1-zkp `8e1f96c`, mbedTLS
  3.6.7, busybox 1.36.1, e2fsprogs 1.47.2) and the full upstream bare mirror
  `goldfish.git` (ignored by git).
- Upstream updates use standard `git subtree`: `firmware/` carries the
  upstream `firmware/` history (imported with `git subtree split
  --prefix=firmware` + `git subtree add`); run `bash scripts/sync-upstream.sh
  [--fetch]` to split a newer upstream ref via a temporary `/tmp` worktree
  and `git subtree pull --prefix=firmware` it into our modified `firmware/`.
  `bash scripts/goldfish-worktree.sh [ref]` spawns a temporary full-upstream
  worktree under `/tmp` on demand; `--remove DIR` removes it.

The Nexus 5 target is a static ARM CMake build (`components/goldfish/`) with
in-process camd, full-res camera frames for quirc, AE/AF trigger, real
SeedKeeper/NFC (BCM2079x), unified sighash 0x21 support and the §4.9 UI
revisions (hamburger menu on Home/Wallet, PowerOff page + short/long power
button, SeedKeeper hub/load/new/save, New/Load Seed menu, Back up save row).
Phase 1 fast path renders the 240×320 logical UI at uniform 4.5× fit-width
(1080×1440 centered) with custom touch mapping; native 1080×1920 UI
adaptation is Phase 2.  Device verification and per-screen gaps are in
`docs/phase1-report.md`.

## Quick start

```sh
bash scripts/build-deps.sh          # verify/fetch pinned archives into the checkout
bash scripts/build-sim.sh           # build simulator -> /tmp/goldfish-nexus/artifacts/build/pio/sim/program
bash scripts/run-sim.sh --shots     # deterministic headless screenshot flow (217 PPMs)
bash scripts/run-tests.sh           # 180 host unit tests (SeedKeeper C + pio test -e test)
PYTHON=$(bash scripts/setup-e2e.sh) \
  PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 119 e2e tests against the project sim

# Nexus 5 (shared ../linux kernel tree; dev image via fastboot boot, never flash boot)
bash scripts/build-image.sh --dev --kernel 7.3
fastboot boot artifacts/goldfish-nexus-bare-7.3-dev.img
```

`DISPLAY=:51 bash scripts/run-sim.sh` opens the interactive 240×320 X11
window (use whichever display is available in your environment). Builds use
the pinned PlatformIO venv from `requirements/platformio.txt`; wrappers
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
