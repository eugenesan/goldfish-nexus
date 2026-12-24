# Phase 1 report — Goldfish on the LG Nexus 5

Date: 2026-12-23.  Scope: Phase 1 / 1a / 1b and the hardware-reviewed Phase 1
fast path.  Phase 2 (native 1080×1920 UI adaptation) is intentionally not
started yet; this report stops at the Phase 1 exit gate and lists remaining
items for review.

## Delivered

### Simulator and shared UI (Phase 1a/1b)
- `components/nfc`, `components/seedkeeper`, `components/goldfish/kern_wally.*`
  ported from kern-nexus with secure channel enabled, real BCM2079x backend
  for Nexus and mock/PC-SC backends for host builds.
- `firmware/src/app/seedkeeper_card.{h,cpp}` replaces the Task 0 stand-in
  `card_backend.h`/`card_backend_sim.cpp`; UI flows cover Identify, PIN-first
  login (any printable 4..16 character PIN on the standard text keyboard),
  card Info, secret list/properties/delete, Load, New (card-generated seed
  with temporary-secret deletion), Save after Back up, fingerprint words.
- §4.9 UI revisions: Home hamburger menu (PowerOff, SeedKeeper;
  AnalyzeDevice/Settings deferred), now also on Wallet after a seed is
  loaded; PowerOff page; short (<400 ms) and long (>=400 ms) power-button
  hooks; New/Load Seed title and rows; Back up SeedKeeper row; Home
  version/Update tap removed; default brightness 50%; Forget seed hint
  updated to "Power off does it too".
- Unified sighash 0x21 (segwit v0 ECDSA): kern `unified_sighash.c`
  transplanted, `crypto_utils.{c,h}` PSA streaming SHA-256 with fallback,
  `psbt_review` gate/sign/verify accepts 0x21 and marks `UNIFIED|ALL`;
  166-vector fixture and 6 PSBT tests added.
- Simulator `SIM_CONTROL` power short/long/saver hooks; `run_shots` extended
  to 217 deterministic frames; e2e suite extended (119 tests, including
  letter PIN entry, SeedKeeper flows, Wallet hamburger, unified signing,
  camera tap zoom/trigger behavior).

### Nexus 5 target (Phase 1)
- `components/goldfish/CMakeLists.txt`: static ARM CMake target using LVGL
  9.2.2 source, libwally amalgamation `f7b0a15` (portable C scrypt; GCC 15
  rejects upstream's ARM NEON scrypt), quirc, mbedTLS 3.6.7 ARM,
  SeedKeeper/NFC BCM2079x, in-process camd and Goldfish app; generated
  `version.h` under the build root.
- Borrowed/kern-adapted platform: `components/nexus5/{bsp_nexus5.c,
  bare_init.c,bare_init.h,reboot_bootloader.c,lv_conf.h,kernel-configs/*,
  include/*}` and `components/camera/*` (all provenance/deviation details
  in `docs/provenance.md`).
- `main_goldfish.cpp`: `--camd` dispatch, PID1 bare init/supervisor, wipe
  arming, BSP display, `ui_build()`, LVGL loop with physical power key
  (short/long thresholds), dev `--selftest` dispatch and `/tmp/kern/ui_cmd`
  FIFO hooks (dev/shell builds only).
- `platform_goldfish.cpp`: camd shm seqlock reader, full-res 4:3 viewfinder
  frame (1080×810 native pixels on mainline square frames; 720×540 on
  non-square) for the app/quirc, 240×180 still and 480×360 band views,
  auto-exposure ported from kern (E/G, p95 target 180; short cap 0x0600,
  scan-seed long cap 0x09c8, VTS 0x09D6 on 3.4), manual AE/AF trigger ('R'
  refocus + AE restart), first-frame timeout starts after camd connect and
  stale shm is detached on relaunch, pthread `platform_parallel`, BSP
  backlight, BCB+IMEM reboot-to-bootloader, BSP PMIC poweroff/wipe.
- Phase 1 display fast path: 240×320 logical XRGB8888 UI scaled uniformly to
  panel width (4.5× -> 1080×1440 centred; no vertical stretch) with cached
  source-index maps (no per-pixel 64-bit divides), custom Synaptics touch
  mapping to the same canvas (responsive interaction), LVGL tick callback
  installed, `LV_USE_OS LV_OS_NONE` + builtin 512 KiB pool for Goldfish's
  `lvgl_wipe_free()`.
- Scripts: `build-kernel.sh`, `build-goldfish.sh`, `build-image.sh`,
  `build-busybox.sh`, `build-fsck.sh`, borrowed `bootimg.py`, adapted
  `image-fingerprint.py`; outputs `artifacts/goldfish-nexus-bare-7.3-dev.img`
  (+ manifest), never `boot`-flashed. Pinned busybox 1.36.1 and e2fsprogs
  1.47.2 archives added to `artifacts/downloads/`.
- `selftest_goldfish.cpp` (dev-only): device `--selftest vectors|cam|sk`
  modes for unified vectors, camera frame/still/band/QR decode, and real
  NFC SeedKeeper identify/login/info/list/temp-generate.

## Verification

### Host
- `bash scripts/run-tests.sh`: **180/180** unit tests across 16 suites
  (SeedKeeper legacy C tests + PlatformIO suite including 166 unified
  vectors and 6 unified PSBT cases).
- `PYTHON=... bash scripts/run-e2e.sh -q`: **119 passed** against the
  out-of-tree simulator (includes new Nexus UI/SeedKeeper/unified tests and
  updated zoom-chip / picture-tap tests).
- `bash scripts/run-sim.sh --shots`: **217** deterministic PPM frames.
- `bash scripts/build-goldfish.sh --kernel 7.3 --dev` and
  `--kernel 3.4 --dev`: both compile to static ARM binaries (3.4 uses
  camd's downstream backend, 7.3 uses CAMD_V4L2).
- `SKIP_KERNEL=1 bash scripts/build-image.sh --dev --kernel 7.3`: repacked
  and published `artifacts/goldfish-nexus-bare-7.3-dev.img` +
  `.manifest`; kernel build from shared `../linux`
  (`qcom-msm8974-7.3.y-wipe`) with `all.banlist` check passed.

### Device (LG Nexus 5, kernel 7.3, dev image via `fastboot boot`)
- Boot log milestones observed over UART: PID 1 setup, proc/sysfs/devtmpfs
  mounts, fb0 bridge, BCB clear, persist mount, firmware servant, UART/ACM
  shells, supervisor fork, `wipe: marker armed`, panel commit, home UI.
- Shell/UART: shell `verify` reports the explicit goldfish-nexus
  unavailable notice; `power short`/`power long` hooks verified; physical
  long press opened PowerOff page and user confirmed the Power-Off flow
  works (wipe reboot); Pwr button remains available after seed load.
- Device screen screenshots grabbed from `/dev/fb0` over ACM; UI verified
  at 240×320 logical aspect (fit-width 4.5×, centered) with touch aligned
  and immediate response after the cached flush-map fix.
- Unified sighash on device: `/init --selftest vectors` → **166 total,
  0 failed** before any real unified signing.
- Camera on device: AE converged (mean ~140–166 on paper/screen), full-res
  1080×1080 QR frames decoded a v17 paper QR (descriptor JSON, 261 bytes,
  3 finders) in selftest; `platform_camera_still`/`band` returned valid
  data; UI scan preview unstretched at 4:3 and decoded the paper QR,
  showing "No seed found / This QR doesn't hold a seed" as expected for the
  descriptor; preview tap triggers AE/AF and zoom chip toggles 2x; startup
  errors and shm relaunch handled.
- Real SeedKeeper over BCM2079x NFC (card PIN 123456, card held on phone):
  `--selftest sk` passed identify (`new=1`, fp `f2c5e5468f239f87`), PIN login,
  info (`secrets=2`, memory `3681/4095`, proto 0.2/applet 0.1, secure
  channel required), list (`t4-25x0` id 0058, `t4-24x0` id 004e, existing
  secrets only read), and generated/exported/deleted a temporary secret.
  UI maintenance flows also passed on the real card: hub Identify (card
  words `dolphin tongue taxi snake` / ID `f2c5e5468f239f87`), Info, and
  Secrets list; card PIN keyboard supports any printable 4..16 characters.

## Issues found during bring-up and fixed
- Missing LVGL tick callback after removing `lv_linux_fbdev`: fade/timers
  frozen and default theme background only → `lv_tick_set_cb()` added.
- LVGL pthread render thread crashed with ARM `ldrexd` alignment fault on
  the 4-byte-aligned builtin heap → `LV_USE_OS LV_OS_NONE` (Goldfish UI is
  single-threaded).
- `platform_camera_stop()` scrubbed a `PROT_READ` shm mapping → removed
  write; mapping detached on camd relaunch.
- Camera error flashed on every missed frame after scan start → timeout now
  measured from last successful frame/camd connect (4 s).
- Preview aspect stretched: square frame copied to 240×180 → return the
  full-resolution 4:3 viewfinder band instead (also preserves QR pixels).
- UI stretched vertically / too large / then too small / slow:
  non-uniform 4.5×6 scale replaced by uniform fit-width 4.5× centered
  (1080×1440), cached maps removed 2M per-pixel 64-bit divisions, custom
  touch mapping added; 3× trial rejected by user as too small.
- SeedKeeper busy page after PIN overlapped previous page during NFC block
  → busy screen loads with no fade and timer 150 ms; subsequent pages clean.
- SeedKeeper PIN was numeric-only → standard text keyboard (any printable
  4..16 chars, default 123 layer), e2e updated with letter PIN test.
- Camera noise in short mode reduced by raising short exposure cap
  0x0400 → 0x0600; manual AE/AF trigger added on preview tap; Scan seed
  picture tap no longer arms shutter (shutter disc remains).
- Default brightness changed 100% → 50%; Forget seed hint shortened to
  "Power off does it too" so it fits; hamburger menu also on Wallet.

## Open items / notes for Phase 2 review
- Phase 2 native 1080×1920 UI adaptation remains (user accepted current 4.5×
  scaled fast path for now; elements still large; faded gray font edges
  show mild fringing on hardware, revisit with native metrics/fonts).
- 6.16 and 3.4 kernel images were not boot-tested on device (only 7.3 dev
  image booted; 3.4 ARM binary compiled).  Release image not built/tested;
  only dev image `fastboot boot` tested.
- SeedKeeper UI Save/Load/New/Delete flows passed in simulator; on-device
  real-card checks covered Identify/Info/List and stack-level temp generate;
  real-card UI load/new/save not yet exercised end-to-end (existing secrets
  deliberately untouched).
- `kern_bare.*` kernel cmdline names and "kern-nexus bare" log prefix remain
  from the borrowed `bare_init.c`; rename later if desired.
- Task 0 open reproducibility items remain (Unity/e2e dependency hashes,
  screenshot PNG conversion, version/tag policy).  `docs/provenance.md`
  records all borrowed files/deviations and pins.
- Phase 2 should not start until this report is reviewed.
