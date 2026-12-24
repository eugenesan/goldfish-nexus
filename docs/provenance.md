# Provenance and local deviations

## Upstream snapshot

- Repository: `https://github.com/getAlby/goldfish.git`
- Commit: `ea643632a09493659b1713cb76df09d30a116b63`
  (`dove-v0.4.0-39-gea64363`, dated 2026-12-23, "Signer: only a slide signs,
  Back asks before dropping rolls, multisig shows the first address on top
  (#527)")
- Tree: `a36085a2db28f81f47a4ab9b41b04a9679a1b7b6`; `firmware/` tree
  `b7deda41ea5ba754e03d2c6e5ca5340d409c2088`
- License: MIT (Alby Inc.'s `LICENSE` copied to this project's root).
- Full upstream reference: bare mirror at
  `artifacts/downloads/goldfish.git` (persistent checkout cache, ignored by
  git; complete upstream tree, branches and tags).  There is no working
  upstream clone in the project tree; `scripts/goldfish-worktree.sh [ref]`
  spawns a temporary worktree from the bare mirror under `/tmp` on demand
  and `--remove DIR` removes it.
- `firmware/` history: imported with the standard subtree workflow from the
  bare mirror's `master` (= `ea64363`):
  ```
  git subtree split --prefix=firmware master   # -> b8210f0 (upstream firmware history)
  git subtree add --prefix=firmware <bare> firmware-split
  ```
  Merge commit `1bcff9d` puts upstream `firmware/` history under our
  `firmware/` path; local Task 0 deviations and project files are normal
  commits on top (`ba218e7`, `07ee090`).  The local repo's pack is ~14 MiB
  (only firmware history); website/marketing history stays in the bare
  mirror.
- Upstream updates: `bash scripts/sync-upstream.sh [--fetch] [--ref REF]`.
  The full upstream mirror and the project's firmware-only history are
  kept separate.  Each sync spawns a temporary worktree from the bare
  mirror, runs `git subtree split --prefix=firmware HEAD` on the selected
  upstream commit (split commits contain the `firmware/` tree at their root,
  without the `firmware/` path prefix), copies that split commit into this
  project under the private ref
  `refs/goldfish-nexus/firmware-split`, and integrates it with
  `git subtree merge --prefix=firmware <split-commit>`.  The mirror never
  retains a generated ref: the split commit is exposed under a short-lived
  custom mirror ref only long enough to fetch it, then that ref is deleted.
  This keeps `--fetch` mirror pruning (`+refs/*:refs/*`) from owning or
  deleting anything the project depends on.
  * Deterministic splits of the same upstream history share ancestry, so
    repeating a sync against the same upstream commit is a no-op and creates
    no new commit.  Upstream commits outside `firmware/` also leave the
    project HEAD unchanged.
  * Local modifications and port commits stay on our side; normal three-way
    subtree merges preserve both non-conflicting edits; conflicts can include
    edit, delete/modify, rename, mode and structural conflicts.
  * `--ref REF` selects a revision to merge, not a version to reset to.  An
    older commit or tag already in history is a no-op; a divergent or
    rewritten upstream history is not force-merged and not merged with
    `--allow-unrelated-histories`; it fails for manual review.
  * Requires a clean working tree, including no untracked files, and rejects
    an unfinished merge/rebase/cherry-pick/revert before touching history.
    Split/fetch failures exit nonzero with visible diagnostics and leave the
    project checkout unchanged; temporary worktrees and bridge refs are
    removed on success, failure, and signals.
  * Conflict recovery: inspect `git status`, edit the conflicted files, run
    `git add <files>` and `git commit` (or `git merge --abort` to abandon the
    merge).  On any failure the split commit remains available at
    `refs/goldfish-nexus/firmware-split`; recover or rerun sync after fixing
    the tree.  Upstream history rewrites require manual review (and a
    deliberate decision/commit; the script will not silently reset).
  * This is the built-in `git subtree` equivalent of a filtered fork;
    `git filter-repo --path firmware` could produce a filtered repo
    preserving `firmware/` paths (natural `git log`/`blame` and literal
    rebase) but is not installed here and would need an external
    tool/filtered mirror.  Subtree split commits keep upstream paths
    stripped at the root, so use the bare mirror or a temporary worktree for
    upstream path-level history/blame.
  * `scripts/test-sync-upstream.sh` exercises the workflow against disposable
    synthetic repositories (import, non-conflicting/conflicting merges,
    no-op repeats, outside-only changes, tags/older refs, rewrites, split/
    fetch failure, signals, dirty/in-progress checkout rejection).
  * Non-build callers can set `GOLDFISH_NEXUS_ENV_NO_MKDIR=1` before sourcing
    `scripts/env.sh` to define paths/versions without creating the three
    target roots; build wrappers keep the default mkdir behavior.
- Upstream `docs/screens/` PNGs are part of the imported tree; project-generated
  screenshots are emitted as PPM under the target root's `artifacts/build/`.
- Project docs were reorganized after Phase 1: `docs/status.md` (current
  picture/open items), `docs/build.md` and `docs/camera.md` are the live
  docs; `docs/bootstrap.md`, `docs/task0-report.md`,
  `docs/phase1-report.md` and the sync-task brief moved to
  `docs/archive/` as historical records.

## Task 0 local deviations from upstream

All deviations are small and marked with `goldfish-nexus` comments:

| File | Change | Reason |
|---|---|---|
| `firmware/platformio.ini` | `lib_deps` uses `symlink://lib/wally` and `symlink://${sysenv.GOLDFISH_NEXUS_LVGL_DIR}` instead of GitHub URLs/git fetch | Self-contained hash-pinned dependency cache via `scripts/build-deps.sh`; requires `scripts/env.sh` environment (wrappers provide it). |
| `firmware/lib/wally/build.py` | Reads `GOLDFISH_NEXUS_LIBWALLY_DIR`, falling back to upstream `.pio/libdeps` path | Builds libwally from the extracted pinned archive. |
| `firmware/version.py` | Writes `version.h` to `GOLDFISH_NEXUS_VERSION_HEADER` and appends its directory to `CPPPATH` when set; upstream path fallback | Keeps generated headers out of the source checkout. |
| `firmware/src/sim/main.cpp` | Added `platform_power_off()` (prints `[sim] power off`, exits); `run_shots()` sets `fake_clock = true` | Task 0 power-off test hook; deterministic scripted screenshots (195 frames, bit-identical across runs). |
| `firmware/src/app/ui.h` | Declared `platform_power_off()` hook | Shared declaration for planned power-off flow; Nexus/board/web implementations still to add before calling it. |
| `firmware/src/app/card_backend.h` | New SeedKeeper/NFC backend boundary | Task 0 stand-in interface for planned card-source / Save-to-card / maintenance screens. |
| `firmware/src/sim/card_backend_sim.cpp` | New in-memory simulator card (PIN `1234`, preloaded 12-word seed, list/export/save/delete) | Lets those screens be exercised headlessly before the device port; no app UI calls it yet. |
| `firmware/e2e/device.py`, `firmware/e2e/conftest.py` | `GOLDFISH_NEXUS_SIM_BINARY` override, skip upstream `pio run` when set | Runs upstream e2e against the project out-of-tree sim build. |

New project files: `scripts/` (see `scripts/README.md`),
`scripts/setup-pio.requirements` (moved from `requirements/platformio.txt`,
copied verbatim from upstream `.github/requirements/platformio.txt`), `artifacts/README.md`, `README.md`,
`AGENTS.md`, `docs/archive/task0-report.md`, this file.

## Third-party dependency pins

| Dependency | Version / commit | Archive SHA-256 | Source |
|---|---|---|---|
| LVGL | 9.2.2, commit `7f07a129e8d77f4984fff8e623fd5be18ff42e74` | `8a5e30223fd5b08cdeccb060f45b37a29868d6b1fdfc5bdbdf0dd89aaefb5a0e` | Upstream `firmware/toolchain.sha256` entry and `platformio.ini` URL |
| libwally-core | 1.6.1, commit `f7b0a15b8d6fc79a5c4ed0123955dd482934483e` | `e748f7ba76b7e9b297223272e43d1ae93245e70df95f05ee12a2167db905b04e` | Upstream `platformio.ini` git pin, fetched as archive |
| secp256k1-zkp | `8e1f96c20e16bf960be6caec7f3c94acb360cdf2` (libwally submodule) | `4a59dd9f1a05e16ce89d7925fee18dbe86112606c34acd4cfcce9b615f0d08a3` | BlockstreamResearch/secp256k1-zkp (libwally `.gitmodules` + gitlink) |
| quirc | vendored upstream `f2e4271ae43a15d9263704e07bc86cba5697d74d` | n/a (in `firmware/lib/quirc`, ISC) | Upstream vendored |
| mbedTLS | 3.6.7 | `a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6` | Same archive/hash as kern-nexus; host-static and ARM-static `mbedcrypto` for SeedKeeper secure channel and PSA SHA-256 |
| busybox | 1.36.1 | `b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314` | Same archive/hash as kern-nexus; static ARM `/bin/sh` in dev initramfs and `/sbin/mkfs.ext2` in release |
| e2fsprogs | 1.47.2 | `08242e64ca0e8194d9c1caad49762b19209a06318199b63ce74ae4ef2d74e63c` | Same archive/hash as kern-nexus; static ARM `e2fsck` for persist wipe/check |
| Unity (test only) | PlatformIO registry `throwtheswitch/Unity@^2.6.1` | not pinned in archive cache | Fetched by PlatformIO during first `pio test`; gap noted in `docs/archive/task0-report.md` |


## Phase 1 / 1a / 1b borrowings from kern-nexus (2026-12-23)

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
| `components/nfc/{nfc_mock.c,nfc_mock.h,esp_log.h}` | New/borrowed simulator-only mock card backend and logging stub (not in kern-nexus) | Deterministic headless SeedKeeper UI/sim tests (PIN default `123456`, zero-entropy 12-word seed) |
| `components/seedkeeper/{seedkeeper.c,seedkeeper.h,seedkeeper_transport.h,CMakeLists.txt,README.md,test/test_seedkeeper*.c}` | `seedkeeper.c` copied verbatim; headers wrapped in `extern "C"`; test `Makefile` variables renamed `KERN_NEXUS_*` → `GOLDFISH_NEXUS_*`; secure channel built on by default (`SEEDKEEPER_SECURE_CHANNEL=1`) for sim/device, legacy make tests keep `=0` | C ABI for Goldfish C++ UI; per-project target roots; secure card requirement |
| `components/goldfish/kern_wally.{c,h}` | Copied from `kern/components/libwally-core/kern_wally.c` (plus `main=camd_main`-style local glue lives in CMake) | libwally mbedTLS binding for SeedKeeper SC/PSA SHA-256 |
| `components/camera/*` | Copied from kern-nexus except: `fw/cpp_firmware_v1_2_0.fw` dropped; `camd.c` quiesce grace window shortened 15 s -> 1 s; 3.4 transport branches kept only where shared source still has them | Linux 7.3 uses the mainline V4L2/CAMSS RAW backend only (no CPP firmware); idle quiesce must stop streaming promptly for power/heat |
| `components/nexus5/kernel-configs/*` | Only `7.3.config` and `all.banlist` kept; `3.4.config`, `3.4-dev.config`, `6.16.config` removed | goldfish-nexus targets Linux 7.3 only |
| `components/nexus5/reboot_bootloader.c` | Copied verbatim | Dev helper binary in initramfs |
| `components/nexus5/bsp_nexus5.c` | Display creation/flush adapted: 240×320 logical XRGB8888 buffer scaled uniformly to panel width (4.5× -> 1080×1440, centered, 240 px top/bottom bars) via cached source-index maps (no per-pixel 64-bit division), custom Synaptics pointer mapping back onto that canvas, `LV_USE_LINUX_FBDEV 0`, `lv_tick_set_cb(monotonic ms)` added, R/B swap only on 3.4 MDP path; minimal compatibility headers gained `extern "C"` | Goldfish Phase 1 fast path uses its own 240×320 UI/logical buffer; uniform fit-width avoids 4:3→9:16 vertical stretch; cached maps keep touch response immediate; LVGL fbdev driver removal required explicit tick source; Goldfish C++ |
| `components/nexus5/bare_init.{c,h}` | shell `verify` calls adapted `device_verify_measure()` (no Kern files fields); `wipeflash` calls `bare_wipe_persist_partition()` instead of kern `storage_wipe_flash()`; header wrapped `extern "C"`; cmdline knobs still named `kern_bare.*` and log prefix still `kern-nexus bare` | Goldfish uses its own Analyze Device core and persist partition wipe; keeps borrowed PID1/supervisor/BCB/serial shell/firmware servant unchanged |
| `components/nexus5/lv_conf.h` | Adapted from Goldfish `firmware/include/lv_conf.h` + kern-nexus nexus5 conf: `LV_COLOR_DEPTH 32`, `LV_USE_OS LV_OS_NONE`, built-in TLSF pool 512 KiB (`lv_tlsf_block_size` used by Goldfish's `lvgl_wipe_free`), `LV_USE_EVDEV 1`, `LV_USE_QRCODE 1`, `LV_USE_CANVAS 1`, dark default theme, Montserrat 14 default, `LV_DEF_REFR_PERIOD 15`, fbdev driver 0 | Single-threaded UI loop avoids LVGL pthread render thread on 4-byte-aligned builtin heap (ARM `ldrexd` alignment fault); Goldfish's free-list scrubbing needs the builtin allocator; upstream minimal Goldfish feature set |
| `components/nexus5/include/{esp_err.h,esp_lvgl_port.h,bsp/esp-bsp.h,bsp/pmic.h,bsp/display_security.h}` | New minimal compatibility headers adapted from kern simulator stubs; `extern "C"` guards | Borrowed BSP compiles without ESP-IDF/FreeRTOS |
| `scripts/bootimg.py` | Copied from kern-nexus with provenance banner; header defaults unchanged | Same hammerhead boot image layout |
| `scripts/{build-kernel.sh,build-busybox.sh,build-fsck.sh,build-image.sh}` | Adapted: `GOLDFISH_NEXUS_*` env/roots/output names, `scripts/build-goldfish.sh`, CMake target `components/goldfish`, publish `artifacts/goldfish-nexus-bare-<kind>-{dev,release}.img`, `kern_bare.*` cmdline extras, busybox/e2fsprogs pins in `env.sh`; Linux 7.3-only selection (`--kernel` options and 3.4/6.16 branches removed), no CPP firmware in initramfs, `requirements/platformio.txt` moved to `scripts/setup-pio.requirements` | Independent project artifacts; never touches kern images; goldfish-nexus targets Linux 7.3 only |
| `scripts/image-fingerprint.py` | Rewritten from kern helper to read BIP39 words from `firmware/src/app/bip39_english.cpp` | No `kern/components/libwally` wordlist path in goldfish-nexus |

New files in `components/goldfish/`:
- `main_goldfish.cpp`: in-process `--camd` dispatch, PID1
  `bare_init_setup()`/`bare_supervisor_start()`, `wipe_arm()`, BSP display
  start, Goldfish `ui_build()`, LVGL timer loop with physical power-key
  polling (short <400 ms -> `ui_power_button_short()`, long >=400 ms ->
  `ui_power_button_long()`), dev-only `--selftest` dispatch and
  `/tmp/kern/ui_cmd` FIFO test hooks (compiled only with `KERN_BARE_SHELL`).
- `platform_goldfish.cpp`: camera adapter over camd shm seqlock
  (`/tmp/kern/frame`) with in-process `kern_camera_launch()`, full-resolution
  4:3 viewfinder frame at native pixels (1080×810 square -> 90° CW via a
  cache-tiled fast path; non-square 720×540 -> 180°; 2x centre zoom) for the
  app/quirc (preview unstretched, dense QR decode), duplicate frame_seq
  skipping, 4:3 240×180 still and 480×360 band views, auto-exposure
  ported from kern `app_video_camera.c` (E/G commands, p95 target 180;
  short-mode exposure cap 0x0600, scan-seed `platform_camera_long_exposure`
  raises cap to 0x09c8, VTS 0x09D6 on 3.4), manual AE/AF trigger ('R'
  refocus + AE restart), first-frame timeout measured from camd socket
  connection (4 s) and stale shm detach on relaunch, pthread
  `platform_parallel`, BSP backlight, BCB+IMEM reboot-to-bootloader,
  BSP PMIC power-off/wipe path.
- `device_verify.{c,h}` (new): adapted from kern-nexus
  `components/nexus5/device_verify.{c,h}` without Kern files hashing;
  partition/GPT/boot/recovery hashes, Bootloader/boot reason/BCB/hint,
  uname and global `goldfish-device-fingerprint-v1` fingerprint; extern C,
  log prefix `goldfish-nexus verify`.
- `scripts/dev/*` (new): adapted from kern-nexus device helpers for
  goldfish fastboot/recovery deploy and serial screen/transfer diagnostics
  (`screen-grab.py`, `uart_exec.py`, `uart_capture.py`, `serial-cmd.py`,
  `reboot-fastboot.sh`, `deploy.sh`, `ymodem-transfer.py`).
- `selftest_goldfish.cpp`: dev-only `--selftest vectors|cam|sk` modes
  (166 unified vectors on device, camera preview/still/band/QR decode,
  real NFC SeedKeeper identify/login/info/list/temp generate).
- `components/goldfish/CMakeLists.txt`: ARM static CMake build (LVGL 9.2.2
  source, libwally amalgamation `f7b0a15`, quirc, mbedTLS ARM, SeedKeeper/NFC
  BCM2079x, camera/camd, Goldfish app, generated `version.h`).

Goldfish-unified-sighash transplant: `firmware/src/app/unified_sighash.{c,h}`
is kern-nexus `kern/main/core/unified_sighash.c` (unchanged algorithm for
segwit v0 ECDSA 0x21), `crypto_utils.{c,h}` adds PSA streaming SHA-256 with
a self-contained fallback, and `firmware/test/fixtures/unified_sighash_vectors.h`
is kern's 166-vector table ported to a C fixture.  `psbt_review.{cpp,h}`
gates/accepts 0x21, shows `UNIFIED|ALL`, signs via the custom path and
re-verifies unified digests.

## Phase 1 deviations from upstream Goldfish (`firmware/`)

| File | Change | Reason |
|---|---|---|
| `firmware/src/app/ui.cpp`, `ui.h` | Home (and Wallet) top-right hamburger menu (PowerOff, SeedKeeper, Settings, About); PowerOff page + short/long power-button hooks; New/Load Seed renamed with SeedKeeper new/load; Back up SeedKeeper save row; SeedKeeper hub/identify/info/list/properties/delete/PIN/label screens and flows; review `UNIFIED|ALL` chip; `ui_sk_*` scripted hooks; card PIN uses standard text keyboard (4..16 printable characters, not numeric-only); busy screen after PIN loads without fade (avoids overlap while NFC blocks); preview tap triggers AE/AF while zoom chip toggles 2x; battery indication at top-left of Home/Wallet (kern battery.c port via platform_battery_state hooks) and battery line on About; power-off page shows light device fingerprint (worker-measured), About referral, second wipe-reboot note and charger-connected warning (kern ui/power.c port); SeedKeeper busy page gains topbar back + bottom Cancel (PIN/label pages explicit Cancel on target); Analyze Device folded to the end of the About page as a scroll section (separate screen removed; boot-reason/BCB/boot-hint fields and their device_verify readers dropped; uname is the only kernel line); default brightness 50%; Forget seed hint "Power off does it too"; hides home version/Update tap; target Settings (brightness slider, screensaver, session timeout choices), About (version, Linux 7.3 LTS note, Analyze Device) and Analyze Device screens (pthread worker on target, BSP device fingerprint/partition/BCB/boot/uname readout); RAM-only session timeout default 300 s auto wipe/power-off, screensaver default 60 s; shared `ui_wipe_and_power_off()`; Turn-screen hidden on target; preview area-average downscale; target camera scan cadence ~10 fps and preview repaint 150 ms; `scanstats`/`preview` dev hooks | Required §4.9/§4.6 UI revisions, parked Settings/About/Analyze/session-timeout work, camera noise/power fixes and device review fixes |
| `firmware/src/app/seedkeeper_card.{h,cpp}` (new) | Real `nfc`/`seedkeeper` C-stack card session/ops (identify, PIN-first login/relogin with secure channel required, info/list/export/delete, card-generated new seed with temp deletion, BIP39 load/save with stored passphrase support, fingerprint words) | Replaces Task 0 mock `card_backend` |
| `firmware/src/app/{seedkeeper_card.cpp,psbt_review.*,ui.cpp,sim/main.cpp}` | `card_backend.h`/`sim/card_backend_sim.cpp` removed | Superseded by real C stack + simulator mock backend |
| `firmware/src/app/{unified_sighash.*,crypto_utils.*}` (new) | Kern unified sighash transplant + PSA/fallback SHA-256 | §4.7 unified sighash required |
| `firmware/src/app/qrscan.{cpp,h}` | Native-frame decode only (an intermediate resolution pyramid + cadence caps were tried for CPU and reverted: they hurt preview rate/lag).  Target-only native-preview hooks (`platform_camera_preview_*`) | Kern-style native preview + background decode keeps the preview at the camd publish rate independent of quirc; dense QR keeps every sensor pixel |
| `firmware/src/app/ui.cpp` (target scan path) | Background decode worker thread (latest-frame queue + 4-deep payload ring, synchronous fallback), native-preview presentation with LVGL overlay rects, screensaver-idle closes camera pages (short power press too) | Preview/touch stay responsive while a dense code identifies; camera power is bounded by the saver timer instead of the session timeout |
| `firmware/src/app/theme.h`, `components/nexus5/bsp_nexus5.c` | Target logical height 426 (full 1080x1920, 4.5x fit-width, no bars); line-buffered 4.5x flush reuses horizontal expansion across repeated source rows; native camera preview blit inside the flush (overlay rects skipped so LVGL corners/chip stay solid); screensaver cadence 60 ms on target | Native-height UI fast path, kern-style 1:1 camera preview without logical downscale blocks, and lower idle CPU/power |
| `firmware/platformio.ini` | Sim build adds `-I../components/nexus5` | Host weak Analyze Device fallback includes shared header |
| `firmware/src/app/psbt_review.{cpp,h}` | Accept 0x21, custom sign/verify branch, `UNIFIED|ALL` review marker | §4.7 |
| `firmware/src/sim/main.cpp` | `power short`/`power long`/`saver` `SIM_CONTROL` commands; `run_shots` extended to 223 deterministic frames (menu/PowerOff/SeedKeeper/unified) | Sim-first verification |
| `firmware/nexus_stack.py`, `platformio.ini`, `lib/wally/config/config.h` | `GOLDFISH_USE_PSA=1`; compile `crypto_utils.c`/`unified_sighash.c`; host libwally config `HAVE_EXPLICIT_BZERO=1` | Unified sighash build; wipe-strength bzero |
| `firmware/test/test_unified_sighash/`, `test/fixtures/unified_sighash_vectors.h`, `test/test_psbt/test_main.cpp` | 166-vector host test + 6 unified PSBT gate/sign/verify cases | §4.7 gate |
| `firmware/e2e/test_nexus_features.py` | New e2e for SeedKeeper flows, letter PIN acceptance and unified sign; legacy e2e updated (`"New / Load Seed"`, hamburger/PowerOff/power button) | §4.9 e2e coverage |

`docs/archive/task0-report.md` gaps 1–4 and 11 (power-off, NFC/SeedKeeper, unified
sighash, physical input, revised UI entries) are implemented in Phase 1; the
remaining Task 0 gaps (Unity/e2e pinning, release/3.4/6.16 device validation,
screenshot conversion, version/tag policy) remain open as noted in
`docs/archive/phase1-report.md`.
