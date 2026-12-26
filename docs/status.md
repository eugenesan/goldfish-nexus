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
| release image | `artifacts/goldfish-nexus-release.img` (delivered to `recovery`; build verified, not yet delivery-flashed) |
| host baseline | 183 Unity unit tests + SeedKeeper/nexus5 host suites, 133 e2e tests, 228 deterministic screenshot frames |

## What works

- Goldfish signer in the simulator and as a static ARM bare image for
  the Nexus 5 (PID 1 supervisor, wipe-on-power-off, serial shells).
- §4.9 UI: hamburger menu on Home/Wallet (Power off, SeedKeeper,
  Settings, About), Power-off page, short/long power-button behaviour,
  New/Load Seed with SeedKeeper, Back up SeedKeeper save, SeedKeeper
  maintenance hub, unified sighash `0x21` for segwit ECDSA.
- Real SeedKeeper/NFC over BCM2079x: identify/login/info/list and
  stack-level generate verified on a real card; UI hub flows verified
  in the simulator and on device for read-only operations.
- Camera (see `camera.md`): native 1080x1080 preview blitted straight
  to fb0, background native-frame QR decode, AE/AF trigger, written-word
  still/band reading.  User-verified live preview feel; the camera page
  closes when the screensaver idle timer fires.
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
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 133 e2e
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
- External security audit (see `security.md` and
  `docs/archive/security-review-2026-12-25.md`): findings G1–G16 are closed.
  G10/G15/G16 closed 2026-12-25: simulator worker threads with
  fault-injecting mock card (replay/swap/cancel e2e) plus GPT failure host
  tests; SHA-256 startup self-test and `--selftest sha` pass on-device for
  mbedTLS/PSA/fallback; kernel wipe gates the completion blink on sampled
  post-wipe verification; G16 ignores the BCB entirely (release builds make
  no flash writes; boot-hygiene BCB clears and kernel `misc` GPT-lookup/clear
  removed; dev-shell BCB helpers remain dev-only).  Accepted decisions:
  XBT/BTC notification is sufficient; SeedKeeper treatment is sufficient;
  Android co-existence is user choice with mitigation recommendation to
  flash the release image to both `boot` and `recovery`; crash/unexpected
  power-off mitigation is to boot+power-off again or force the bootloader
  (Power+Vol-) and choose Power off; hardware/physical attacks and upstream
  build authenticity are out of scope.  GitHub CI (`.github/workflows/ci.yml`)
  runs host tests/e2e/screenshots, builds the release image twice clean
  (byte-identical image+manifest check), uploads image/manifest/SHA256SUMS
  and attests build provenance via GitHub artifact attestations; push the
  outer, goldfish, and kernel commits before the workflow can fetch them.
  Kernel branch rebased onto stable v7.3.11 (no conflicts); goldfish
  firmware rebased onto upstream v0.6.0 (conflict in test_singlesig resolved,
  scanner outline + Seed ready Test backup/Use now adopted).  Device
  smoke-test passed (7.3.11 uname, SHA-256 self-test 0 failures, 166/166
  unified vectors, GPT verify ok).  183 Unity, 133 e2e, 228 deterministic
  screenshots.  Reproducible release builds after both rebases verified
  2026-12-25: two clean builds -> identical image sha256
  (`823d5750…`), logical words `month extend change hen`.
  Hardware only: release delivery test to `recovery` (only when told; dev
  flow remains `fastboot boot`), and stale-BCB boot verification with
  `boot-recovery` / `bootonce-bootloader` contents (normal boot, Vol+ gate
  timeout, power-off/panic wipe boot); clear only the first 2 KiB of `misc`
  once from dev/TWRP if needed (never erase the whole partition; the lock
  byte is at `+0x4010`).
- Real-card UI load/new/save/delete end-to-end on a card with a
  disposable secret (existing card secrets must not be deleted).
- `.gitmodules` still uses the HTTPS fork URL (both remotes are SSH and
  pushed); flipping it to SSH + `git submodule sync` is cosmetic.
- Optional: Unity/e2e dependency hash pinning; screenshot PNG conversion;
  version/tag policy.
- camd.c still carries kern-nexus's compiled-out 3.4 transport branches
  (`CAMD_V4L2=1` always on 7.3); removing them is cosmetic and was not
  worth the regression risk.
