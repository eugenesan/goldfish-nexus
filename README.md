# goldfish-nexus

A stateless Bitcoin signer for the LG Nexus 5, ported from
[Goldfish](https://github.com/getAlby/goldfish) (upstream `v0.6.0` (`1f3aa8b`), MIT).
[Goldfish](https://github.com/getAlby/goldfish) is a camera-based,
native-segwit signer: seeds are created from dice rolls, coin flips or
drawn words, transactions are scanned in as QR codes, reviewed on
screen and signed. goldfish-nexus brings that signer to the Nexus 5 as
a self-contained bare Linux image (its own kernel and initramfs, no
Android), borrowing Nexus 5 platform code from the separate
kern-nexus project. It is not part of kern-nexus: that project's phone
image stays untouched and remains the default boot; goldfish-nexus
ships parallel dev/release images (`goldfish-nexus-bare-{dev,release}.img`).

On the phone, a release image lives in the `recovery` partition: hold
Volume Up while powering on to start the signer, release it and the
phone boots Android normally. Dev images are RAM-booted over fastboot
for testing and are never flashed to `boot`.

## What it does

- Create or load a seed: dice rolls, coin flips, drawn or typed words,
  a scanned SeedQR, or a camera-read handwritten backup (12 or 24
  words, optional passphrase). Back up by QR, word list or punch card.
- Sign transactions: scan a PSBT (static or animated UR QR), review
  every input and output under Goldfish's strict rules, sign by
  sliding. Verify addresses and multisig descriptors, export the
  xpub. Native segwit only (P2WPKH, `wsh(sortedmulti)`), plus unified
  sighash `0x21` support for segwit ECDSA (shown as `UNIFIED|ALL` in
  review).
- SeedKeeper smart card over the phone's NFC (BCM2079x): generate a
  new seed on the card, load/save mnemonics to the card, and a card
  hub (identify, info, list, delete). PIN-first with the secure
  channel required; any printable 4–16 character PIN.
- Device screens: battery indicator, RAM-only Settings (brightness,
  screensaver, session timeout), an About page with battery state and
  the device fingerprint (words plus partition hashes to compare
  against an expected image manifest), and a power-off page that shows
  the fingerprint before wiping and shutting down.
- A desktop simulator (X11 window, scripted headless runs) exercises
  the whole UI without a phone, and is where most development happens.

## Principles

- Stateless by design: the seed and keys live only in RAM, the app
  writes nothing to flash, and there is no PIN or settings storage
  (settings reset on every boot). Powering off wipes memory before
  the device resets. Nothing the signer holds is saved anywhere.
- No network connectivity: Wi-Fi, Bluetooth and cellular drivers and
  network protocol families (IPv4/IPv6/packet/unix sockets) are not built;
  NFC is the only wireless interface, used solely for the SeedKeeper card.
  (A minimal kernel NET core remains only because the BCM2079x Kconfig
  entry lives under `net/nfc/Kconfig`; release also drops USB, HID and
  serial SysRq.)  No Python runs on the device. All transaction data moves
  by camera QR codes and the screen.
- No signer-side RNG for seeds: entropy comes from the user's rolls,
  flips and draws, or from the SeedKeeper card's own generator.
- Delivery safety: dev images are `fastboot boot`ed only (never
  flashed to `boot`); release images go to `recovery` only, and the
  delivered signer is started only from a complete power-off with USB
  disconnected.
- Pinned supply chain: every third-party dependency is a SHA-256-pinned
  archive, and upstream changes are tracked as a small commit series
  on our fork, rebased onto new Goldfish releases with normal git.

## How it runs

One static ARM binary is PID 1 (supervisor) on bare Linux 7.3
(declared LTS, from the shared `../linux` tree next to this checkout;
the build enforces that branch, clean). It mounts only
proc/sysfs/devtmpfs — no device-storage handling at all — forks the
app under the supervisor, and serves the camera and the SeedKeeper
card from in-process children. The 240×426 logical UI is scaled to
fill the 1080×1920 panel; camera preview blits raw 1080×1080 frames
straight to the framebuffer while a background worker decodes QR
codes. Release builds have no serial shell and no busybox; dev builds
add a serial shell (native front door plus busybox `sh`), self-tests
and scripted UI hooks over dedicated ACM endpoints for shell, file
transfer and kernel logs.

## Quick start

```sh
git clone <this-repo> && cd goldfish-nexus
bash scripts/setup-upstream.sh      # init goldfish/ submodule (sparse+blobless; NOT --recurse-submodules)
bash scripts/build-deps.sh          # verify/fetch pinned archives into the checkout
bash scripts/build-sim.sh           # build simulator -> /tmp/goldfish-nexus/artifacts/build/pio/sim/program
bash scripts/run-sim.sh --shots     # deterministic headless screenshot flow (228 PPMs)
bash scripts/run-tests.sh           # 183 Unity tests + SeedKeeper/nexus5 host suites
PYTHON=$(bash scripts/setup-e2e.sh) \
  PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 133 e2e tests against the project sim

# Nexus 5 (shared ../linux kernel tree; dev image via fastboot boot, never flash boot)
bash scripts/build-image.sh --dev
fastboot boot artifacts/goldfish-nexus-bare-dev.img
```

GitHub Actions (`.github/workflows/ci.yml`) builds the simulator, runs the
host/e2e/screenshot checks, and produces a reproducible release image +
manifest with GitHub build-provenance attestations; verify downloads with
`gh attestation verify <file> --repo eugenesan/goldfish-nexus` and
`sha256sum -c SHA256SUMS`.  See `docs/build.md` and `docs/security.md` for the
supply-chain and trusted-baseline (factory image → flash → fastboot →
About fingerprint) procedures.

`bash scripts/run-sim.sh` opens the interactive 240×320 X11 window
(set `DISPLAY`). Builds use the pinned PlatformIO venv from
`scripts/setup-pio.requirements`; wrappers create it automatically
under `artifacts/deps/pio-venv` when no `pio` is found.

## Project layout

- `goldfish/` — submodule of our fork `eugenesan/goldfish` (branch
  `master`); `goldfish/firmware/` holds the Goldfish application, sim,
  unit tests and e2e tests. Daily firmware work, rebases onto
  upstream and PRs happen inside `goldfish/` with normal git tools;
  this outer repo only bumps the submodule commit. Initialize it with
  `scripts/setup-upstream.sh` (sparse, blobless, single-branch) —
  never `--recurse-submodules`, which fetches full objects for all refs.
- `components/` — Nexus 5 platform code borrowed from kern-nexus
  (display/BSP, bare PID 1 init, camera, NFC/SeedKeeper C stack) plus
  the `goldfish` target entry point and ARM build.
- `scripts/` — build wrappers for the simulator, tests and Nexus
  image (`build-kernel.sh`, `build-goldfish.sh`, `build-image.sh`),
  pinned-dependency handling, and device helpers in `scripts/dev/`.
- `artifacts/downloads/` — persistent SHA-256-pinned source archives
  (LVGL, libwally-core, secp256k1-zkp, mbedTLS, busybox), ignored by git.

Generated output never lands in the source tree: it goes under
`GOLDFISH_NEXUS_TMP` (default `/tmp/goldfish-nexus`) in
`artifacts/{build,deps,tests}`; use `GOLDFISH_NEXUS_TMP="$PWD/.gf-build"`
for a project-local target root. Upstream sources are never written by
the build either (`version.h` goes under the target root).

## Further reading

- [`docs/status.md`](docs/status.md) — current picture, verification
  baseline and open items.
- [`docs/build.md`](docs/build.md) — build, test and device workflow.
- [`docs/camera.md`](docs/camera.md) — camera/QR pipeline.
- [`docs/security.md`](docs/security.md) — security model, hardware
  limits (unlocked bootloader), secure-use recommendations and audit
  disposition.
- [`docs/hardware.md`](docs/hardware.md) — modem/radio and
  TrustZone/QSEECOM posture (imported kern investigation, 7.3 specifics).
- [`docs/design.md`](docs/design.md) — architecture, key decisions,
  upstream snapshot and every deviation from upstream.
- [`docs/archive/`](docs/archive/) — historical bootstrap and early
  development reports.

Upstream Goldfish is MIT-licensed (Alby Inc.); see the root `LICENSE`.
