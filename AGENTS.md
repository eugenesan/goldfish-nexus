# Agent notes

Read `docs/bootstrap.md` first (assessment, phases, decisions D1–D4 and
Appendix A prompt), then `docs/task0-report.md` (baseline, hooks and the
open gap list) and `docs/provenance.md` (upstream snapshot + deviations).

Project shape: `goldfish-nexus` is a **separate project** borrowing code and
knowledge from kern-nexus, targeting the LG Nexus 5 as parallel bare images.
`firmware/` carries the upstream Goldfish `firmware/` history via standard
`git subtree` (base `ea64363`), with our local changes as normal commits on
top.  The full upstream repo lives only as a bare mirror at
`artifacts/downloads/goldfish.git`; use `scripts/goldfish-worktree.sh [ref]`
for a temporary `/tmp` worktree when you need the full tree.  Pull upstream
updates with `scripts/sync-upstream.sh [--fetch]` (subtree split + subtree
pull) and keep local changes in small topic commits.  Record every deviation
from upstream in `docs/provenance.md`.

Hard rules:

* Target is the LG Nexus 5: ARMv7-A, hard-float, static binary.  Kernels
  come from the shared `../linux` tree (`KERNEL_TREE`): **7.3**
  (`qcom-msm8974-7.3.y-wipe`, default), **6.16**
  (`qcom-msm8974-6.16.y-wipe`), **3.4** (`airgap-cam-wipe`).  Never flash
  `boot`: dev images are `fastboot boot`ed, delivered images go to
  `recovery`.
* Start kern only from a complete power-off with USB disconnected (design
  §10 of kern-nexus) for normal delivery; heavy dev uses no-wipe kernels.
* No network stack, Wi-Fi, Bluetooth or cellular code.  NFC is the only
  wireless interface, and NFC/SeedKeeper is required for the Goldfish port
  (bootstrap §4.6).
* No Python or MicroPython on the target.
* Goldfish invariants: stateless by design — no PIN/settings storage, seed
  and keys in RAM only, nothing written to flash by the app, no local RNG
  introduced (dice/coins/draw only; SeedKeeper new uses the trusted card's
  generator, bootstrap §4.6), strict review rules and native-segwit scope
  preserved unless a decision explicitly overrides them.
* Required port items (bootstrap §4.9): Home top-right hamburger menu
  (PowerOff, SeedKeeper; AnalyzeDevice/Settings deferred), power button
  short <400 ms forces screensaver idle counter to 0 / long >=400 ms opens
  PowerOff page, New/Load Seed menu with SeedKeeper new/load, Back up menu
  SeedKeeper save, SeedKeeper maintenance hub, unified sighash `0x21` for
  segwit ECDSA (bootstrap §4.7).  Do not silently drop them.
* Build products go under the selected target root `GOLDFISH_NEXUS_TMP`
  in `artifacts/{build,deps,tests}`; persistent SHA-256-pinned downloads
  live in the checkout's `artifacts/downloads/`.  Never leave generated
  headers/objects loose in the source tree.  `--clean` removes only the
  three generated roots and preserves sibling artifacts.
* Sim-first: use `scripts/build-sim.sh`, `scripts/run-sim.sh`,
  `scripts/run-tests.sh`, `scripts/run-e2e.sh`.  Task 0 baseline is
  170 unit tests, 110 e2e tests and 195 deterministic screenshot frames.
* Commit/push: local commits are the safety net; push only when told.
