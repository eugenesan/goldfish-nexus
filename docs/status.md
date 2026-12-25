# goldfish-nexus — current status

Read this first in a new session.  Hard rules are in `AGENTS.md`;
build/device recipes are in `build.md`, the camera pipeline in
`camera.md`, the security model/secure-use guide in `security.md`,
and architecture/design decisions plus upstream snapshot/deviations
in `design.md`.  Historical bootstrap and early development reports
are in `archive/`.

| | |
|---|---|
| upstream base | Goldfish `ea64363` via `goldfish/` submodule (fork `eugenesan/goldfish` master, MIT) |
| kernel | Linux **7.3 only**, `qcom-msm8974-7.3.y-wipe` (declared LTS through end of 2028), shared `../linux` tree |
| repos | outer repo + fork `master` pushed (2026-12-24, SSH) |
| dev image | `artifacts/goldfish-nexus-bare-dev.img` (`fastboot boot` only; never flash `boot`) |
| release image | `artifacts/goldfish-nexus-bare-release.img` (delivered to `recovery`; build verified, not yet delivery-flashed) |
| host baseline | 182 unit tests, 123 e2e tests, 201 deterministic screenshot frames |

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
  and the power-off page).

## Verification recipes

```sh
bash scripts/setup-upstream.sh      # init goldfish/ submodule (sparse+blobless)
bash scripts/build-deps.sh
bash scripts/build-sim.sh
bash scripts/run-tests.sh                    # 182 unit tests
bash scripts/run-sim.sh --shots              # 201 deterministic frames
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 123 e2e
SKIP_KERNEL=1 bash scripts/build-image.sh --dev
fastboot boot artifacts/goldfish-nexus-bare-dev.img   # never flash boot
/init --selftest vectors                     # 166 unified vectors on device
/init --selftest cam                         # camera smoke test
```

## Open items

- Native 1080x1920 UI metrics/fonts: the target currently runs
  the 240x426 logical UI scaled 4.5x to fill the panel (elements large
  but accepted for now; mild gray-font fringing on hardware).
- External security audit (see `security.md` and
  `docs/archive/security-review-2026-12-25.md`); High/Medium fixes from
  the first review are in, remaining open: startup SHA-256 self-test (G15),
  target/sim worker regression harness with fault-injecting mock card
  (G10), signed manifests / independent reproducibility result (G14),
  kernel-side misc GPT lookup (G16).  Reproducible release builds
  verified 2026-12-25: two clean builds -> identical image sha256
  (`ae695580…`) and logical hash/words (`trigger goose rail wrestle`).
  Release delivery test: flash a
  release image to `recovery` and boot it as delivered (only when told;
  dev flow remains `fastboot boot`).
- Real-card UI load/new/save/delete end-to-end on a card with a
  disposable secret (existing card secrets must not be deleted).
- `.gitmodules` still uses the HTTPS fork URL (both remotes are SSH and
  pushed); flipping it to SSH + `git submodule sync` is cosmetic.
- Optional: Unity/e2e dependency hash pinning; screenshot PNG conversion;
  version/tag policy.
- camd.c still carries kern-nexus's compiled-out 3.4 transport branches
  (`CAMD_V4L2=1` always on 7.3); removing them is cosmetic and was not
  worth the regression risk.
