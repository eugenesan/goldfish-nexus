# Scripts

| Script | Purpose |
|---|---|
| `env.sh` | Shared target roots (`GOLDFISH_NEXUS_TMP`, `artifacts/{build,deps,tests}`), pinned dependency versions/SHA-256, `gf_clean_target`/`gf_clean_generated_roots`, checkout `artifacts/downloads/` location, upstream bare mirror vars/functions (`GF_UPSTREAM_BARE`, `gf_upstream_ensure_bare`/`gf_upstream_fetch`). Source this first in shell sessions. |
| `build-deps.sh` | Verify/fetch pinned archives (LVGL 9.2.2, libwally-core `f7b0a15`, secp256k1-zkp `8e1f96c`) into `artifacts/downloads/` and extract under `artifacts/deps/`. `--only lvgl|libwally`, `--clean` (never deletes downloads). |
| `setup-pio.sh` | Create the hash-pinned PlatformIO venv from `requirements/platformio.txt` under `artifacts/deps/pio-venv`. Called automatically by wrappers if no `pio` is found. |
| `build-sim.sh` | Build host simulator into `artifacts/build/pio/sim/program`; fetches deps/create venv as needed. `--clean`. |
| `run-sim.sh` | Run simulator: default X11 window; `--shots [DIR]` deterministic headless screenshots (default `artifacts/build/sim-shots`); `--control` headless `SIM_CONTROL=1` stdin driver. |
| `run-tests.sh` | Run upstream host unit suite (`pio test -e test`, 170 tests). |
| `setup-e2e.sh` | Create e2e pytest venv from `firmware/e2e/requirements.txt`; prints python path. |
| `run-e2e.sh` | Run upstream e2e suite (110 tests) against the project out-of-tree sim binary. |
| `sync-upstream.sh` | `git subtree split --prefix=firmware` on an upstream ref (via a temporary `/tmp` worktree of the bare mirror) and `git subtree pull --prefix=firmware` into our modified `firmware/`. `--fetch` refreshes the bare mirror; `--ref REF` selects upstream ref (default `master`). Requires clean worktree. |
| `goldfish-worktree.sh` | Create a temporary full-upstream reference worktree under `/tmp` from `artifacts/downloads/goldfish.git` (`[ref]`, default `master`) and print its path; `--remove DIR` removes it. |

Environment overrides: `GOLDFISH_NEXUS_TMP` (target root), `GOLDFISH_NEXUS_ARTIFACTS`,
`GOLDFISH_NEXUS_BUILD`/`_DEPS`/`_TESTS`, `GOLDFISH_NEXUS_PIO_BIN` (existing pio
binary), `GOLDFISH_NEXUS_PIO_VENV`, `PYTHON` (e2e interpreter), `ROOT`.
