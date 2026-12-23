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

## Current state — Task 0 complete

The project tree is populated enough to build and exercise its own desktop
simulator headlessly:

- `firmware/` — Goldfish application, sim, tests and e2e populated from
  upstream commit `ea64363` (MIT, copied to `LICENSE`).
- `scripts/` — target-root helpers, pinned dependency fetcher, PlatformIO
  wrappers for the sim, unit tests and e2e tests.
- `artifacts/downloads/` — persistent SHA-256-pinned source archives
  (LVGL 9.2.2, libwally-core `f7b0a15`, secp256k1-zkp `8e1f96c`) and the
  full upstream bare mirror `goldfish.git` (ignored by git).
- Upstream updates use standard `git subtree`: `firmware/` carries the
  upstream `firmware/` history (imported with `git subtree split
  --prefix=firmware` + `git subtree add`); run `bash scripts/sync-upstream.sh
  [--fetch]` to split a newer upstream ref via a temporary `/tmp` worktree
  and `git subtree pull --prefix=firmware` it into our modified `firmware/`.
  `bash scripts/goldfish-worktree.sh [ref]` spawns a temporary full-upstream
  worktree under `/tmp` on demand; `--remove DIR` removes it.

No Nexus device binary exists yet: Task 0 deliberately keeps PlatformIO for
the host simulator/tests while the Nexus target will be a CMake target in
Phase 1 (see `docs/bootstrap.md` §4.8).

## Quick start

```sh
bash scripts/build-deps.sh          # verify/fetch pinned archives into the checkout
bash scripts/build-sim.sh           # build simulator -> /tmp/goldfish-nexus/artifacts/build/pio/sim/program
bash scripts/run-sim.sh --shots     # deterministic headless screenshot flow (195 PPMs)
bash scripts/run-tests.sh           # 170 host unit tests (pio test -e test)
PYTHON=$(bash scripts/setup-e2e.sh) \
  PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 110 e2e tests against the project sim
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
