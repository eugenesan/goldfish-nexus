# Provenance and local deviations

## Upstream snapshot

- Repository: `https://github.com/getAlby/goldfish.git`
- Commit: `ea643632a09493659b1713cb76df09d30a116b63`
  (`dove-v0.4.0-39-gea64363`, dated 2026-12-23, "Signer: only a slide signs,
  Back asks before dropping rolls, multisig shows the first address on top
  (#527)")
- Tree: `a36085a2db28f81f47a4ab9b41b04a9679a1b7b6`; `firmware/` tree
  `b7deda41ea5ba754e03d2c6e5ca5340d409c2088`
- License: MIT (Alby Inc.'s `LICENSE` copied to this project's root).
- Full upstream reference: bare mirror at
  `artifacts/downloads/goldfish.git` (persistent checkout cache, ignored by
  git; complete upstream tree, branches and tags).  There is no working
  upstream clone in the project tree; `scripts/goldfish-worktree.sh [ref]`
  spawns a temporary worktree from the bare mirror under `/tmp` on demand
  and `--remove DIR` removes it.
- `firmware/` history: imported with the standard subtree workflow from the
  bare mirror's `master` (= `ea64363`):
  ```
  git subtree split --prefix=firmware master   # -> b8210f0 (upstream firmware history)
  git subtree add --prefix=firmware <bare> firmware-split
  ```
  Merge commit `1bcff9d` puts upstream `firmware/` history under our
  `firmware/` path; local Task 0 deviations and project files are normal
  commits on top (`ba218e7`, `07ee090`).  The local repo's pack is ~14 MiB
  (only firmware history); website/marketing history stays in the bare
  mirror.
- Upstream updates: `bash scripts/sync-upstream.sh [--fetch] [--ref REF]`.
  It spawns a temporary worktree from the bare mirror, runs
  `git subtree split --prefix=firmware` on the selected upstream ref, and
  merges the result with `git subtree pull --prefix=firmware <bare>
  firmware-split`.  Local modifications and port commits stay on our side;
  conflicts occur only where both sides changed the same lines.  This is
  the built-in `git subtree` equivalent of a filtered fork; `git filter-repo
  --path firmware` could produce a filtered repo preserving `firmware/`
  paths (natural `git log`/`blame` and literal rebase) but is not installed
  here and would need an external tool/filtered mirror.  Subtree split
  commits keep upstream paths stripped at the root, so use the bare mirror
  or a temporary worktree for upstream path-level history/blame.
- Upstream `docs/screens/` PNGs are part of the imported tree; project-generated
  screenshots are emitted as PPM under the target root's `artifacts/build/`.

## Task 0 local deviations from upstream

All deviations are small and marked with `goldfish-nexus` comments:

| File | Change | Reason |
|---|---|---|
| `firmware/platformio.ini` | `lib_deps` uses `symlink://lib/wally` and `symlink://${sysenv.GOLDFISH_NEXUS_LVGL_DIR}` instead of GitHub URLs/git fetch | Self-contained hash-pinned dependency cache via `scripts/build-deps.sh`; requires `scripts/env.sh` environment (wrappers provide it). |
| `firmware/lib/wally/build.py` | Reads `GOLDFISH_NEXUS_LIBWALLY_DIR`, falling back to upstream `.pio/libdeps` path | Builds libwally from the extracted pinned archive. |
| `firmware/version.py` | Writes `version.h` to `GOLDFISH_NEXUS_VERSION_HEADER` and appends its directory to `CPPPATH` when set; upstream path fallback | Keeps generated headers out of the source checkout. |
| `firmware/src/sim/main.cpp` | Added `platform_power_off()` (prints `[sim] power off`, exits); `run_shots()` sets `fake_clock = true` | Task 0 power-off test hook; deterministic scripted screenshots (195 frames, bit-identical across runs). |
| `firmware/src/app/ui.h` | Declared `platform_power_off()` hook | Shared declaration for planned power-off flow; Nexus/board/web implementations still to add before calling it. |
| `firmware/src/app/card_backend.h` | New SeedKeeper/NFC backend boundary | Task 0 stand-in interface for planned card-source / Save-to-card / maintenance screens. |
| `firmware/src/sim/card_backend_sim.cpp` | New in-memory simulator card (PIN `1234`, preloaded 12-word seed, list/export/save/delete) | Lets those screens be exercised headlessly before the device port; no app UI calls it yet. |
| `firmware/e2e/device.py`, `firmware/e2e/conftest.py` | `GOLDFISH_NEXUS_SIM_BINARY` override, skip upstream `pio run` when set | Runs upstream e2e against the project out-of-tree sim build. |

New project files: `scripts/` (see `scripts/README.md`),
`requirements/platformio.txt` (copied verbatim from upstream
`.github/requirements/platformio.txt`), `artifacts/README.md`, `README.md`,
`AGENTS.md`, `docs/task0-report.md`, this file.

## Third-party dependency pins

| Dependency | Version / commit | Archive SHA-256 | Source |
|---|---|---|---|
| LVGL | 9.2.2, commit `7f07a129e8d77f4984fff8e623fd5be18ff42e74` | `8a5e30223fd5b08cdeccb060f45b37a29868d6b1fdfc5bdbdf0dd89aaefb5a0e` | Upstream `firmware/toolchain.sha256` entry and `platformio.ini` URL |
| libwally-core | 1.6.1, commit `f7b0a15b8d6fc79a5c4ed0123955dd482934483e` | `e748f7ba76b7e9b297223272e43d1ae93245e70df95f05ee12a2167db905b04e` | Upstream `platformio.ini` git pin, fetched as archive |
| secp256k1-zkp | `8e1f96c20e16bf960be6caec7f3c94acb360cdf2` (libwally submodule) | `4a59dd9f1a05e16ce89d7925fee18dbe86112606c34acd4cfcce9b615f0d08a3` | BlockstreamResearch/secp256k1-zkp (libwally `.gitmodules` + gitlink) |
| quirc | vendored upstream `f2e4271ae43a15d9263704e07bc86cba5697d74d` | n/a (in `firmware/lib/quirc`, ISC) | Upstream vendored |
| Unity (test only) | PlatformIO registry `throwtheswitch/Unity@^2.6.1` | not pinned in archive cache | Fetched by PlatformIO during first `pio test`; gap noted in `docs/task0-report.md` |
