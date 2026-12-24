# Task 0 report — sim-first project bootstrap

> **Status 2026-12-23 (Phase 1 complete):** gaps 1–4 and 11 below (power-off
> flow, NFC/SeedKeeper UI+real stack, unified sighash, physical input model,
> revised UI entries) are implemented and device-verified; see
> `docs/phase1-report.md` and `docs/provenance.md`.  Gaps 5–10 remain
> reproducibility/Phase 2+ items as tracked in the Phase 1 report.


Date: 2026-12-23.  Scope: populate `goldfish-nexus` enough to build and
exercise its own simulator before any Nexus/device work.

## Delivered

- Git repository initialized at `/home/user/Develop/src/goldfish-nexus` with
  initial docs commit; report renamed `docs/assesment.md` →
  `docs/bootstrap.md`.
- `firmware/` populated from upstream Goldfish `ea64363` (MIT license copied;
  provenance in `docs/provenance.md`), including app, sim, tests, e2e, sample
  camera images and vendored quirc.
- Pinned dependency pipeline: `scripts/build-deps.sh` verifies/fetches
  LVGL 9.2.2, libwally-core `f7b0a15` and its secp256k1-zkp submodule
  `8e1f96c` into the checkout's `artifacts/downloads/`, extracts under the
  target root's `artifacts/deps/`; hashes recorded in `scripts/env.sh` and
  `docs/provenance.md`.
- Project target roots modeled on kern-nexus: `GOLDFISH_NEXUS_TMP` (default
  `/tmp/goldfish-nexus`) with `artifacts/{build,deps,tests}`, clean helpers
  that only touch those roots, and persistent sibling `artifacts/downloads/`.
  Build output and generated `version.h` stay out of the source tree.
- Sim-first wrappers: `scripts/build-sim.sh`, `scripts/run-sim.sh`
  (`--shots`, `--control`, interactive X11), `scripts/run-tests.sh`,
  `scripts/setup-pio.sh` (pinned venv from `requirements/platformio.txt`),
  `scripts/setup-e2e.sh`, `scripts/run-e2e.sh`; inventory in
  `scripts/README.md`.
- Sim test hooks: `platform_power_off()` stub (prints `[sim] power off`, exits)
  and `src/app/card_backend.h` + `src/sim/card_backend_sim.cpp` in-memory
  SeedKeeper card stand-in (PIN `1234`, one preloaded 12-word seed,
  list/export/save/delete).  Planned UI can bind to these before device work.
- `run_shots()` now uses the simulator's fake clock, making the scripted
  screenshot flow deterministic.
- Documentation: root `README.md`, `AGENTS.md`, `docs/provenance.md`,
  this report; `docs/bootstrap.md` Task 0 marked complete with the env name
  updated to `GOLDFISH_NEXUS_TMP`.

## Verification (project tree, not upstream clone)

- **Cold one-command build**: `GOLDFISH_NEXUS_TMP=/tmp/opencode/gn-clean
  bash scripts/build-sim.sh --clean` with no pre-existing pio binary or
  deps: succeeded in **25.6 s**, auto-created the pinned PlatformIO venv,
  extracted deps from cached archives, generated `version.h` under
  `artifacts/build/generated/include`, left `firmware/include/` clean, and
  left all download hashes unchanged.
- **Headless scripted screenshots**:
  `bash scripts/run-sim.sh --shots` → rc 0, **195 PPM** frames; two separate
  runs produced byte-identical files (`diff` of SHA-256 lists empty).
- **Unit tests**: `bash scripts/run-tests.sh` → **170/170 test cases passed**
  across 14 suites (~65 s).
- **End-to-end tests**: `PYTHON=$(bash scripts/setup-e2e.sh) ... bash
  scripts/run-e2e.sh -q` → **110 passed in 114 s** against the project
  out-of-tree sim binary (including Forget, backup, PSBT sign, multisig,
  written-words, brightness, key-highlight and hang-guard flows).
- **Interactive X11**: window `"RP2350 signer (sim)"` opens and stays alive
  at 240×320 on the available X display (`:51`; `:50` was not present in
  this environment).  Headless runs need no X11.

## Gaps found / still open before or during the port

1. **Power-off flow not implemented yet**: only the `platform_power_off()`
   stub and declaration exist.  Revised plan (§4.9): PowerOff page reachable
   from the new Home top-right hamburger menu's PowerOff row and from
   power-button long press >=400 ms; short press <400 ms fast-forwards the
   screensaver idle counter to 0.  Existing Forget seed row stays
   forget-only; board/web target definitions must be added before calling
   the hook.
2. **NFC/SeedKeeper UI and real stack not wired**: `card_backend.h` and the
   sim mock exist, but no screens call them yet.  Revised placements
   (§4.9): New/Load Seed menu → SeedKeeper new + SeedKeeper load; Back up
   menu after loading the seed → SeedKeeper save; hamburger menu →
   SeedKeeper maintenance hub.  Kern's `components/nfc` +
   `components/seedkeeper` are not linked yet; simulator PC/SC backend not
   wired.  Phase 1a of `docs/bootstrap.md` adds the simulator port of
   kern's SeedKeeper stack + PC/SC + mock card before device UI work.
3. **Unified sighash not transplanted**: `psbt_review.cpp` still refuses any
   sighash other than ALL at the gate, signing goes through libwally ALL
   only, and post-sign verification hardcodes ALL.  The 166-vector host
   runner and review `UNIFIED|ALL` chip remain Phase 1 work (§4.7).
4. **Physical input model**: the simulator has no power button; Goldfish's
   screensaver exists but the Nexus mapping (short press <400 ms =
   fast-forward screensaver idle counter to 0, long press >=400 ms =
   PowerOff page) still needs the Phase 1 main loop.
5. **Unity test framework is not hash-pinned**: first `pio test` fetches
   `throwtheswitch/Unity@^2.6.1` from the PlatformIO registry into the
   target's `artifacts/deps/pio-libdeps`.  Add a pinned Unity archive to
   `build-deps.sh` if reproducible test builds are required.
6. **Board env not built in Task 0**: `platformio.ini` local dependency
   paths require the `scripts/env.sh` environment, so raw `pio run` without
   the wrappers is no longer upstream-identical; `rp2350_touch_lcd_2` and
   `camdump` were not built here.
7. **Screenshot format/tooling**: scripted shots are PPMs under the target
   root; upstream `docs/screens` are PNGs.  Conversion/comparison tooling
   was not added (the PPM set is deterministic and diffable as raw bytes).
8. **Version string**: `version.py` now derives `FW_VERSION` from this new
   project's git history (currently the bootstrap commit, not upstream
   `ea64363`); release tagging/versioning policy is still to decide.
9. **No device/CMake target yet**: intentionally out of Task 0; Phase 1
   creates the CMake Nexus target, `lv_conf.h` merge and image pipeline per
   `docs/bootstrap.md` §4.8.
10. **E2E requirements are not hash-pinned**: `firmware/e2e/requirements.txt`
    is upstream's version list installed into `artifacts/deps/e2e-venv`;
    add `--require-hashes` pins if reproducibility is needed there.
11. **Revised UI entries not implemented yet**: Home still shows the
    version-string tap opening Update firmware; no hamburger menu
    (PowerOff, SeedKeeper, AnalyzeDevice/Settings deferred), New seed is
    not yet renamed New/Load Seed with SeedKeeper rows, and Back up has no
    SeedKeeper row yet.  These are Phase 1/1b work per §4.9.
