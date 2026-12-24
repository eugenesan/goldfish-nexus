# Agent notes

Read `docs/status.md` first (current picture and open items), then
`docs/build.md` / `docs/camera.md` for the area you touch and
`docs/provenance.md` (upstream snapshot + deviations).  Historical
bootstrap/Task 0/Phase 1 reports live in `docs/archive/`.

Project shape: `goldfish-nexus` is a **separate project** borrowing code and
knowledge from kern-nexus, targeting the LG Nexus 5 as parallel bare images.
`firmware/` carries the upstream Goldfish `firmware/` history via standard
`git subtree` (base `ea64363`), with our local changes as normal commits on
top.  The full upstream repo lives only as a bare mirror at
`artifacts/downloads/goldfish.git`; use `scripts/goldfish-worktree.sh [ref]`
for a temporary `/tmp` worktree when you need the full tree.  Pull upstream
updates with `scripts/sync-upstream.sh [--fetch] [--ref REF]` (subtree split
into the project's `refs/goldfish-nexus/firmware-split` private ref +
`git subtree merge`) and keep local changes in small topic commits.  Record every deviation
from upstream in `docs/provenance.md`.

Hard rules:

* Target is the LG Nexus 5: ARMv7-A, hard-float, static binary.  Kernel is
  Linux **7.3 only** (`qcom-msm8974-7.3.y-wipe`, declared LTS, supported
  through end of 2028) from the shared `../linux` tree (`KERNEL_TREE`).
  Never flash `boot`: dev images are `fastboot boot`ed, delivered images
  go to `recovery`.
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
  (PowerOff, SeedKeeper, Settings, About/Analyze Device), power button
  short <400 ms forces screensaver idle counter to 0 (camera pages close
  and the screensaver engages) / long >=400 ms opens PowerOff page,
  New/Load Seed menu with SeedKeeper new/load, Back up menu SeedKeeper
  save, SeedKeeper maintenance hub, unified sighash `0x21` for segwit
  ECDSA (bootstrap §4.7).  Do not silently drop them.
* Build products go under the selected target root `GOLDFISH_NEXUS_TMP`
  in `artifacts/{build,deps,tests}`; persistent SHA-256-pinned downloads
  live in the checkout's `artifacts/downloads/`.  Never leave generated
  headers/objects loose in the source tree.  `--clean` removes only the
  three generated roots and preserves sibling artifacts.
* Sim-first: use `scripts/build-sim.sh`, `scripts/run-sim.sh`,
  `scripts/run-tests.sh`, `scripts/run-e2e.sh`.  Current baseline is
  182 unit tests, 122 e2e tests and 223 deterministic screenshot frames.
* Commit/push: local commits are the safety net; push only when told.
