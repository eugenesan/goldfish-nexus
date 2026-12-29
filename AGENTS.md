# Agent notes

Read `docs/status.md` first (current picture and open items), then
`docs/build.md` / `docs/camera.md` for the area you touch,
`docs/security.md` (threat model, limitations, secure-use rules and
audit disposition), `docs/hardware.md` (modem/radio and TrustZone
posture) and `docs/design.md` (architecture/decisions,
upstream snapshot + deviations).  Historical bootstrap and early
development reports live in `docs/archive/`.

Project shape: `goldfish-nexus` is a **separate project** borrowing code and
knowledge from kern-nexus, targeting the LG Nexus 5 as parallel bare images.
`goldfish/` is a submodule of our fork `eugenesan/goldfish` (branch
`master`, based on upstream `v0.6.0` (`1f3aa8b`); firmware work happens inside it
with normal git (rebase onto its `upstream` remote = getAlby/goldfish),
the outer repo tracks only the gitlink.  Initialize a fresh clone with
`scripts/setup-upstream.sh` (sparse+blobless) — never
`--recurse-submodules`.  Keep local changes in small topic commits in
whichever repo they belong to.  Record every deviation from upstream in
`docs/design.md`.

Hard rules:

* Target is the LG Nexus 5: ARMv7-A, hard-float, static binary.  Kernel is
  Linux **7.3 only** (`qcom-msm8974-7.3.y-wipe`, declared LTS, supported
  through end of 2028) from the shared `../linux` tree (`KERNEL_TREE`).
  Never flash a dev image to `boot` (dev images are `fastboot boot`ed).
  Delivered release images go to `recovery` by default; the optional
  mitigation for co-installed Android is to flash the release image to both
  `boot` and `recovery` (user choice, see `docs/security.md`).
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
  in `artifacts/{build,deps,tests}` (the target root may be the checkout
  itself, e.g. `GOLDFISH_NEXUS_TMP=.`); persistent SHA-256-pinned downloads
  live in the checkout's `artifacts/downloads/`.  Never leave generated
  headers/objects loose in the source tree.  `--clean` removes only the
  three generated roots/targets and preserves sibling artifacts.
* Sim-first: use `scripts/build-sim.sh`, `scripts/run-sim.sh`,
  `scripts/run-tests.sh`, `scripts/run-e2e.sh`.  Current baseline is
  186 Unity unit tests plus SeedKeeper/nexus5/provisioning host suites,
  164 e2e tests and 228 deterministic screenshot frames.
* Audit decisions (see `docs/security.md`): hardware/physical attacks and
  upstream build authenticity are out of scope; GitHub CI is the intended
  mechanism for manifest generation/signing/supply authenticity; XBT/BTC
  warning is sufficient (user choice); SeedKeeper card trust treatment is
  sufficient; Android co-existence is user choice (mitigation: flash release
  to both `boot` and `recovery`); crash/unexpected power-off mitigation is to
  boot+power-off again or force bootloader (Power+Vol-) and choose Power off.
* Commit/push: local commits are the safety net; push only when told.
