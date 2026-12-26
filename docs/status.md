# goldfish-nexus — current status

Read this first in a new session.  Hard rules are in `AGENTS.md`;
build/device recipes are in `build.md`, the camera pipeline in
`camera.md`, the security model/secure-use guide in `security.md`,
and architecture/design decisions plus upstream snapshot/deviations
in `design.md`.  Historical bootstrap and early development reports
are in `archive/`.

| | |
|---|---|
| upstream base | Goldfish `v0.6.0` (`1f3aa8b`) via `goldfish/` submodule (fork `eugenesan/goldfish` master, MIT) |
| kernel | Linux **7.3 only**, [`qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe) rebased onto v7.3.11 (declared LTS through end of 2028), cloned as `../linux` or `KERNEL_TREE` |
| repos | outer repo + fork `master` pushed (2026-12-24, SSH) |
| dev image | `artifacts/goldfish-nexus-dev.img` (`fastboot boot` only; never flash `boot`) |
| release image | `artifacts/goldfish-nexus-release.img` (delivered to `recovery`; build verified; camera/SeedKeeper/battery hardware-validated; delivery-flash test still pending) |
| host baseline | 183 Unity unit tests + SeedKeeper/nexus5 host suites, 136 e2e tests, 228 deterministic screenshot frames |

## What works

- Goldfish signer in the simulator and as a static ARM bare image for
  the Nexus 5 (PID 1 supervisor, wipe-on-power-off, serial shells).
- §4.9 UI: hamburger menu on Home/Wallet (Power off, SeedKeeper,
  Settings, About), Power-off page, short/long power-button behaviour,
  New/Load Seed with SeedKeeper, Back up SeedKeeper save, SeedKeeper
  maintenance hub, unified sighash `0x21` for segwit ECDSA.
- Real SeedKeeper/NFC over BCM2079x: identify/login/info/list and
  stack-level generate verified on a real card; UI hub flows verified
  in the simulator and on device for read-only operations.  First-use
  card check accepts only via **Send PIN**; Cancel forgets, Identify does
  not accept, and a different card is refused then offered for checking.
  PIN entry reuses the just-checked open secure session (no slow card
  re-identify); hardware card info/secrets flows tested with a real card
  and SeedKeeper flows validated in the release image (2026-12-26).
- Battery/charger: MAX17040/BQ24190/PM8941 SMBB/extcon drivers are explicit
  in both kernel configs and enforced by the kernel build gate (release
  config trim cannot silently drop the battery indicator again); battery
  indicator/charger validated in the release image (2026-12-26).
- Camera (see `camera.md`): native 1080x1080 preview blitted straight
  to fb0, background native-frame QR decode, AE/AF trigger, written-word
  still/band reading.  User-verified live preview feel; the camera page
  closes when the screensaver idle timer fires.  Release kernel keeps
  local `AF_UNIX` sockets for the camera process (`CONFIG_UNIX=y`);
  release-image camera scanning validated on hardware (2026-12-26).
- Settings/About/Analyze Device: RAM-only brightness (default 50%),
  screensaver idle (default 60 s), session timeout (default 300 s,
  wipe + power-off on expiry); About shows version + battery state and
  folds in Analyze Device (bootloader-chain + primary/backup GPT/boot/
  recovery hashes and device fingerprint v2 words; full SHA-256 on the
  page; no file-state hash, no boot-reason/BCB fields).
- Power-off page (kern-style): light device fingerprint measured in a
  worker, "Details: About page" referral, second wipe-reboot note and
  red USB/charger-connected warning (follows connection live); battery
  icon + bolt at the top-left of Home/Wallet (no % there; % on About
  and the power-off page).  About shows Device fingerprint, Recovery
  (logical), and Boot (logical) and uses the documented device-state
  wording.  A missed Vol+ gate powers off (release wipe path) instead of
  rebooting into boot, preventing boot loops when the signer is installed
  to both boot and recovery.

## Verification recipes

```sh
bash scripts/setup-upstream.sh      # init goldfish/ submodule (sparse+blobless)
bash scripts/build-deps.sh
bash scripts/build-sim.sh
bash scripts/run-tests.sh                    # 183 Unity + SeedKeeper/nexus5 host tests
bash scripts/run-sim.sh --shots              # 228 deterministic frames
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 136 e2e
SKIP_KERNEL=1 bash scripts/build-image.sh --dev
fastboot boot artifacts/goldfish-nexus-dev.img   # never flash boot
/init --selftest sha                         # SHA-256 mbedTLS/PSA/fallback vectors
/init --selftest vectors                     # 166 unified vectors on device
/init --selftest cam                         # camera smoke test
```

## Open items

- Native 1080x1920 UI metrics/fonts: the target currently runs
  the 240x426 logical UI scaled 4.5x to fill the panel (elements large
  but accepted for now; mild gray-font fringing on hardware).
- Security audits (see `security.md` and `archive/`): first-review G1–G16
  closed.  Follow-up review (archive/security-review-followup-2026-12-25.md):
  F1 card acceptance and F2 release camera `AF_UNIX` fixed; F3 GPT
  partition-name alias fixed (bootloader-disassembly-confirmed;
  bootloader-compatible UTF-16/terminator duplicate checks protect both
  boot and recovery; two host tests added); F4 crash-wipe documented
  mitigation (second wipe boot
  with a few quick completion blinks; another firmware boot+power-off or
  Vol-+Power bootloader Power off without charger; flash release to both
  `boot` and `recovery` so Android cannot start); F5 CI hardened (pinned
  kernel commit; pinned Ubuntu 26.04 snapshot toolchain script; final
  `v?X.Y.Z` tags build twice on fresh runners with ccache disabled and
  compare bytes, RC/manual build once with ccache and are not gated;
  malformed tags fail; actions pinned by SHA; numeric version tags); F6
  wording/docs corrected; F7 early Cancel and
  leftover `goldfish-temp` notice fixed.  Release camera, SeedKeeper and
  battery/charger validation passed on hardware (2026-12-26).  `v0.6.0-rc0`
  must not be used with real cards or funds; publish a new release from this
  tree.
  Accepted decisions: XBT/BTC notification sufficient; SeedKeeper treatment
  sufficient; Android co-existence user choice (mitigation: flash release to
  both `boot` and `recovery`); hardware/physical attacks and upstream build
  authenticity out of scope.  GitHub CI (`.github/workflows/ci.yml`) runs
  host tests/e2e/screenshots against the pinned kernel commit; final
  `v?X.Y.Z` tags install the pinned Ubuntu snapshot toolchain, build the
  release image twice on separate fresh runners with ccache disabled and
  compare image/manifest/SHA256SUMS bytes before attesting the exact compared
  bytes/publishing, while RC/manual runs build once with ccache and are not
  reproducibility-gated; uploads image/manifest/SHA256SUMS and attests build
  provenance via GitHub artifact attestations; push the outer, goldfish, and
  kernel commits before the workflow can fetch them.
  Kernel branch rebased onto stable v7.3.11; goldfish firmware rebased onto
  upstream v0.6.0 (scanner outline + Seed ready Test backup/Use now adopted).
  Device smoke-test passed before the follow-up fixes (7.3.11 uname, SHA-256
  self-test 0 failures, 166/166 unified vectors, GPT verify ok).  183 Unity,
  136 e2e, 228 deterministic screenshots.  Reproducible release builds after
  both rebases verified 2026-12-25; after the follow-up, battery and
  SeedKeeper fixes two clean builds verified (`e31e84dc…`, logical words
  `congress lucky habit rare`, outer `8ea583b`, goldfish `bf81ab5`,
  kernel `e769008`).
  Hardware validated on release 2026-12-26: camera scanning with
  `CONFIG_UNIX=y`, SeedKeeper, and battery/charger.  Remaining hardware only:
  release delivery to `recovery` (only when told; dev flow remains
  `fastboot boot`), power-off wipe second boot with a few quick completion
  blinks, forced crash/panic wipe, and stale-BCB boot verification with
  `boot-recovery` / `bootonce-bootloader` contents; clear only the first
  2 KiB of `misc` once from dev/TWRP if needed (never erase the whole
  partition; the lock byte is at `+0x4010`).
- Real-card UI load/new/save/delete end-to-end on a card with a
  disposable secret (existing card secrets must not be deleted).
- `.gitmodules` still uses the HTTPS fork URL (both remotes are SSH and
  pushed); flipping it to SSH + `git submodule sync` is cosmetic.
- Optional: Unity/e2e dependency hash pinning; screenshot PNG conversion;
  digest-pinned base runner image for exact local reproduction (manifest
  records exact toolchain versions; release runners already use the pinned
  Ubuntu snapshot toolchain via `scripts/ci-release-toolchain.sh`).
- camd.c still carries kern-nexus's compiled-out 3.4 transport branches
  (`CAMD_V4L2=1` always on 7.3); removing them is cosmetic and was not
  worth the regression risk.
