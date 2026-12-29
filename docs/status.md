# goldfish-nexus — current status

Read this first in a new session.  Hard rules are in `AGENTS.md`;
build/device recipes are in `build.md`, the camera pipeline in
`camera.md`, the security model/secure-use guide in `security.md`,
and architecture/design decisions plus upstream snapshot/deviations
in `design.md`; the failsafe RAM-wipe hardware test report is in
`security.md` §7.  Historical bootstrap and early development reports
are in `archive/`.

| | |
|---|---|
| upstream base | Goldfish `v0.6.0` (`1f3aa8b`) via `goldfish/` submodule (fork `eugenesan/goldfish` master, MIT) |
| kernel | Linux **7.3 only**, [`qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe) rebased onto v7.3.11 (declared LTS through end of 2028), cloned as `../linux` or `KERNEL_TREE` |
| repos | outer repo + fork `master` pushed (2026-12-24, SSH) |
| dev image | `artifacts/goldfish-nexus-dev.img` (`fastboot boot` only; never flash `boot`) |
| release image | `artifacts/goldfish-nexus-release.img` (delivered to `recovery`; build verified; camera/SeedKeeper/battery and recovery delivery/power-off hardware-validated; see `security.md` §7) |
| host baseline | 186 Unity unit tests + shared-crypto KATs + SeedKeeper/nexus5/provisioning host suites, 164 e2e tests, 228 deterministic screenshot frames |

## What works

- Goldfish signer in the simulator and as a static ARM bare image for
  the Nexus 5 (PID 1 supervisor, wipe-on-power-off, serial shells).
- Crypto migration (`components/crypto`): mbedTLS/PSA removed; shared
  software SHA-256, public-domain SHA-1 HMAC-SHA1 and libwally `wally_aes`
  AES-CBC; host KATs + golden `device_verify` digests, 186 Unity, 164 e2e,
  228 screenshots, two byte-identical clean release builds, on-device
  `--selftest sha`/`vectors` and real-card SeedKeeper identify/login/info/list/
  temp-generate all passed (2026-12-26).
- §4.9 UI: hamburger menu on Home/Wallet (Power off, SeedKeeper,
  Settings, About), Power-off page, short/long power-button behaviour,
  New/Load Seed with SeedKeeper, Back up SeedKeeper save, SeedKeeper
  maintenance hub, unified sighash `0x21` for segwit ECDSA.
- Wallet options -> Addresses: address text and QR share one screen without
  scrolling on 240x320.  The top title (Receive #n / Change #n) opens a
  drop-down of address slots 0-19; the three-dot menu selects Receive/Change.
  Tapping the QR opens it full screen on black like the signed-PSBT QR (tap
  anywhere to go back).  Uses the loaded multisig wallet when one is in use;
  otherwise this seed's single-key BIP-84 addresses follow the Network
  setting, with an amber TESTNET caption.  A descriptor held for another
  passphrase shows the single-key fallback with "Single-key address: multisig
  not in use"; a failed derivation shows "Couldn't derive this address" with no
  QR/full-screen target.  Each chain keeps its position while the screen is
  open; reopening starts at Receive #0.
- SeedKeeper PIN entry: typed characters start hidden and an eye toggle beside
  the title shows/hides them (borrowed from the Passphrase eye); the screen
  re-enters hidden.
- Unified sighash review warning reads "This transaction uses Unified SIGHASH
  (0x21) and is valid only on XBT (Bitcoin on Blake2b). Sign only if that is
  your intention."; long `UNIFIED|ALL` topbar pill no longer covers the
  `Review` title, and Confirm keeps the generic "This only signs. Your wallet
  sends it." footer instead of repeating the warning.
- Mnemonic editor: Enter words' title opens a scrollable word-slot
  dropdown that keeps the selected 12/24 slots: per-row `-` removes a word,
  shifts the following words up and leaves an empty slot at the end; per-row
  `+` inserts an empty word before its row while the last slot is empty
  (discarding the trailing empty slot; greyed/disabled when the last word is
  filled); tap-to-edit; last-word checksum filtering is recomputed on edits; completing the list opens it scrolled to the end with the seed
  fingerprint beside an Accept button (no auto-load); the scrollable hint
  chip strip sits above the keyboard and the checksum hint text is gone.
  Word list is also in the three-dot menu so the checked list/editor can
  reopen in landscape; Back checks all 24 retained slots before discarding;
  page-reading reset initializes `word_len` to the detected word count.
- Backup -> Disk: MicroSeed standard (`NN word`, spaces counted in the
  60-char rows; Pad 0 off drops leading zeros) and compact (first 4 letters
  with gray word numbers) layouts share one unified single-column display,
  one full-width `mono_22` word per line in reading order; Compact cuts words
  to four letters, draws numbers gray, keeps a visible space after the number
  and counts fixed-width 4-character cells (padded) in `n/60`; tapping a word toggles a green written bubble (RAM
  bitmask; one custom-drawn label per cell keeps LVGL heap use low), Layout/
  Rows/Pad 0/Spread in a three-dot menu (Spread Yes evenly across minimum
  sides/rows, Spread No packs rows to capacity), automatic Pad 0 off retry
  when Standard would need a third side, third+ sides drawn in red (red header
  and word text) as a warning, gray rounded row headers with black
  `Side x/y · Row a/b` left and `n/60` right in the word font, all sides in
  one scrollable list and the offline warning; secret labels stay in wiped
  static buffers. Whole BIP-39 word set verified max 8 letters: worst valid
  24-word seed (24 eight-letter words) is 287 chars with Pad 0 on / 278 off
  and needs 3 sides; most seeds fit 2 sides (240 chars), auto-pad0 fallback
  and red-side warning sim-verified. Sim-verified by 164 e2e tests.
- Simulator SeedKeeper virtual card preloads two BIP39 masterseeds: `Sim seed
  12` (all-zero entropy, abandon...about) and `Sim seed 24` (mixed 24-word
  seed, fits two Standard disk sides), selectable from SeedKeeper load without
  typing a seed; host+crypto secure-channel test and 164 e2e cover selecting
  both, hub count/info/delete and save IDs, plus blank-card setup, Change PIN
  preserving secrets, wrong-current try burn, factory-reset confirmations,
  cancel/resume, correct-PIN abort, PIN burn/PUK `FF00` wipe and setup again.
  The virtual card models `setup_done`, PIN/PUK counters and `63Cx`/`9C0C`/
  `FF00`; `SIM_CONTROL` exposes `mock_blank`, `mock_tries` and `mock_status`.
- Real SeedKeeper/NFC over BCM2079x: identify/login/info/list and
  stack-level generate verified on a real card; UI hub flows verified
  in the simulator and on device for read-only operations.  First-use
  card check accepts only via **Send PIN**; Cancel forgets, Identify does
  not accept, and a different card is refused then offered for checking.
  PIN entry reuses the just-checked open secure session (no slow card
  re-identify); hardware card info/secrets flows tested with a real card
  and SeedKeeper flows validated in the release image (2026-12-26).  Card
  maintenance validated on a real SeedKeeper v0.2 card over BCM2079x on
  2026-12-28 (dev firmware, card attached): Change PIN `123456` -> `2468`
  succeeded with all 3 secrets kept, new PIN logged in and Card info showed
  PIN tries 5 / PUK tries 1; Factory reset (two confirmations, 5 wrong PINs
  to blocked/PUK stage, wrong discarded PUK) returned `FF00`, confirmed
  `setup_done=0`, and Set up card again succeeded; Card info with `123456`
  after re-setup shows Protocol 0.2, Setup done, PIN tries 5, PUK tries 1,
  Secrets 0 (card left reusable with default `123456` and no secrets).  No
  legacy v0.1 reset or host GP provisioning was attempted on the device.
  The target Qualcomm hardware RNG node `/dev/hwrng` (`qcom_hwrng`) is present
  and readable (32-byte read validated 2026-12-26) for secure-channel
  session randomness/blinding.
- SeedKeeper card maintenance (UI + stack): hub rows Set up card, Change PIN
  and Factory reset.  Setup uses `INS 0x2A` with exact Krux/pysatochip layout
  and three independent random discarded 16-byte values (fail-closed before
  any APDU if `/dev/hwrng` is unavailable); Change PIN uses `INS 0x44`
  preserving secrets; Factory reset (v0.2 only) has two confirmations, a
  GET_STATUS stage/tries probe and prompted wrong-PIN/PUK burn loop with
  cancel/resume text and `FF00` confirmation via `setup_done=0`; there is no
  PIN-unblock UI and the PUK is never stored/displayed (only PUK tries in
  Card info).  Applet status messages cover `9C07`/`9C0C`/`FF00`/`63Cx`, and
  setup/PIN errors refer to SeedKeeper hub > Card info.  Host-only
  provisioning tooling `scripts/seedkeeper-provision.py` (+ requirements
  script, pinned artifact downloader/cache, fake-module/offline-pip tests,
  `docs/seedkeeper-provisioning.md`) verifies the pinned CAP SHA-256, refuses
  non-virgin/unverified cards, uses pygp with fail-closed auth/rollback, sets
  the public default PIN `123456` and warns to secure on the signer. Host
  artifacts are self-fetched and SHA-256 verified into
  `artifacts/downloads/seedkeeper/` (no side-by-side scratch-tree reliance): CAP, pinned Python
  stack installed via explicit download -> verify -> local pip `--no-index`
  (`--no-deps --no-build-isolation --no-cache-dir`; no PIP URLs or APT cache),
  optional GP jar, and optional `--build-cap` inputs (`ant-javacard.jar`,
  Seedkeeper-Applet source, and Oracle `jc304_kit` fetched from the pinned
  `martinpaljak/oracle_javacard_sdks` archive rather than vendored due Oracle
  redistribution terms; only needed for the optional build tier).  Validated on the Ubuntu 26.04 host over a contact USB
  CCID reader with the real shared card on 2026-12-29: requirements
  `--check-only` reports pygp tree OK (three independent trees `gp`/`pygp`/
  `cap`; `pcscd` accepted via active `pcscd.socket` or service, since Ubuntu
  socket-activates it with `--auto-exit`); all user
  applets (SeedKeeper, SatoChip, RNG test applet) were GP-uninstalled leaving
  ISD/system packages; `seedkeeper-provision.py` installed the pinned CAP
  (8 KB `1FFF`), set up `123456` with tries 5/1 and confirmed the fresh applet
  (new authentikey fingerprint, Logs 0, Secrets 0); rerunning the script
  refused the now non-virgin card before writes.  On-device verification:
  Identify, login `123456`, Card Info Protocol 0.2 / Setup done / PIN 5 /
  PUK 1 / Secrets 0 / Memory 8191, Change PIN `123456` -> `2468` and back to
  `123456` succeeded (one transient NFC link drop wedged the dev NFC stack
  until reboot and left the card at `2468`; a wrong `123456` probe burned one
  try, login `2468` reset tries to 5, and the change back succeeded).  The
  card is left set up with PIN `123456`, Secrets 0, logs 1, 8 KB memory.
- Battery/charger: MAX17040/BQ24190/PM8941 SMBB/extcon drivers are explicit
  in both kernel configs and enforced by the kernel build gate (release
  config trim cannot silently drop the battery indicator again); battery
  indicator/charger validated in the release image (2026-12-26).
- Crash->wipe: release panic notifier arms the RAM marker, writes pre-mapped
  IMEM recovery reason and drops QCOM PS_HOLD directly (PMIC type WARM_RESET
  armed with marker), avoiding blocking restart code in atomic context.
  Hard/soft-lockup detectors are enabled with panic-on-lockup (hardlockup via
  the hrtimer-interrupt buddy detector; no hardware watchdog driver needed),
  so a stuck CPU reaches the same panic notifier.  Hardware-validated
  2026-12-26: bootloader-reason direct reset returned to fastboot; sysrq
  panic warm-reset into the recovery wipe image, wiped, sampled-verified,
  blinked and powered off; hrtimer hard-IRQ panic warm-reset to fastboot;
  `local_irq_disable` hang detected by the buddy hardlockup detector (NMI
  timeout -> panic -> direct warm reset to fastboot); hard-lockup ->
  recovery-partition wipe end-to-end also passed (lockup, panic marker,
  recovery release wipe, sampled verification, blink, clean powerdown).
  Dev-only `/sys/kernel/wipe/test` triggers are behind
  `CONFIG_QCOM_RAM_WIPE_TEST_TRIGGER` (off in shipped configs).
- Stale BCB, hardware-verified 2026-12-26: stale `boot-recovery` is honored
  persistently by LK — normal boot enters the recovery release image (Vol+
  passes the gate and clean UI power-off wipes); without Vol+ the gate
  timeout wipes and powers off once without USB; with USB attached the
  charger boot path re-enters recovery and repeats the gate-timeout/wipe
  cycle until USB is removed or the first 2 KiB of `misc` is cleared.  Stale
  `bootonce-bootloader` is logged as a recovery command but LK neither enters
  fastboot nor clears it; normal boot falls through to the boot partition
  (stock Android), while recovery reboot reasons (power-off, gate timeout,
  panic) take precedence and still boot the recovery wipe image.  Panic with
  either stale command wrote the marker and completed recovery wipe +
  verification + blink + powerdown.  `misc+0x4010` lock byte stayed `01`;
  first 2 KiB cleared and verified zero afterwards.
- Camera (see `camera.md`): native 1080x1080 preview blitted straight
  to fb0, background native-frame QR decode, AE/AF trigger, written-word
  still/band reading.  User-verified live preview feel; the camera page
  closes when the screensaver idle timer fires (including `Words found`
  and `Reading words`).  Release kernel keeps local `AF_UNIX` sockets for
  the camera process (`CONFIG_UNIX=y`); release-image camera scanning
  validated on hardware (2026-12-26).  Written-word capture now ignores
  sensor grain/AE steps in the hold-still detector, requests refocus on
  scan entry, holds AE during camd AF sweeps, averages dim-light stills,
  and closes `PAGE_FOUND` via the saver/short-power path; hardware
  validation of handwritten-word scanning is pending.  On the Nexus target
  a written page is now captured as one or two native frames (a 150ms
  post-tap settle, sharpest frame kept as the upright 1080x810 preview band),
  words are found on a 540x405 half-size view and every strip is cut from
  that same frozen frame; the 150ms shutter no longer resets on movement
  (and finder-only QR false positives no longer disarm it), the result photo
  is area-averaged, and off-page noise pieces beyond the columns are dropped.
  The board/sim keep the still + 2x band path.  Hardware validation of the
  off-hand fixes is pending.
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
  wording.  The release startup gate is a 3 s window anchored at PID 1 setup
  (~0.9 s after the backlight intensity-change cue; Home ~1.5 s after Vol+
  accepted).  A missed Vol+ gate requests `POWER_OFF`; the release kernel
  warm-reboots through the recovery wipe image (wipe, verification, blink)
  and powers off, never restarting the boot partition, preventing boot loops
  when the signer is installed to both boot and recovery.  An uninitiated
  plain boot looks like broken/absent recovery (or Android when only
  `recovery` is replaced).

## Verification recipes

```sh
bash scripts/setup-upstream.sh      # init goldfish/ submodule (sparse+blobless)
bash scripts/build-deps.sh
bash scripts/build-sim.sh
bash scripts/run-tests.sh                    # 186 Unity + crypto KATs + SeedKeeper/nexus5/provisioning host tests
bash scripts/run-sim.sh --shots              # 228 deterministic frames
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 164 e2e
SKIP_KERNEL=1 bash scripts/build-image.sh --dev
fastboot boot artifacts/goldfish-nexus-dev.img   # never flash boot
/init --selftest sha                         # SHA-256/HMAC-SHA1/AES-CBC KATs
/init --selftest vectors                     # 166 unified vectors on device
/init --selftest cam                         # camera smoke test
```

## Open items

- Native 1080x1920 UI metrics/fonts: the target currently runs
  the 240x426 logical UI scaled 4.5x to fill the panel (elements large
  but accepted for now; mild gray-font fringing on hardware).
- Security audits (see `security.md` and `archive/`): first-review G1–G16
  closed.  Security testing report (archive/security-test-report-2026-12-26.md):
  F1 card acceptance and F2 release camera `AF_UNIX` fixed; F3 GPT
  partition-name alias fixed (bootloader-disassembly-confirmed;
  bootloader-compatible UTF-16/terminator duplicate checks protect both
  boot and recovery; two host tests added); F4 crash-wipe direct panic
  reset implemented and hardware-validated (pre-mapped IMEM recovery reason
  + QCOM PS_HOLD drop, PMIC type WARM_RESET at arming; sysrq panic -> warm
  recovery wipe boot with completion blink/powerdown; manual backstop and
  both-partition install remain documented); F5 CI hardened (pinned
  kernel commit; pinned Ubuntu 26.04 snapshot toolchain script; single
  clean build per release with ccache enabled, validated by comparing local
  clean build hash/logical words with CI artifact; malformed tags fail;
  actions pinned by SHA; numeric version tags); F6
  wording/docs corrected; F7 early Cancel and
  leftover `goldfish-temp` notice fixed.  Release camera, SeedKeeper and
  battery/charger validation passed on hardware (2026-12-26).  Final round-3
  review (archived report, reviewed outer `b17478a` / goldfish `6c39671` /
  kernel `19bb92a`) confirmed the F4 crash->wipe failsafe, SeedKeeper RNG
  hardening, 3 s startup gate and CI approach with no new findings.
  Round-4 review (archived report, outer `03e9f76` / goldfish `ea633f5` /
  kernel `19bb92a`) re-verified the mbedTLS/PSA removal, shared
  `components/crypto` facade, KAT suite, `device_verify`, SeedKeeper and
  `unified_sighash` on the new facade with no new findings.
  `v0.6.0-rc0` must not be used with real cards or funds; publish a new
  release from this tree.
  Accepted decisions: XBT/BTC notification sufficient; SeedKeeper treatment
  sufficient; Android co-existence user choice (mitigation: flash release to
  both `boot` and `recovery`); hardware/physical attacks and upstream build
  authenticity out of scope.  GitHub CI (`.github/workflows/ci.yml`) runs
  host tests/e2e/screenshots against the pinned kernel commit; the release
  job installs the pinned Ubuntu snapshot toolchain, builds the release image
  once with ccache enabled, attests/uploads image/manifest/SHA256SUMS, and
  publishes tag builds as GitHub Pre-releases pending local validation.
  Validation is by comparing a clean local build of the
  same tag/commits with the CI image SHA-256 and logical hash; push the outer,
  goldfish, and kernel commits before the workflow can fetch them.
  Kernel branch rebased onto stable v7.3.11; goldfish firmware rebased onto
  upstream v0.6.0 (scanner outline + Seed ready Test backup/Use now adopted).
  Device smoke-test passed before the follow-up fixes (7.3.11 uname, SHA-256
  self-test 0 failures, 166/166 unified vectors, GPT verify ok).  186 Unity,
  162 e2e, 228 deterministic screenshots.  Reproducible release builds after
  both rebases verified 2026-12-25; after the lockup-recovery, hardware-RNG,
  toolchain-config and 3 s-gate changes two clean builds verified 2026-12-26
  (`9410600a…`, full `9410600a293fb42b114d69179cd42362a47118a8dfad154f24733bf32496dd36`, logical words `term also tip divorce`, outer
  `4b5b4c3`, goldfish `6c39671`, kernel `19bb92a`).
  Hardware validated 2026-12-26: camera scanning with `CONFIG_UNIX=y`,
  SeedKeeper, battery/charger, release delivery in `recovery`, clean release
  power-off/wipe, panic direct-reset -> recovery wipe boot, hard-IRQ panic
  and hard-lockup direct resets, hard-lockup -> recovery wipe end-to-end,
  stale-BCB behavior, and `/dev/hwrng` reads.  Clear only the first 2 KiB of
  `misc` once from dev/TWRP if a stale BCB is present (never erase the whole
  partition; the lock byte is at `+0x4010`).
- Real-card UI load/new/save/delete end-to-end on a card with a
  disposable secret (existing card secrets must not be deleted); the
  maintenance validation card was wiped/re-set-up and left with no secrets.
- SeedKeeper host provisioning/GP path validated 2026-12-29 by uninstalling
  all user applets from the shared card (not a separate virgin card) and
  reinstalling the pinned CAP.  Destructive GP failure-injection/rollback
  experiments remain mock-only unless explicitly approved.
- `.gitmodules` still uses the HTTPS fork URL (both remotes are SSH and
  pushed); flipping it to SSH + `git submodule sync` is cosmetic.
- Optional: Unity/e2e dependency hash pinning; screenshot PNG conversion;
  digest-pinned base runner image for exact local reproduction (manifest
  records exact toolchain versions; release runners already use the pinned
  Ubuntu snapshot toolchain via `scripts/setup-toolchain.sh`).
- camd.c still carries kern-nexus's compiled-out 3.4 transport branches
  (`CAMD_V4L2=1` always on 7.3); removing them is cosmetic and was not
  worth the regression risk.
