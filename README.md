# goldfish-nexus

A stateless Bitcoin signer for the LG Nexus 5, ported from
[Goldfish](https://github.com/getAlby/goldfish) (upstream `v0.6.0`, commit `1f3aa8b`, MIT).
[Goldfish](https://github.com/getAlby/goldfish) is a camera-based,
native-segwit signer: seeds are created from dice rolls, coin flips or
drawn words, transactions are scanned in as QR codes, reviewed on
screen and signed. goldfish-nexus brings that signer to the Nexus 5 as
a self-contained bare Linux image (its own kernel and initramfs, no
Android), borrowing Nexus 5 platform code from the separate
kern-nexus project. It is not part of kern-nexus: that project's phone
image stays untouched and remains the default boot; goldfish-nexus
ships parallel dev/release images (`goldfish-nexus-{dev,release}.img`).

On the phone, a release image lives in the `recovery` partition by default:
hold Volume Up while powering on and keep holding through the ~3 s startup
gate (the backlight intensity change is the boot cue; the gate opens about
0.9 s later) to start the signer; a plain power-on boots Android normally.
Dev images are RAM-booted over fastboot for testing and are never flashed
to `boot`.

## Screenshots

| Home | Menu | About |
| --- | --- | --- |
| ![Home screen](docs/screenshot-home.png) | ![Menu](docs/screenshot-menu.png) | ![About page](docs/screenshot-about.png) |

Captured from the Nexus 5 dev image (release images share the same UI).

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
  channel required; any printable 4–16 character PIN, hidden by default
  with an eye button to show characters.
- Wallet options -> Addresses: address text and QR fit one small screen;
  tapping the QR opens it full screen; the title opens an address-slot
  drop-down and the three-dot menu switches Receive/Change (active multisig
  wallet, or single-key on the Network setting, with a TESTNET caption; a
  held multisig is marked "multisig not in use", and a failed derivation shows
  an error without a QR).
- Device screens: battery indicator, RAM-only Settings (brightness,
  screensaver, session timeout), an About page with battery state,
  Device fingerprint, Recovery (logical) and Boot (logical) hashes
  (words plus full SHA-256 to compare against the image manifest), and a
  power-off page that shows the device fingerprint before wiping and
  shutting down.
- A desktop simulator (X11 window, scripted headless runs) exercises
  the whole UI without a phone, and is where most development happens.

## Principles

- Stateless by design: the seed and keys live only in RAM, the app
  writes nothing to flash, and there is no PIN or settings storage
  (settings reset on every boot). Powering off wipes memory before
  the device resets. Nothing the signer holds is saved anywhere.
- No network connectivity: Wi-Fi, Bluetooth and cellular drivers and
  network protocol families (IPv4/IPv6/packet) are not built (local unix
  sockets stay: the camera process uses them);
  NFC is the only wireless interface, used solely for the SeedKeeper card.
  (A minimal kernel NET core remains only because the BCM2079x Kconfig
  entry lives under `net/nfc/Kconfig`; release also drops USB, HID and
  serial SysRq.)  No Python runs on the device. All transaction data moves
  by camera QR codes and the screen.
- No signer-side RNG for seeds: entropy comes from the user's rolls,
  flips and draws, or from the SeedKeeper card's own generator (card-new
  uses the card generator only; the Qualcomm hardware RNG `/dev/hwrng` is
  used only for secure-channel session crypto and blinding, never mixed into
  seed entropy).
- Delivery safety: dev images are `fastboot boot`ed only (never
  flashed to `boot`); release images go to `recovery` only, and the
  delivered signer is started only from a complete power-off with USB
  disconnected.
- Pinned supply chain: every third-party dependency is a SHA-256-pinned
  archive, and upstream changes are tracked as a small commit series
  on our fork, rebased onto new Goldfish releases with normal git.

## How it runs

One static ARM binary is PID 1 (supervisor) on bare Linux 7.3
(declared LTS, [eugenesan/linux-msm8974 branch
`qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe),
rebased on stable v7.3.11; clone it next to this checkout as `../linux`
or set `KERNEL_TREE`, and the build enforces that branch, clean). It mounts only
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

### Install a CI-built release image (phone)

> **Do not use `v0.6.0-rc0` with real cards or funds.** It predates the
> follow-up security fixes (card acceptance and release camera sockets) and
> used the old `-bare-` artifact names. Use a newer tagged release.

CI publishes a release with GitHub build provenance on every version tag
(GitHub **Releases**; tag names may be `v*` or numeric, e.g.
`0.0.1-rc1`).  Download `goldfish-nexus-release.img`, its `.manifest` and
`SHA256SUMS`, then verify them before flashing:

```sh
sha256sum -c SHA256SUMS
gh attestation verify goldfish-nexus-release.img --repo eugenesan/goldfish-nexus
gh attestation verify goldfish-nexus-release.img.manifest --repo eugenesan/goldfish-nexus

# install on the phone (default delivery: recovery only; never flash a dev image)
fastboot flash recovery goldfish-nexus-release.img
# to try without flashing:
fastboot boot goldfish-nexus-release.img    # hold Vol+ through the ~3 s startup gate
```

GitHub Releases also contain the manifest and `SHA256SUMS`; the workflow
attests all three files with GitHub build provenance.  See
[`docs/security.md`](docs/security.md) for the trusted-baseline procedure
and optional Android-mitigation install to both `boot` and `recovery`.

### Build from source / simulator

```sh
git clone <this-repo> && cd goldfish-nexus
git clone --branch qcom-msm8974-7.3.y-wipe \
  https://github.com/eugenesan/linux-msm8974.git ../linux
bash scripts/setup-upstream.sh      # init goldfish/ submodule (sparse+blobless; NOT --recurse-submodules)
bash scripts/build-deps.sh          # verify/fetch pinned archives into the checkout
bash scripts/build-sim.sh           # build simulator -> /tmp/goldfish-nexus/artifacts/build/pio/sim/program
bash scripts/run-sim.sh --shots     # deterministic headless screenshot flow (228 PPMs)
bash scripts/run-tests.sh           # 186 Unity tests + SeedKeeper/nexus5/provisioning host suites
PYTHON=$(bash scripts/setup-e2e.sh) \
  PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 164 e2e tests against the project sim

# Nexus 5 dev image (built from the kernel branch linked above)
bash scripts/build-image.sh --dev
fastboot boot artifacts/goldfish-nexus-dev.img
```

### Continuous integration

`.github/workflows/ci.yml` runs on version tags (`v*` or numeric like
`0.0.1-rc1`) and manual dispatch only — not on every push or PR.  On
`ubuntu-26.04` runners it:
- runs the simulator build, host unit suite, e2e suite and two deterministic
  screenshot runs (compared with `diff`);
- checks out the kernel branch at the commit pinned in
  `components/nexus5/kernel-commit` plus the goldfish submodule;
- validates version tags (`v?X.Y.Z` final or `v?X.Y.Z-pre` pre-release);
  malformed tags fail;
- installs the pinned Ubuntu 26.04 snapshot toolchain
  (`scripts/setup-toolchain.sh`) in the release runner;
- builds the release image once with `--clean --release` and ccache enabled,
  cross-checks manifest and image SHA-256, attests the built bytes, uploads
  `goldfish-nexus-release.img`, its manifest and `SHA256SUMS`, and creates
  GitHub build-provenance attestations with actions pinned by commit hash;
- on a version tag, publishes a GitHub Release marked **Pre-release** pending
  local validation.  To validate a CI artifact,
  build the same tag/commits locally with the same pinned toolchain and
  compare the image SHA-256 and logical hash with the CI image/manifest; the
  manifest records exact gcc/ld/make/python versions.

`bash scripts/run-sim.sh` opens the interactive 240×320 X11 window
(set `DISPLAY`). Builds use the pinned PlatformIO venv from
`scripts/setup-pio.requirements`; wrappers create it automatically
under `artifacts/deps/pio-venv` when no `pio` is found.

## Safe usage

The full security model, limitations and secure-use checklist are in
[`docs/security.md`](docs/security.md).  The short version for a real device:

### Establish a trusted baseline
a. Install the latest stock Nexus 5 factory image — Android 6.0.1
   (M4B30Z, Dec 2016) from
   https://developers.google.com/android/images#hammerhead — for a known
   baseline and to clear prior state.
b. Download and verify the latest goldfish-nexus release image + manifest
   (`sha256sum -c SHA256SUMS` and the GitHub artifact attestation).
c. Flash the verified release image to `recovery` and/or `boot` (default:
   `recovery`; flashing the release image to both `boot` and `recovery` is
   the recommended mitigation when choosing to remove co-installed Android).
   Never flash a dev image.
d. `fastboot boot` the verified release image from the trusted host for the
   measurement (hold Volume Up through the ~3 s startup gate); a running installed
   image can only be tamper-evidence.  CI does not publish a dev image, so do
   not substitute one here.
e. Open Menu → About (Analyze Device): confirm `Recovery (logical)` matches
   the manifest's logical SHA-256 (and `Boot (logical)` too when installed
   to `boot`), and record the full `Device fingerprint` SHA-256.  The 4
   words are convenience only; if measurement is incomplete or mismatched,
   do not enter a seed or PIN.
f. Store the phone and card in tamper-evident/separate custody.  If device
   alternation is suspected, repeat from (a) to (e) with fresh factory and
   verified firmware.
g. During normal use, comparing the displayed `Device fingerprint` (About or
   Power off page) with the recorded baseline is tamper-evidence only,
   assuming access to the device was restricted to you.  A changed
   fingerprint means stop.  A matching fingerprint is not proof against
   replaced firmware: if access was not restricted or tampering is suspected,
   assume tampering and repeat the guidelines from (a); to verify the phone,
   RAM-boot the verified release image from a trusted computer.

### Day-to-day safety
- Start the signer only from a complete power-off with USB disconnected:
  hold Volume Up while powering on and keep it held through the ~3 s
  startup gate.  The backlight intensity change is the boot cue; the gate
  opens about 0.9 s later, and Home appears about 1.5 s after Vol+ is
  accepted.  Do not enter it from a running or crashed Android or from
  charger boot.  A missed gate does not reboot into `boot`: it requests
  `POWER_OFF`, and the release kernel performs the warm-reboot wipe cycle
  (wipe, sampled verification, LED blink) and powers off.  With the release
  only in `recovery`, a plain power-on boots Android; with the release in
  both `boot` and `recovery`, a missed gate looks like a brief power-off,
  not the signer.
- Power off from the menu (or let the session timeout fire; default 300 s)
  and disconnect USB first.  The screensaver (default 60 s) blanks the
  screen but is not a lock; there is no device PIN and the seed stays in
  RAM until power-off/session timeout.
- A wipe power-off performs a short second (wipe) boot and signals completion
  with a few quick notification-light blinks before powering off.  If that
  second boot with the completion blink does not happen (or an unexpected
  reboot/panic occurs), assume the wipe failed: perform another
  firmware boot and power off normally (another power-off cycle triggers the
  wipe), or force the bootloader with Volume-Down + Power and choose
  **Power off** there — do this without a charger attached.  Do not boot
  Android or leave the phone running with potentially unwiped RAM.  Flashing
  the release image to both `boot` and `recovery` is recommended so Android
  cannot start in this situation.
- Treat SeedKeeper cards as trusted external devices: use SeedKeeper →
  Identify and compare the words **and** full SHA-256 before entering the
  PIN; on the card-check screen only **Send PIN** accepts the card, **Cancel**
  forgets it, and Identify does not accept it.  Prefer trusted cards and
  dice/coin/drawn seeds for highest assurance.  Cards are not paired/pinned
  — the card is trusted by the user.  If card-new fails or is cancelled while
  writing, check SeedKeeper secrets and delete any leftover `goldfish-temp`
  temporary secret.
- Unified sighash `0x21` is shown as `UNIFIED|ALL`, with a review warning
  that it is valid only on XBT (Bitcoin on Blake2b), not BTC; it is the user's
  choice — sign only when the warning matches your intent. Native segwit only
  (P2WPKH, `wsh(sortedmulti)`).

## Project layout

- Kernel: [eugenesan/linux-msm8974, branch
  `qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe)
  (Linux 7.3.11 stable + MSM8974/Nexus 5 platform, camera/NFC and RAM-wipe
  changes).  Not vendored here; clone next to this checkout as `../linux`
  or point `KERNEL_TREE` at it.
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
  (LVGL, libwally-core, secp256k1-zkp, busybox), ignored by git.
  Shared crypto (`components/crypto`: software SHA-256, public-domain SHA-1
  HMAC-SHA1, libwally `wally_aes` AES-CBC) needs no additional archive.

Build output goes under the selected target root `GOLDFISH_NEXUS_TMP` (default
`/tmp/goldfish-nexus`) in exactly `artifacts/{build,deps,tests}`.  The target
root can also be inside the checkout: `GOLDFISH_NEXUS_TMP="$PWD"` (or `.`)
confines generated files to the checkout's `artifacts/{build,deps,tests}`,
and `GOLDFISH_NEXUS_TMP="$PWD/.gf-build"` uses `.gf-build/artifacts/...`.
`--clean` removes only those generated roots/targets and preserves sibling
artifacts such as `artifacts/downloads/`.  Upstream sources are never written
by the build (`version.h` goes under the target root).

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
