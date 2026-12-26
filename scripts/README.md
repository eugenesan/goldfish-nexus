# Scripts

| Script | Purpose |
|---|---|
| `env.sh` | Shared target roots (`GOLDFISH_NEXUS_TMP`, `artifacts/{build,deps,tests}`), pinned dependency versions/SHA-256, `gf_clean_target`/`gf_clean_generated_roots`, checkout `artifacts/downloads/` location, shared-kernel selection helper (`gf_kernel_resolve_tree`; default `../linux` at `qcom-msm8974-7.3.y-wipe`). Source this first in shell sessions; non-build callers may set `GOLDFISH_NEXUS_ENV_NO_MKDIR=1` to skip creating the target roots. |
| `build-deps.sh` | Verify/fetch pinned archives (LVGL 9.2.2, libwally-core `f7b0a15`, secp256k1-zkp `8e1f96c`, mbedTLS 3.6.7) into `artifacts/downloads/` and extract/build under `artifacts/deps/`. `--only lvgl|libwally|mbedtls|host|arm`, `--clean` (never deletes downloads). |
| `release.sh` | Scripted alternative to `docs/build.md` Release process: `release.sh prep <tag>` does clean-tree/pin preflight, host tests/screenshots, local tag creation and two clean tag-versioned release builds + comparison; `push <tag>` pushes a prepared tag/source, `verify <tag>` downloads/verifies CI pre-release and compares, `promote <tag>` clears GitHub Pre-release. Only `prep` needs the cross toolchain; the script never installs it. |
| `setup-toolchain.sh` | Install the pinned Ubuntu 26.04 release-build toolchain from `scripts/setup-toolchain.conf` (snapshot timestamp + exact package versions) via snapshot.ubuntu.com; `--update` refreshes the conf pins from a fresh snapshot without installing. |
| `setup-toolchain.conf` | Pinned Ubuntu snapshot ID and release-build package versions used by `setup-toolchain.sh` and CI. |
| `setup-pio.sh` | Create the hash-pinned PlatformIO venv from `scripts/setup-pio.requirements` under `artifacts/deps/pio-venv`. Called automatically by wrappers if no `pio` is found. |
| `build-sim.sh` | Build host simulator into `artifacts/build/pio/sim/program`; fetches deps/create venv as needed. `--clean`; `--pcsc` also links the PC/SC SeedKeeper backend (real CCID reader, select at runtime with `GOLDFISH_NFC_PCSC=1`; default is the in-memory virtual card). |
| `run-sim.sh` | Run simulator: default X11 window; `--shots [DIR]` deterministic headless screenshots (228 frames, default `artifacts/build/sim-shots`); `--control` headless `SIM_CONTROL=1` stdin driver. |
| `run-tests.sh` | Run the SeedKeeper and Nexus 5 (GPT verify / SHA-256 backends) C tests plus the PlatformIO host unit suites (16 suites, 183 Unity test cases). |
| `setup-e2e.sh` | Create e2e pytest venv from `firmware/e2e/requirements.txt`; prints python path. |
| `run-e2e.sh` | Run the e2e suite (136 tests, including Nexus UI/SeedKeeper/unified and worker/fault-injection security regressions) against the project out-of-tree sim binary. |
| `setup-upstream.sh` | Initialize/update the `goldfish/` submodule: blobless single-branch clone of fork `eugenesan/goldfish` into `.git/modules/goldfish`, sparse checkout (`firmware/` only), `upstream` fetch-only remote (getAlby). Idempotent; the fork gitlink must be pushed before fresh clones can fetch it. Do not use `--recurse-submodules`. |
| `build-kernel.sh` | Build the hammerhead Linux 7.3 kernel from shared `KERNEL_TREE` (`../linux`, branch `qcom-msm8974-7.3.y-wipe`); `--release` (default) uses `7.3.config`, `--dev` uses `7.3-dev.config` (no poweroff-wipe); enforces `all.banlist`; produces `zImage-dtb` under `artifacts/build/ko-<variant>/`. |
| `build-busybox.sh` | Cross-build static ARM busybox 1.36.1 from the SHA-256-pinned archive in `artifacts/downloads/` (`*_FORCE=1`, `--clean`). Used by the bare dev initramfs only (release ships no busybox). |
| `build-goldfish.sh` | Cross-build the static ARM `goldfish-nexus` binary for Linux 7.3 (`--dev|--release`, `--clean`); output `$GOLDFISH_NEXUS_BUILD/goldfish-nexus-<variant>`. Uses the mainline CAMSS RAW/V4L2 camd backend. |
| `build-image.sh` | Build and pack `goldfish-nexus-{dev,release}.img` (+ `.manifest`) from Linux 7.3 kernel + goldfish binary + minimal initramfs (busybox in dev only, `/init`), publish to checkout `artifacts/goldfish-nexus-*.img`; dev must be `fastboot boot`ed, release goes to `recovery`. `--clean`, `--no-publish`, `SKIP_KERNEL=1`, `SKIP_GOLDFISH=1`. |
| `build-companion.sh` | Build the Dove companion desktop app (Tauri) from a temporary sparse companion-only checkout of the fork at the goldfish gitlink commit (target root `companion-src`, target dir `companion-target`; multi-GB, disk-backed target recommended). `--release`, `--clean`; `GF_COMPANION_SRC`/`CARGO_TARGET_DIR` overrides. |
| `build-upstream-firmware.sh` | Build upstream Goldfish firmware for the original RP2350 Waveshare board from a ref in `goldfish/` (default: local `upstream/unified-sighash` branch) in a detached worktree under the target root — submodule checkout untouched. Copies `firmware.uf2` to `artifacts/build/goldfish-upstream-<shortref>.uf2`. |
| `bootimg.py` / `image-fingerprint.py` | Borrowed hammerhead ANDROID! boot-image pack/unpack tool and file/logical SHA-256 + BIP39 fingerprint manifest helper (wordlist from `firmware/src/app/bip39_english.cpp`). |

Environment overrides: `GOLDFISH_NEXUS_TMP` (target root), `GOLDFISH_NEXUS_ARTIFACTS`,
`GOLDFISH_NEXUS_BUILD`/`_DEPS`/`_TESTS`, `GOLDFISH_NEXUS_PIO_BIN` (existing pio
binary), `GOLDFISH_NEXUS_PIO_VENV`, `PYTHON` (e2e interpreter), `ROOT`.
