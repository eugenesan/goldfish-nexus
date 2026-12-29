# Design, provenance and deviations

goldfish-nexus is a separate project: the Goldfish stateless signer
(upstream `v0.6.0` (`1f3aa8b`), MIT) ported to the LG Nexus 5 as parallel bare
images, borrowing platform code and knowledge from kern-nexus.  This
file records the architecture and key decisions, the upstream
snapshot/fork scheme, and every deviation from upstream and from the
borrowed kern-nexus code.  Current progress and open items live in
`status.md`; build/device recipes in `build.md`; the camera pipeline
in `camera.md`; historical reports in `archive/`.

## Architecture and key decisions

- **Target/delivery:** one static ARMv7 hard-float binary is PID 1
  (supervisor) on bare Linux 7.3 (`qcom-msm8974-7.3.y-wipe`, declared
  LTS through end of 2028) from
  [`eugenesan/linux-msm8974` branch `qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe)
  (cloned next to this checkout as `../linux` or `KERNEL_TREE`); `env.sh`
  verifies the tree is at that branch tip, matches the commit pinned in
  `components/nexus5/kernel-commit`, and is clean.  Dev images are
  `fastboot boot`ed only (never flash `boot`); release images are
  delivered to `recovery`.  Normal delivery starts the signer only
  from a complete power-off with USB disconnected.
- **Stateless invariants (from upstream Goldfish, kept):** seed/keys
  in RAM only, app writes nothing to flash, no PIN/settings storage
  (brightness/screensaver/session settings are RAM-only), no local
  RNG on the signer (entropy is user rolls/coins/draw, or the
  SeedKeeper card's generator for card-new), native-segwit scope,
  strict PSBT review rules.  No network protocols or interfaces: NFC is the
  only wireless interface, a local `AF_UNIX` socket pair is kept only for
  the camera process, and no Python/MicroPython runs on the target.
- **Bare init:** the binary itself mounts proc/sysfs/devtmpfs (plus
  configfs/debugfs in dev), forks the firmware servant and serial
  shells before any threads exist, then forks the app under the
  PID 1 supervisor.  Nothing mounts device storage — there is no
  `/data` mount/wipe/format/fsck anywhere.  On power-off the
  supervisor kills/reaps all children and wipe-reboots, relying on
  `exit_mm` + `INIT_ON_FREE` to zero freed RAM before reset.  On
  wipe-enabled builds the supervisor starts a fast notification-LED
  blink once app death is confirmed, right before `POWER_OFF`; the
  kernel wipe boot signals completion with a second blink burst from
  `qcom_wipe_poweroff()` and programs the PMIC PON PS_HOLD type to
  shutdown so the device stays off instead of warm-resetting into
  Android (shared-kernel change, `arch/arm/mach-qcom/wipe.c` in the
  kernel branch linked above).
  Security model, accepted residual risks and secure-use rules are in
  `security.md`; modem/radio and TrustZone/QSEECOM posture is in
  `hardware.md` (imported kern investigation, checked against this
  port's 7.3 config/DTS).  The dev kernel is built without `CONFIG_QCOM_RAM_WIPE_ON_POWEROFF`
  (`7.3-dev.config`): dev poweroff/reboot must not detour through the
  wipe boot into `recovery`; release keeps the wipe-on-poweroff
  kernel.  Both configs enable soft/hard-lockup detection with
  panic-on-lockup (buddy hrtimer detector, no hardware watchdog required);
  the optional `CONFIG_QCOM_RAM_WIPE_TEST_TRIGGER` dev hook is off in
  both shipped configs.  Restarts go out warm (`/sys/kernel/reboot/mode=warm`
  before RESTART2) so the PMIC does not hard-reset and drop the IMEM
  restart reason LK uses to enter fastboot/recovery.  Release builds
  compile the serial shell out and ship no busybox;
  dev builds keep the native bare-sh front door (busybox ash via its
  `sh` command), `--selftest` and the `ui_cmd` FIFO hooks.  Dev ACM is
  split into dedicated endpoints (shell / length-prefixed gzip
  transfer / kmsg log mirror) — multiplexing bulk transfers over the
  shell tty wedged grabs reliably.  Session timeout defaults to
  5 min in release, off in dev (long grab/debug sessions must not
  self-power-off mid-transfer).
- **Firmware:** fork submodule (below) carrying the §4.9 UI
  revisions (Home/Wallet hamburger menu, Power-off page, short/long
  power button, SeedKeeper hub/new/load/save, Settings/About with
  folded-in Analyze Device), real SeedKeeper/NFC over BCM2079x
  (secure channel required, PIN-first, any printable 4..16 chars,
  plaintext refused), and unified sighash `0x21` (`UNIFIED|ALL`) for
  segwit-v0 ECDSA only, gated by the 166-vector test table.
- **Display/camera:** the logical 240x426 UI is scaled 4.5x to fill
  the 1080x1920 panel (native metrics/fonts are an open item, see
  `status.md`).  Camera preview is kern-style native: raw 1080x1080
  frames blitted 1:1 into fb0 inside the LVGL flush (overlay rects
  skipped), background decode worker, no pyramid/cadence caps;
  screensaver idle (60 s) closes camera pages, session timeout
  (300 s) wipes and powers off.  Details in `camera.md`.
- **Build:** sim-first (`scripts/build-sim.sh`, `run-tests.sh`,
  `run-e2e.sh`, `run-sim.sh --shots`).  Generated output only under
  `GOLDFISH_NEXUS_TMP/artifacts/{build,deps,tests}` (the target root may be
  the checkout itself, e.g. `GOLDFISH_NEXUS_TMP=.`); SHA-256-pinned
  downloads in the checkout's `artifacts/downloads/`.  Host baseline
  (see `status.md`): 186 Unity unit tests plus SeedKeeper/nexus5 and
  provisioning host-script suites, 164 e2e tests, 228 screenshot frames.

## Upstream snapshot

- Repository: `https://github.com/getAlby/goldfish.git`
- Commit: `1f3aa8b06003d7503ed4dad954fb0b27b82b254c`
  (`v0.6.0`, dated 2026-12-25, "Goldfish v0.6.0 (#546)")
- Tree: `1f3f118b3556a25add7d7e92dbbddd99e9d9c9ce`; `goldfish/firmware/` tree
  `14ce781ce704b6db6b002aec98c7d78100507714`
- License: MIT (Alby Inc.'s `LICENSE` copied to this project's root).
- Current tracking: `goldfish/` is a submodule of our fork
  `eugenesan/goldfish` (branch `master` = upstream `v0.6.0` + our Nexus
  commits), sparse-checked-out to `goldfish/firmware/` only and cloned blobless
  single-branch via `scripts/setup-upstream.sh` (full commit graph,
  blobs backfilled on demand; do not use `--recurse-submodules`, which
  fetches full objects for all refs).  Inside `goldfish/`: `origin` is
  the fork (push), `upstream` is getAlby/goldfish (fetch-only, push
  disabled).  Daily work happens there with normal git (rebase onto
  `upstream/master`, meld/lazygit); the outer repo only bumps the
  gitlink.  Upstream PRs branch off `upstream/master` and cherry-pick
  portable commits from `master`.
- Transfer history: the Nexus firmware changes were moved to the fork
  with `git format-patch --binary 1bcff9d..HEAD -- firmware/` +
  `git am --3way` on fork `master` at `ea64363`, then rebased to upstream v0.6.0.  Fork history was
  rebuilt on 2026-12-24 before the first push: `task0:`/`phase1a:`
  message prefixes dropped, the `goldfish/firmware` path-fix folded
  into the commits that introduced the touched lines (`nexus_stack.py`
  root in the SeedKeeper stack commit, the sim `-I` path in the
  camera/About commit), and the final refinements commit split into
  the commits where the underlying features originated (Home ghost
  button/menu label, smaller About hashes, battery/worker-thread/
  whole-page-About changes).  Pre-rebuild tip preserved on local fork
  branch `backup/pre-rebuild-2026-12-24`.  Fork `master` and the
  outer repo were pushed on 2026-12-24 (SSH remotes in both).
  `.gitmodules` still carries the HTTPS fork URL (the repo is public,
  so clones work either way); flip it to
  `git@github.com:eugenesan/goldfish.git` + `git submodule sync
  goldfish` when convenient.
- Outer history was rewritten on 2026-12-24 (before the first push): the first
  commit is now the submodule creation, followed by the glue commits with
  `firmware/` filtered out (the subtree import `1bcff9d` no longer exists
  on master).  Pre-rewrite history is preserved on local branch
  `backup/pre-submodule-rewrite-2026-12-24`.
- Historical scheme (retired): `goldfish/firmware/` was tracked via `git subtree`
  (import merge `1bcff9d`, split base `b8210f0`) with a bare mirror at
  `artifacts/downloads/goldfish.git` (~437 MiB, all refs incl. pull refs;
  master-only attribution ~289 MiB, mostly marketing/case binaries
  outside `goldfish/firmware/`).  The switch is forward-only: outer history keeps
  the subtree-era commits unchanged; the bare mirror and sync scripts
  were deleted after migration.
- Non-build callers can set `GOLDFISH_NEXUS_ENV_NO_MKDIR=1` before sourcing
  `scripts/env.sh` to define paths/versions without creating the three
  target roots; build wrappers keep the default mkdir behavior.
- Upstream `docs/screens/` PNGs are part of the imported tree; project-generated
  screenshots are emitted as PPM under the target root's `artifacts/build/`.

## Deviations from upstream: build/sim integration

All deviations are small and marked with `goldfish-nexus` comments:

| File | Change | Reason |
|---|---|---|
| `goldfish/firmware/platformio.ini` | `lib_deps` uses `symlink://lib/wally` and `symlink://${sysenv.GOLDFISH_NEXUS_LVGL_DIR}` instead of GitHub URLs/git fetch | Self-contained hash-pinned dependency cache via `scripts/build-deps.sh`; requires `scripts/env.sh` environment (wrappers provide it). |
| `goldfish/firmware/lib/wally/build.py` | Reads `GOLDFISH_NEXUS_LIBWALLY_DIR`, falling back to upstream `.pio/libdeps` path | Builds libwally from the extracted pinned archive. |
| `goldfish/firmware/version.py` | Writes `version.h` to `GOLDFISH_NEXUS_VERSION_HEADER` and appends its directory to `CPPPATH` when set; upstream path fallback | Keeps generated headers out of the source checkout. |
| `goldfish/firmware/src/sim/main.cpp` | Added `platform_power_off()` (prints `[sim] power off`, exits); `run_shots()` sets `fake_clock = true` | Sim power-off hook; deterministic scripted screenshots (228 frames, bit-identical across runs). |
| `goldfish/firmware/src/app/ui.h` | Declared `platform_power_off()` hook | Shared declaration; implemented by sim and target (`ui_wipe_and_power_off()` calls it). |
| `goldfish/firmware/src/app/card_backend.h`, `src/sim/card_backend_sim.cpp` | Early mock card backend (since removed) | Superseded by the real SeedKeeper C stack (`seedkeeper_card.*`) with its own simulator virtual-card backend; see deviations below. |
| `goldfish/firmware/e2e/device.py`, `goldfish/firmware/e2e/conftest.py` | `GOLDFISH_NEXUS_SIM_BINARY` override, skip upstream `pio run` when set | Runs upstream e2e against the project out-of-tree sim build. |

New project files: `scripts/` (see `scripts/README.md`),
`scripts/setup-pio.requirements` (moved from `requirements/platformio.txt`,
copied verbatim from upstream `.github/requirements/platformio.txt`), `artifacts/README.md`, `README.md`,
`AGENTS.md`, this file.

## Third-party dependency pins

| Dependency | Version / commit | Archive SHA-256 | Source |
|---|---|---|---|
| LVGL | 9.2.2, commit `7f07a129e8d77f4984fff8e623fd5be18ff42e74` | `8a5e30223fd5b08cdeccb060f45b37a29868d6b1fdfc5bdbdf0dd89aaefb5a0e` | Upstream `goldfish/firmware/toolchain.sha256` entry and `platformio.ini` URL |
| libwally-core | 1.6.1, commit `f7b0a15b8d6fc79a5c4ed0123955dd482934483e` | `e748f7ba76b7e9b297223272e43d1ae93245e70df95f05ee12a2167db905b04e` | Upstream `platformio.ini` git pin, fetched as archive |
| secp256k1-zkp | `8e1f96c20e16bf960be6caec7f3c94acb360cdf2` (libwally submodule) | `4a59dd9f1a05e16ce89d7925fee18dbe86112606c34acd4cfcce9b615f0d08a3` | BlockstreamResearch/secp256k1-zkp (libwally `.gitmodules` + gitlink) |
| quirc | vendored upstream `f2e4271ae43a15d9263704e07bc86cba5697d74d` | n/a (in `goldfish/firmware/lib/quirc`, ISC) | Upstream vendored |
| SHA-1 (vendored) | Steve Reid public-domain `sha1.c`/`sha1.h` (clibs/sha1, retrieved 2026-12-26) | n/a (source in `components/crypto/sha1.{c,h}`) | HMAC-SHA1 for SeedKeeper secure channel only |
| busybox | 1.38.0 | `34f9ea6ff8636f2c9241153b9114eefa9e65674a45318ae1ef95bb5f31c53bb2` | Goldfish-nexus independent pin; static ARM `/bin/sh` in dev initramfs only (release ships no busybox; e2fsprogs pin dropped as unused) |
| Unity (test only) | PlatformIO registry `throwtheswitch/Unity@^2.6.1` | not pinned in archive cache | Fetched by PlatformIO during first `pio test`; gap noted in `docs/archive/task0-report.md` |

mbedTLS 3.6.7 / PSA was removed on 2026-12-26 (3.6 LTS ends 2027-03-28).
The shared `components/crypto` facade now provides software SHA-256, RFC 2104
HMAC-SHA1 over the vendored public-domain SHA-1, and raw AES-128-CBC over
libwally's `wally_aes` block primitive (no padding, IV updated in place).


## Borrowings from kern-nexus (copied 2026-12-23)

Source: `/home/user/Develop/src/kern-nexus` worktree at commit
`0da2c36` (`kern: battery icon bolt on VBUS and 2s refresh`, 2026-12-23),
history since squashed.  The earlier local provenance note mentioned
`5a0f6cc`; that object is not present in the current kern-nexus history
(squashed), so `0da2c36` is the recorded source state for the copies below.
All copied files keep their kern-nexus comments/names where unchanged;
goldfish-nexus deviations are listed here.

| Borrowed files | Change from kern-nexus | Reason |
|---|---|---|
| `components/nfc/{CMakeLists.txt,Kconfig,nfc_bcm2079x.c,nfc_nci.c,nfc_nci_internal.h,nfc_pcsc.c,README.md}` | Copied verbatim | Nexus 5 BCM2079x transport, NCI/ISO-DEP protocol, PC/SC host backend |
| `components/nfc/{nfc.c,nfc.h,nfc_backend.h}` | `nfc.h`/`nfc_backend.h` wrapped in `extern "C"`; `nfc.c` adds `KERN_NFC_BACKEND_MOCK` default backend with optional PC/SC when `GOLDFISH_NFC_PCSC=1`; `nfc_backend.h` declares `kern_nfc_mock_ops` | Simulator virtual card default; PC/SC live host test via env; C++ UI links C ABI |
| `components/nfc/{nfc_mock.c,nfc_mock.h,esp_log.h}` | New/borrowed simulator-only mock card backend and logging stub (not in kern-nexus); two cards (distinct authentikey), two preloaded BIP39 masterseeds (`Sim seed 12`, zero-entropy 12 words; `Sim seed 24`, mixed 24-word test seed), v0.2-style setup/change-PIN/unblock-burn state (`setup_done`, PIN/PUK counters, `63Cx`/`9C0C`/`FF00`, setup-again) plus leaf helpers for blank/tries/status; fault injection (delay, post-login/next-APDU drop + swap, 0x81 replay, per-card PIN/save/delete counters); `SIM_CONTROL` commands `mock_blank`/`mock_tries`/`mock_status` | Deterministic headless SeedKeeper UI/sim tests (PIN default `123456`), setup/Change PIN/factory-reset flows and G1/G2/G3 worker regressions |
| `components/seedkeeper/{seedkeeper.c,seedkeeper.h,seedkeeper_transport.h,CMakeLists.txt,README.md,test/test_seedkeeper*.c}` | `seedkeeper.c` copied verbatim plus secure-channel auth fixes (`0xAD` live check, cancel/scrub), v0.2 maintenance commands (`0x2A` SETUP with exact Krux/pysatochip layout and three random discarded 16-byte values, `0x44` CHANGE_PIN preserving secrets, `0x46` UNBLOCK_PIN used only as the reset-burn primitive), `puk_tries_left` GET_STATUS byte 5, downgrade refusal for `0x2A/0x44/0x46`, extended status-word table, host weak random test seam (fail-closed `SEEDKEEPER_ERR_RANDOM` before any APDU); headers wrapped in `extern "C"`; test `Makefile` variables renamed `KERN_NEXUS_*` → `GOLDFISH_NEXUS_*`; secure channel built on by default (`SEEDKEEPER_SECURE_CHANNEL=1`) for sim/device, legacy make tests keep `=0` (live check stubbed) | C ABI for Goldfish C++ UI; per-project target roots; secure maintenance flows, discarded random PUK, no PIN recovery and card-only tries |
| `components/seedkeeper/seedkeeper_ecdh.{c,h}`, `seedkeeper_random.h` | Renamed from `components/goldfish/kern_wally.*`: raw secp256k1 ECDH x-coordinate helper for the SeedKeeper applet secure channel (libwally's `wally_ecdh()` hashes the point, the applet needs raw x).  Session/blinding randomness now reads `/dev/hwrng` (target only, fail-closed) or `/dev/urandom` on host/sim, never seed entropy.  Upstream Goldfish has no SeedKeeper stack and no ESP allocator wrapper to carry over | Semantic naming; hardware RNG for session crypto; no RNG added for seeds |
| `components/camera/*` | Copied from kern-nexus except: `fw/cpp_firmware_v1_2_0.fw` dropped; `camd.c` quiesce grace window shortened 15 s -> 1 s; 3.4 transport branches kept only where shared source still has them | Linux 7.3 uses the mainline V4L2/CAMSS RAW backend only (no CPP firmware); idle quiesce must stop streaming promptly for power/heat |
| `components/nexus5/kernel-configs/*` | Only `7.3.config` and `all.banlist` kept; `3.4.config`, `3.4-dev.config`, `6.16.config` removed | goldfish-nexus targets Linux 7.3 only |
| `components/nexus5/reboot_bootloader.c` | Copied verbatim | Dev helper binary in initramfs |
| `components/nexus5/bsp_nexus5.c` | Display creation/flush adapted: 240x426 logical XRGB8888 buffer scaled uniformly 4.5x to panel width via cached source-index maps (no per-pixel 64-bit division), custom Synaptics pointer mapping back onto that canvas, `LV_USE_LINUX_FBDEV 0`, `lv_tick_set_cb(monotonic ms)` added, R/B swap only on 3.4 MDP path; minimal compatibility headers gained `extern "C"` | Goldfish fast path uses its own logical UI buffer; uniform fit-width avoids 4:3→9:16 vertical stretch; cached maps keep touch response immediate; LVGL fbdev driver removal required explicit tick source; Goldfish C++ |
| `components/nexus5/bare_init.{c,h}` | shell `verify` calls adapted `device_verify_measure()` (no Kern files fields); header wrapped `extern "C"`; kern ancestry removed: no `/data` persist mount/wipe/format/fsck functions (stateless signer; shell `wipeflash` command removed too), BCB snapshot/wipe handling dropped; release ignores BCB (no BCB boot-hygiene clears or flash writes), dev-shell BCB set/clear helpers compiled only under `GOLDFISH_BARE_SHELL`; cmdline knobs renamed `kern_bare.*` -> `goldfish_bare.*`, log prefix `kern-nexus bare` -> `goldfish-nexus bare`, macros `KERN_BARE_*` -> `GOLDFISH_BARE_*`, runtime dir `/tmp/kern` -> `/tmp/goldfish` | Goldfish keeps no persistent state, so device-storage handling is dead weight and audit surface; keeps borrowed PID1/supervisor/serial shell/firmware servant |
| `components/nexus5/lv_conf.h` | Adapted from Goldfish `goldfish/firmware/include/lv_conf.h` + kern-nexus nexus5 conf: `LV_COLOR_DEPTH 32`, `LV_USE_OS LV_OS_NONE`, built-in TLSF pool 512 KiB (`lv_tlsf_block_size` used by Goldfish's `lvgl_wipe_free`), `LV_USE_EVDEV 1`, `LV_USE_QRCODE 1`, `LV_USE_CANVAS 1`, dark default theme, Montserrat 14 default, `LV_DEF_REFR_PERIOD 15`, fbdev driver 0 | Single-threaded UI loop avoids LVGL pthread render thread on 4-byte-aligned builtin heap (ARM `ldrexd` alignment fault); Goldfish's free-list scrubbing needs the builtin allocator; upstream minimal Goldfish feature set |
| `components/nexus5/include/{esp_err.h,esp_lvgl_port.h,bsp/esp-bsp.h,bsp/pmic.h,bsp/display_security.h}` | New minimal compatibility headers adapted from kern simulator stubs; `extern "C"` guards | Borrowed BSP compiles without ESP-IDF/FreeRTOS |
| `scripts/bootimg.py` | Copied from kern-nexus with provenance banner; header defaults unchanged | Same hammerhead boot image layout |
| `scripts/{build-kernel.sh,build-busybox.sh,build-image.sh}` | Adapted: `GOLDFISH_NEXUS_*` env/roots/output names, `scripts/build-goldfish.sh`, CMake target `components/goldfish`, publish `artifacts/goldfish-nexus-{dev,release}.img` (no kernel-version suffix in names; the 7.3 branch/clean-tree check on `../linux` in `env.sh` is kept), `goldfish_bare.*` cmdline extras, busybox pin in `env.sh` (e2fsprogs/`build-fsck.sh` dropped as unused); Linux 7.3-only selection (`--kernel` options and 3.4/6.16 branches removed), no CPP firmware in initramfs, `requirements/platformio.txt` moved to `scripts/setup-pio.requirements` | Independent project artifacts; never touches kern images; goldfish-nexus targets Linux 7.3 only |
| `scripts/image-fingerprint.py` | Rewritten from kern helper to read BIP39 words from `goldfish/firmware/src/app/bip39_english.cpp` | No `kern/components/libwally` wordlist path in goldfish-nexus |

New files in `components/goldfish/`:
- `main_goldfish.cpp`: in-process `--camd` dispatch, PID1
  `bare_init_setup()`/`bare_supervisor_start()`, `wipe_arm()`, BSP display
  start, Goldfish `ui_build()`, LVGL timer loop with physical power-key
  polling (short <400 ms -> `ui_power_button_short()`, long >=400 ms ->
  `ui_power_button_long()`), dev-only `--selftest` dispatch and
  `/tmp/goldfish/ui_cmd` FIFO test hooks (compiled only with `GOLDFISH_BARE_SHELL`).
- `platform_goldfish.cpp`: camera adapter over camd shm seqlock
  (`/tmp/goldfish/frame`) with in-process `kern_camera_launch()`, full-resolution
  4:3 viewfinder frame at native pixels (1080×810 square -> 90° CW via a
  cache-tiled fast path; non-square 720×540 -> 180°; 2x centre zoom) for the
  app/quirc (preview unstretched, dense QR decode), duplicate frame_seq
  skipping, 4:3 240×180 still and target 4x 960×720 band views (CAM_ZOOM=4; board/sim keep 480×360), auto-exposure
  ported from kern `app_video_camera.c` (E/G commands, p95 target 180;
  short-mode exposure cap 0x0600, scan-seed `platform_camera_long_exposure`
  raises cap to 0x09c8, VTS 0x09D6 on 3.4), manual AE/AF trigger ('R'
  refocus + AE restart), first-frame timeout measured from camd socket
  connection (4 s) and stale shm detach on relaunch, pthread
  `platform_parallel`, BSP backlight, IMEM reboot-to-bootloader,
  BSP PMIC power-off/wipe path.
- `device_verify.{c,h}` (new): adapted from kern-nexus
  `components/nexus5/device_verify.{c,h}` without file-state hashing;
  bootloader-chain (`sbl1`/`sbl1b`/`rpm`/`rpmb`/`tz`/`tzb`/`sdi`/
  `aboot`/`abootb`/`laf`), full primary+backup GPT, boot/recovery
  logical hashes, lock flag, uname (only kernel line; boot-reason/BCB
  fields dropped) and global `goldfish-device-fingerprint-v2`
  fingerprint; extern C, log prefix `goldfish-nexus verify`.
- `scripts/dev/*` (new): adapted from kern-nexus device helpers for
  goldfish fastboot/recovery deploy and serial screen/transfer diagnostics
  (`screen-grab.py`, `uart_exec.py`, `uart_capture.py`, `serial-cmd.py`,
  `reboot-fastboot.sh`, `deploy.sh`, `ymodem-transfer.py`).
- `selftest_goldfish.cpp`: dev-only `--selftest sha|vectors|cam|sk` modes
  (SHA-256/HMAC-SHA1/AES-CBC KATs, 166 unified vectors, camera
  preview/still/band/QR decode, real NFC SeedKeeper identify/login/info/
  list/temp generate); `main_goldfish.cpp` runs a SHA-256("abc") startup
  self-test and refuses to start on mismatch.
- `components/goldfish/CMakeLists.txt`: ARM static CMake build (LVGL 9.2.2
  source, libwally amalgamation `f7b0a15`, shared `components/crypto`
  facade, quirc, SeedKeeper/NFC BCM2079x, camera/camd, Goldfish app,
  generated `version.h`).

Goldfish-unified-sighash transplant: `goldfish/firmware/src/app/unified_sighash.{c,h}`
is kern-nexus `kern/main/core/unified_sighash.c` (unchanged algorithm for
segwit v0 ECDSA 0x21), the shared `components/crypto/crypto_utils.{c,h}`
facade provides software SHA-256 (plus HMAC-SHA1/AES-CBC for SeedKeeper and
device verification), and `goldfish/firmware/test/fixtures/unified_sighash_vectors.h`
is kern's 166-vector table ported to a C fixture.  `psbt_review.{cpp,h}`
gates/accepts 0x21, shows `UNIFIED|ALL`, signs via the custom path and
re-verifies unified digests.

## Deviations from upstream Goldfish: signer UI, SeedKeeper, camera

| File | Change | Reason |
|---|---|---|
| `goldfish/firmware/src/app/ui.cpp`, `ui.h` | Home (and Wallet) top-right hamburger menu (Power off, SeedKeeper, Settings, About); Power-off page + short/long power-button hooks; New/Load Seed renamed with SeedKeeper new/load; SeedKeeper hub gains scrollable maintenance rows Set up card / Change PIN / Factory reset: setup PIN+confirm+no-recovery warning, Change PIN current+new+confirm (wrong-current hint; errors point to SeedKeeper hub > Card info), two-confirm factory reset with GET_STATUS probe and prompted wrong-PIN/wrong-PUK burn loop showing tries, cancel/reset-stopped remaining-tries text, result "Set up card now" action, PUK tries in Card info; PIN screen dynamic per-step title/hint and scrubbed multi-step input buffers; Wallet options -> Addresses (address text and QR fit one 240x320 screen; tapping the QR opens a full-screen QR like the signed-PSBT view, tap anywhere closes; title drop-down lists address slots 0-19 like the mnemonic editor, three-dot menu selects Receive/Change, no Prev/Next/tabs/caption; active multisig or single-key on Network setting; TESTNET caption; held-multisig fallback caption "Single-key address: multisig not in use"; failed derivation shows "Couldn't derive this address" with no QR/full-screen target; per-chain position until reopened); Back up SeedKeeper save row; SeedKeeper hub/identify/info/list/properties/delete/PIN/label screens and flows; review `UNIFIED|ALL` chip; unified review warning text "This transaction uses Unified SIGHASH (0x21) and is valid only on XBT (Bitcoin on Blake2b). Sign only if that is your intention." and Confirm keeps the generic footer; `ui_sk_*` scripted hooks; card PIN uses standard text keyboard (4..16 printable characters, not numeric-only) with Show characters eye toggle (hidden on entry); busy screen after PIN loads without fade (avoids overlap while NFC blocks); preview tap triggers AE/AF while zoom chip toggles 2x; battery indication at top-left of Home/Wallet (kern battery.c port via platform_battery_state hooks) and battery line on About; power-off page shows light device fingerprint (worker-measured), About referral, second wipe-reboot note and charger-connected warning (kern ui/power.c port); SeedKeeper busy page gains topbar back + bottom Cancel (PIN/label pages explicit Cancel on target); Analyze Device folded to the end of the About page as a scroll section (separate screen removed; boot-reason/BCB/boot-hint fields and their device_verify readers dropped; uname is the only kernel line); default brightness 50%; Forget seed hint "Power off does it too"; hides home version/Update tap; target Settings (brightness slider, screensaver, session timeout choices), About (version, Linux 7.3 LTS note, Analyze Device) and Analyze Device screens (pthread worker on target, BSP device fingerprint/partition/BCB/boot/uname readout); RAM-only session timeout default 300 s auto wipe/power-off, screensaver default 60 s; shared `ui_wipe_and_power_off()`; Turn-screen hidden on target; preview area-average downscale; target camera scan cadence ~10 fps and preview repaint 150 ms; `scanstats`/`preview` dev hooks | Required §4.9/§4.6 UI revisions, parked Settings/About/Analyze/session-timeout work, camera noise/power fixes and device review fixes |
| `goldfish/firmware/src/app/ui.cpp` (word editor) | Enter words' title opens a scrollable word-slot dropdown that keeps the selected 12/24 slots: per-row `-` removes a word, shifts the following words up and leaves an empty slot at the end; per-row `+` inserts an empty word before its row while the last slot is empty (shifting down and discarding the trailing empty slot; greyed/disabled when the last word is filled); tap-to-edit, recomputed last-word checksum filtering and an Accept confirmation screen with the seed fingerprint; Word list is also in the three-dot menu so the list/confirmation reopens in landscape; discard confirmation checks all 24 retained slots; page-reading reset sets `word_len` to the detected count; keeps the horizontal scrollable suggestion chip strip (`WORD_SUGG=32`) just above the keyboard on simulator and target, and drops the checksum hint text. | Nexus device review requests: easier word correction and explicit confirmation before loading; keeps secret labels in wiped static buffers |
| `goldfish/firmware/src/app/ui.cpp` (backup disk) | Back up gains Disk for MicroSeed layouts: Layout Standard/Compact, Rows 1/2, Pad 0 Yes/No and Spread Yes/No in the three-dot menu (60 chars per row), Standard (`NN word` or unpadded, spaces counted; one full-width `mono_22` line per word) and Compact (first 4 letters; same unified single-column display as Standard, gray numbers, a visible space after the number and fixed-width 4-character padded cells for the n/60 count), tap-to-mark green written bubbles (RAM bitmask; one custom-drawn label per cell to stay inside LVGL's heap), Spread Yes balancing words evenly across minimum sides and rows vs Spread No packing rows to capacity, automatic Pad 0 off retry when Standard needs a third side, sides past 2 drawn in red as a warning (red header/words), per-row headers with `Side x/y · Row a/b` left and `n/60` right, all sides in one scrollable list with Done at the bottom, offline warning, static row/cell/number/label buffers wiped with the seed; Disk placed above SeedKeeper in Back up; menu rows fit the 320-row sim. | Nexus device review request: MicroSeed disk layout guide; worst valid 24-word seed is 287 chars (Pad 0 on) / 278 (off), needing 3 sides; keeps secret labels in wiped static buffers; whole-BIP-39 max word length (8) verified in host test |
| `goldfish/firmware/src/{app/ui.cpp,app/qrscan.*,sim/main.cpp,test/test_qrscan}` | Rebased fork onto upstream v0.6.0: adopted scanner QR outline / unread feedback (target worker snapshots outline under mutex and serves `qrscan_outline`), Seed ready `Test backup` / `Use now` both-ask flow, and upstream qrscan tests; resolved `test_singlesig` conflict keeping port button label `New / Load seed` with upstream Test backup semantics | Upstream sync; preserves Nexus worker decoding and new scanner feedback |
| `goldfish/firmware/src/app/seedkeeper_card.{h,cpp}` (new) | Real `nfc`/`seedkeeper` C-stack card session/ops (identify, PIN-first login/relogin with secure channel required, info/list/export/delete, card-generated new seed with temp deletion, BIP39 load/save with stored passphrase support, fingerprint words); card maintenance: blank-card identify skips `0xAD` (returns `9C04` until setup) but keeps fresh `0x81` + Check-card confirmation, setup new card with random PUK fail-closed, Change PIN on accepted identity (one try burned on wrong old, no retry, new PIN cached), v0.2 factory-reset state machine with GET_STATUS probe/resume, stage re-derivation, correct PIN/PUK abort and `FF00` confirmation via `setup_done=0`; no blind resend on link loss | Replaces the early mock `card_backend` (removed); SeedKeeper setup/Change PIN/Factory reset with stateless RAM-only PIN handling |
| `goldfish/firmware/src/app/{seedkeeper_card.cpp,psbt_review.*,ui.cpp,sim/main.cpp}` | `card_backend.h`/`sim/card_backend_sim.cpp` removed | Superseded by real C stack + simulator mock backend |
| `goldfish/firmware/src/app/unified_sighash.*` (new) + `components/crypto/` | Kern unified sighash transplant; shared crypto facade moved out of the firmware tree (software SHA-256, HMAC-SHA1 via public-domain SHA-1, AES-CBC via libwally `wally_aes`) | §4.7 unified sighash; shared by firmware, SeedKeeper/NFC and Nexus code without mbedTLS/TF-PSA-Crypto |
| `goldfish/firmware/src/app/qrscan.{cpp,h}` | Native-frame decode only (an intermediate resolution pyramid + cadence caps were tried for CPU and reverted: they hurt preview rate/lag).  Target-only native-preview hooks (`platform_camera_preview_*`) | Kern-style native preview + background decode keeps the preview at the camd publish rate independent of quirc; dense QR keeps every sensor pixel |
| `goldfish/firmware/src/app/ui.cpp` (target scan path) | Background decode worker thread (latest-frame queue + 4-deep payload ring, synchronous fallback), native-preview presentation with LVGL overlay rects, screensaver-idle closes camera pages (short power press too) | Preview/touch stay responsive while a dense code identifies; camera power is bounded by the saver timer instead of the session timeout |
| `goldfish/firmware/src/app/theme.h`, `theme.cpp`, `components/nexus5/bsp_nexus5.c` | Target logical height 426 (full 1080x1920, 4.5x fit-width, no bars); line-buffered 4.5x flush reuses horizontal expansion across repeated source rows; native camera preview blit inside the flush (overlay rects skipped so LVGL corners/chip stay solid); screensaver cadence 60 ms on target; topbar moves a centred title left of a long right pill so `UNIFIED|ALL` doesn't clip `Review` | Native-height UI fast path, kern-style 1:1 camera preview without logical downscale blocks, lower idle CPU/power, and long-pill title readability |
| `goldfish/firmware/platformio.ini` | Sim build adds `-I../../components/nexus5` (path for the `goldfish/firmware` layout), `-DGOLDFISH_NEXUS_WORKERS=1`, `-pthread` | Host weak Analyze Device fallback includes shared header; exercises pthread worker UI paths (power-off/SeedKeeper/Analyze) in the simulator |
| `goldfish/firmware/src/sim/main.cpp`, `firmware/e2e/test_seedkeeper_security.py` | `SIM_CONTROL` mock fault commands (`mock_delay`, `mock_drop_after_login`, `mock_drop_next`, `mock_swap`, `mock_replay`, `mock_stats`, `mock_reset`); worker-safe scripted shot waits; e2e replay/swap/cancel regressions | G10 target/sim worker regression harness (findings G1/G2/G3) |
| `components/nexus5/test/`, `scripts/run-tests.sh` | Host GPT fail-closed tests (`device_verify_set_disk_path` test hook, synthetic GPT image) + SHA-256 backend tests; run by `run-tests.sh` | G4/G9/G15 host coverage |
| `.github/workflows/ci.yml` | GitHub Actions CI: host unit/e2e/screenshot determinism; single release-image clean build with ccache enabled, pinned Ubuntu snapshot toolchain via `scripts/setup-toolchain.sh` driven by `scripts/setup-toolchain.conf` (with `--update` pin refresh), version-tag validation, pinned kernel commit, manifest/image hash cross-check, pinned actions, attestation/upload and tag release marked Pre-release; validation is comparing local clean-build hash/logical words with the CI artifact/manifest; clones goldfish fork sparse and `eugenesan/linux-msm8974` branch `qcom-msm8974-7.3.y-wipe` | Audit G14 supply signing/reproducibility via CI; requires pushed outer/goldfish/kernel commits |
| `components/nexus5/bare_init.c` (Vol+ gate) | Default 3 s window (3000 ms; `goldfish_bare.gate_ms` override) counted from PID 1 entry after devtmpfs/cmdline setup, before fb0 wait/app start (measured ~3.5 s after kernel start and ~0.9 s after the lm3630 backlight intensity-change cue; Home ~1.5 s after Vol+ accepted).  Ends on first held/pressed Vol+ or deadline; timeout requests kernel `POWER_OFF`, so release warm-reboots into the recovery wipe image (wipe, sampled verification, LED blink, powerdown), never the boot partition.  Dev autostart skips gate; no-key-device fails open | Short accidental-activation window with a stable boot anchor; boot-loop mitigation when signer is installed to both boot and recovery and Vol+ is not held (e.g. accidental child power-on) |
| `goldfish/firmware/src/app/ui.cpp` (About) | Shows Device fingerprint, Recovery (logical), and Boot (logical); wording "Device fingerprint (also shown on Power off page) represent the aggregate state of the device. Please see documentation for details." | Boot-partition verification for installs to boot; matches safe-use docs |
| `components/nexus5/device_verify.c`, `../linux wipe.c` | `device_verify.c` uses the shared `components/crypto` SHA-256 facade and uses a test disk path for host GPT tests; kernel wipe performs no `misc`/BCB access (release ignores BCB), gates the completion blink on sampled post-wipe verification (retry once, no blink on failure), and the panic notifier directly writes the IMEM recovery reason and drops QCOM PS_HOLD (0xfc4ab000) after pre-mapping at init, with PMIC PON type WARM_RESET programmed when userspace arms the marker; optional dev-only crash/lockup test trigger (`/sys/kernel/wipe/test`) behind `CONFIG_QCOM_RAM_WIPE_TEST_TRIGGER` | G15/G16 and F4 crash->wipe fixes; hard-IRQ/hard-lockup validation |
| `goldfish/firmware/src/app/psbt_review.{cpp,h}` | Accept 0x21, custom sign/verify branch, `UNIFIED|ALL` review marker | §4.7 |
| `goldfish/firmware/src/sim/main.cpp` | `power short`/`power long`/`saver` `SIM_CONTROL` commands; `run_shots` extended to 228 deterministic frames (menu/PowerOff/SeedKeeper/unified; worker results awaited deterministically, `SIM_CONTROL` mock-card fault commands) | Sim-first verification |
| `goldfish/firmware/nexus_stack.py`, `platformio.ini`, `lib/wally/config/config.h` | Compile shared `components/crypto` sources (sim/test and RP2350 board env) plus `unified_sighash.c`; host libwally config `HAVE_EXPLICIT_BZERO=1` | Unified sighash and shared crypto build; wipe-strength bzero |
| `goldfish/firmware/test/test_unified_sighash/`, `test/fixtures/unified_sighash_vectors.h`, `test/test_psbt/test_main.cpp` | 166-vector host test + 6 unified PSBT gate/sign/verify cases | §4.7 gate |
| `goldfish/firmware/e2e/test_nexus_features.py`, `test_seedkeeper_maintenance.py` | New e2e for SeedKeeper flows, letter PIN acceptance, PIN show-characters eye toggle and unified sign/warning/topbar layout; legacy e2e updated (`"New / Load seed"`, hamburger/power-off/power button, extra Wallet options scroll for Addresses) and address-browser coverage in `test_singlesig.py`/`test_multisig.py`; maintenance e2e covers blank-card setup, Change PIN preserving secrets, wrong-current try burn, two-confirm reset, cancel/resume, correct-PIN abort, PIN burn/PUK FF00/setup again, setup refusal on set-up/blank cards | §4.9 + SeedKeeper maintenance e2e coverage |
| `scripts/seedkeeper-provision.py`, `seedkeeper-provision-downloads.py`, `seedkeeper-provision-requirements.sh`, `test_seedkeeper_provision.py`, `docs/seedkeeper-provisioning.md` | Host-only provisioning tooling (never linked/shipped to target): pinned CAP SHA-256 `28dbae3c…` fail-closed (loud `--allow-unverified-cap`), optional generated-XML `--build-cap` from cached Seedkeeper-Applet source/tools (no media XML execution), pygp GP install with fail-closed auth, virgin-card SELECT check, explicit `--force-reinstall` wipe warning, `delete_package` rollback, pysatochip `INS 0x2A` setup with public PIN `123456`/tries 5+1/random discarded PUK and red secure-before-secrets warning; requirements script check/install trees for Ubuntu 26.04 (`gp`/`pygp`/`cap`); pinned artifact downloader/cache under `artifacts/downloads/seedkeeper/` with exact URL+SHA-256, explicit download -> verify -> local pip `--no-index` install (no PIP URLs, no APT cache, no side-by-side scratch-tree reliance), Oracle `jc304_kit` fetched from pinned `oracle_javacard_sdks` archive only for optional `--build-cap` (not vendored due Oracle redistribution terms; normal flow uses pinned prebuilt CAP); doc covers workflow, cache groups, why `jc304_kit` is fetched, reader advice, interrupted-install recovery, reset+re-setup vs Change PIN, optional polkit rule trade-off, official pysatochip CLI and test-harness caveats; fake-module/downloader/offline-pip unit tests | Repeatable host provisioning with secure handover; host-side only, no target Python |

Remaining open items (native UI metrics/fonts, release delivery test,
real-card flow with a disposable secret, Unity/e2e dependency pinning,
screenshot PNG conversion, version/tag policy) are tracked in
`docs/status.md`; early-gap analysis lives in `docs/archive/`.
