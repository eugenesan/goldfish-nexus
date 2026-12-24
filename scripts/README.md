# Scripts

| Script | Purpose |
|---|---|
| `env.sh` | Shared target roots (`GOLDFISH_NEXUS_TMP`, `artifacts/{build,deps,tests}`), pinned dependency versions/SHA-256, `gf_clean_target`/`gf_clean_generated_roots`, checkout `artifacts/downloads/` location, upstream bare mirror vars/functions (`GF_UPSTREAM_BARE`, `gf_upstream_ensure_bare`/`gf_upstream_fetch`), shared-kernel selection helpers (`gf_kernel_kind_normalize`, `gf_kernel_resolve_tree`; default `../linux` at `qcom-msm8974-7.3.y-wipe`). Source this first in shell sessions; non-build callers may set `GOLDFISH_NEXUS_ENV_NO_MKDIR=1` to skip creating the target roots. |
| `build-deps.sh` | Verify/fetch pinned archives (LVGL 9.2.2, libwally-core `f7b0a15`, secp256k1-zkp `8e1f96c`, mbedTLS 3.6.7) into `artifacts/downloads/` and extract/build under `artifacts/deps/`. `--only lvgl|libwally|mbedtls|host|arm`, `--clean` (never deletes downloads). |
| `setup-pio.sh` | Create the hash-pinned PlatformIO venv from `scripts/setup-pio.requirements` under `artifacts/deps/pio-venv`. Called automatically by wrappers if no `pio` is found. |
| `build-sim.sh` | Build host simulator into `artifacts/build/pio/sim/program`; fetches deps/create venv as needed. `--clean`. |
| `run-sim.sh` | Run simulator: default X11 window; `--shots [DIR]` deterministic headless screenshots (223 frames, default `artifacts/build/sim-shots`); `--control` headless `SIM_CONTROL=1` stdin driver. |
| `run-tests.sh` | Run the SeedKeeper C tests plus the PlatformIO host unit suites (16 suites, 182 test cases). |
| `setup-e2e.sh` | Create e2e pytest venv from `firmware/e2e/requirements.txt`; prints python path. |
| `run-e2e.sh` | Run the e2e suite (123 tests, including Nexus UI/SeedKeeper/unified features) against the project out-of-tree sim binary. |
| `sync-upstream.sh` | `git subtree split --prefix=firmware` on an upstream ref (via a temporary `/tmp` worktree of the bare mirror), stores the split commit in the project private ref `refs/goldfish-nexus/firmware-split`, and integrates it with `git subtree merge --prefix=firmware`. Mirror-owned refs are never relied on; `--fetch` refreshes the bare mirror (prune-safe); `--ref REF` selects a revision to merge (default `master`), not a reset. Requires clean worktree (including untracked files) and no unfinished Git operation; repeated/older/outside-only syncs are no-ops, conflicts leave normal recoverable merge state. |
| `test-sync-upstream.sh` | Disposable synthetic-repository regression tests for `sync-upstream.sh` (no production mirror/checkout touched). |
| `goldfish-worktree.sh` | Create a temporary full-upstream reference worktree under `/tmp` from `artifacts/downloads/goldfish.git` (`[ref]`, default `master`) and print its path; `--remove DIR` removes it. |
| `build-kernel.sh` | Build the hammerhead Linux 7.3 kernel from shared `KERNEL_TREE` (`../linux`, branch `qcom-msm8974-7.3.y-wipe`) using `components/nexus5/kernel-configs/7.3.config`; enforces `all.banlist`; produces `zImage-dtb` under `artifacts/build/ko-bare-7.3/`. |
| `build-busybox.sh` / `build-fsck.sh` | Cross-build static ARM busybox 1.36.1 and e2fsck 1.47.2 from the SHA-256-pinned archives in `artifacts/downloads/` (`*_FORCE=1`, `--clean`). Used by the bare dev/release initramfs. |
| `build-goldfish.sh` | Cross-build the static ARM `goldfish-nexus` binary for Linux 7.3 (`--dev|--release`, `--clean`); output `$GOLDFISH_NEXUS_BUILD/goldfish-nexus-<variant>-7.3`. Uses the mainline CAMSS RAW/V4L2 camd backend. |
| `build-image.sh` | Build and pack `goldfish-nexus-bare-7.3-{dev,release}.img` (+ `.manifest`) from Linux 7.3 kernel + goldfish binary + minimal initramfs (busybox/fsck, `/init`), publish to checkout `artifacts/goldfish-nexus-bare-*.img`; dev must be `fastboot boot`ed, release goes to `recovery`. `--clean`, `--no-publish`, `SKIP_KERNEL=1`, `SKIP_GOLDFISH=1`. |
| `bootimg.py` / `image-fingerprint.py` | Borrowed hammerhead ANDROID! boot-image pack/unpack tool and file/logical SHA-256 + BIP39 fingerprint manifest helper (wordlist from `firmware/src/app/bip39_english.cpp`). |

Environment overrides: `GOLDFISH_NEXUS_TMP` (target root), `GOLDFISH_NEXUS_ARTIFACTS`,
`GOLDFISH_NEXUS_BUILD`/`_DEPS`/`_TESTS`, `GOLDFISH_NEXUS_PIO_BIN` (existing pio
binary), `GOLDFISH_NEXUS_PIO_VENV`, `PYTHON` (e2e interpreter), `ROOT`.
