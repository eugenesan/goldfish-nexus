# Goldfish on the LG Nexus 5 — feasibility assessment

**Date:** 2026-12-23
**Subject:** `../goldfish-nexus/goldfish` at commit `ea64363` (post-v0.5.2) as an
alternative signer firmware to Kern (`../kern-nexus/kern`) on the LG Nexus 5
(`hammerhead`), reusing the kern-nexus bare-image platform.
**Companion prompt:** Appendix A is a ready-to-paste prompt for a fresh
session to start the port.

## Executive summary

**Verdict: feasible, and worth doing as a parallel alternative — not as a
Kern replacement.**

**Decisions taken 2026-12-23 (user):** Goldfish is bootstrapped as a
*separate project* (`goldfish-nexus`) borrowing platform code and knowledge
from kern-nexus, not as a component inside the kern-nexus repo. The
stateless model is accepted as-is (no PIN, no settings storage). Feature
loss vs. Kern is accepted, with BBQr the only open question (assumed
non-issue pending research: Goldfish's animated-UR flows already cover
Sparrow/Dove-style wallets; BBQr mainly matters for very large PSBTs).
NFC/SeedKeeper is **required** (§5, Phase 1b). Power-off uses a PowerOff page
sharing Goldfish's existing Forget/wipe confirmation pattern (§4.5). **Unified sighash
(0x21) is also required** (§4.7) — Goldfish currently refuses it, Kern
supports it, and it must not be lost in the port. **UI revisions from the
Task 0 simulator review (2026-12-23, §4.9):** Home top-right becomes a
hamburger menu (PowerOff, SeedKeeper, optional AnalyzeDevice/Settings);
power button short press <400 ms fast-forwards the screensaver counter to
0, long press >=400 ms opens PowerOff; SeedKeeper save lives in Back up
after loading the seed; New/Load Seed menu hosts SeedKeeper new and load.
**Simulator NFC/SeedKeeper support** is ported from kern-nexus before
device UI work (§5 phase 1a) so card screens can be iterated on the host
(PC/SC backend + mock/virtual card backend).

Goldfish's architecture is unusually portable: the whole signer (UI + logic,
~11k lines excluding the simulator's stb_image) lives in `firmware/src/app`
with a deliberately tiny platform boundary (5 camera hooks, backlight,
landscape, parallel word-read, reboot-to-bootloader). Everything else —
PSBT review/signing rules, multisig, SeedQR, UR decoding, handwritten-word
OCR, dice/coin seed creation — is plain C++ over libwally with module-level
RAM state and no hardware references. The kern-nexus platform (bare PID 1
supervisor + Vol+ gate, fbdev/evdev BSP, in-process camd publishing Y8
frames over `/tmp/kern/frame`, backlight, wipe marker, reboot-to-bootloader
helper) covers almost every hook Goldfish needs.

The work is concentrated in three places, none of them cryptographic:

1. **A Nexus platform layer** (`platform_*` hooks + `main`): camera adapter
   over camd's shared-memory frames, backlight, a pthread for
   `platform_parallel`, reboot-to-bootloader via the existing BCB/IMEM path.
2. **UI adaptation**: Goldfish's UI is designed for exactly 240×320 px with
   generated fonts at 13–40 px. The Nexus panel is 1080×1920. Theme metrics
   are centralized (`theme.h`: `W/H/M/CW/BAR`), but fonts must be regenerated
   at ~4× sizes and a few preview/QR sizing spots in `ui.cpp` need scaling.
3. **Product decisions** the RP2350 design doesn't answer for a phone:
   no PIN/settings persistence (stateless model), no power-off UX, what the
   physical power button does, and whether NFC/SeedKeeper is in scope.

Estimated effort to a device-verified functional port: **4–6 weeks of
part-time work** (phase breakdown in §5). A scaled-up first milestone
(240×320 UI rendered scaled into the 1080×1920 framebuffer) is reachable in
days and de-risks the platform layer before the proper UI adaptation.

The main product trade-off is capability, not feasibility: Goldfish is
deliberately narrower than Kern (native segwit + `wsh(sortedmulti)` only;
no taproot, legacy, miniscript, BBQr input, NFC/SeedKeeper, PIN, or
persistence). That narrowness is also its security story. Recommendation:
ship it as a separate image (`goldfish-nexus-bare-<kind>-{dev,release}.img`)
coexisting with the Kern images, and decide later whether it becomes the
default.

## 1. Why look at Goldfish (motivation vs. evidence)

| Concern | Assessment |
|---|---|
| Kern maintainers discourage external contributions | **Confirmed.** Kern's README: "research and development project… built for experimentation and testnet use… not on a path to becoming a product" (`kern/README.md:12-24`). Goldfish: PR-only `master` with green CI required, immutable `v*` tags, private vuln reporting, reproducible releases with attestation (`goldfish/CLAUDE.md`, `SECURITY.md`). Governance is still concentrated (one-person project per `SECURITY.md`, Alby team), but the contribution path is explicit and CI-gated. |
| Unfinished/flaky UI | **Credible.** Kern's UI is a research surface across eight boards (Goldfish's own comparison table says the same). Goldfish has one board, one resolution, and an unusually strict test story: native unit suites, a fake-clock e2e that plays user + wallet app against the simulator, ASan/UBSan fuzzing, and an embit oracle for PSBT review/signing. |
| Broad screen support complicates UI | **Confirmed as a design contrast.** Kern supports 3.5″–10.1″ panels across boards. Goldfish targets a single 240×320 panel; its whole layout system assumes it (`theme.h`). On the Nexus 5 that single-resolution discipline is initially a *cost* (we must adapt metrics/fonts once), then an advantage (one layout to verify). |
| Mainnet usage discouraged | **Confirmed for Kern** (README warnings). Goldfish signs mainnet already (README: single-sig mainnet + 2-of-3 signet with Sparrow, broadcast) — while being explicit that there is no paid audit and none planned. |
| Research features prioritized over fundamentals | **Plausible.** Goldfish's feature list is short and signing-centric; novelty (handwritten-word OCR, hole-punch washers, BIP-85 children) serves the backup/signing fundamentals rather than exploring platforms. |

## 2. What Goldfish is

A stateless, camera-only bitcoin signer for the Waveshare RP2350-Touch-LCD-2
(RP2350A, 240×320 touch, OV5640 camera, no radio hardware, no USB stack in
firmware — USB-C is power only). The seed lives in RAM only; unplugging or
Forget wipes it. There is no PIN, no settings storage, and no RNG anywhere:
new seeds come only from dice rolls, coin flips, or drawn words + coins,
hashed with SHA-256.

Capabilities (from `firmware/README.md`, verified against the code layout):

- Seed load: handwritten words (photo → page/word reader NN), typed words
  or word numbers (0001–2048), SeedQR (Standard/Compact, 12/24), passphrase.
- New seed: dice/coins/draw-words with made-up-roll statistical warnings;
  BIP-85 child seeds; backups as words, word numbers, SeedQR card, or
  hole-punch washer diagrams.
- Wallet: native-segwit xpub export, multisig descriptor load
  (`wsh(sortedmulti)`, ≤15 keys), address verification (first 500 receive /
  100 change), network from PSBT/address/descriptor (mainnet every boot).
- Signing: animated UR (`crypto-psbt`) or single base64 frame in; strict
  SeedSigner-style review (every input must belong to the seed, change only
  if the seed re-derives that exact script, full prevtx required for
  multi-input, sighash ALL only — **0x21 UNIFIED|ALL is currently refused**,
  see §4.7 — ≤16 outputs, ≤16 KB / 128 fragments);
  slide-to-sign; signatures re-verified before display; signed PSBT out as
  animated UR (fountain-coded parts included).
- Deliberately unsupported: taproot, legacy/nested-segwit, miniscript,
  unsorted multisig, bare multisig/P2PK payments, BBQr input, passphrase QR,
  non-ASCII passphrases.

Stack: PlatformIO + Arduino core (earlephilhower) on RP2350, LVGL 9.2.2,
libwally-core pinned by commit (`f7b0a15`, built `BUILD_MINIMAL` from the
single-file amalgamation, no Elements), vendored quirc (ISC), generated
fonts (Inter/Rethink Sans/JetBrains Mono, OFL; Lucide icons, ISC). MIT
license (repo). Reproducible `firmware.uf2` releases with SHA256SUMS +
GitHub provenance attestation; CI pinned by hash/SHA.

## 3. Code analysis

### 3.1 Structure and the platform boundary

```
firmware/
  platformio.ini        4 envs: board (app+board), sim (app+sim), test, camdump
  include/              lv_conf.h (16bpp, LV_OS_NONE, 96KB LV_MEM), board_pins.h, heap_budget.h
  lib/wally/            amalgamation build glue (config/config.h, BUILD_MINIMAL)
  lib/quirc/            vendored upstream quirc (ISC)
  src/app/              ~11,000 lines: ui.cpp 5231, page_reader 1314, multisig 619,
                        word_reader 524, psbt_review 532, ur 431, theme 306, ...
  src/board/            RP2350 impl: camera 554, display 133, touch 80, main 51
  src/sim/              X11 sim: main 981 + stb_image 7988 (test-only dependency)
  src/web/              Emscripten browser build (same app, canvas platform)
  test/                 14 native Unity suites + fixtures
  e2e/                  pytest against the sim (fake clock, screen reading,
                        touch injection, camera image feeding, embit wallet)
  fuzz/, oracle/        ASan/UBSan fuzzers; embit oracle for review/signing
  handwriting/          Python training/export for the word-reader NN + test shots
```

The boundary Goldfish itself documents (in `CLAUDE.md`) is exactly what a
port must implement:

| Hook | Consumer | Board impl | Nexus 5 impl |
|---|---|---|---|
| `platform_camera_frame(w,h)` | QR scan loop | OV5640 PIO/DMA, 240×180 Y8 | camd shm frame (Y8, see §4) |
| `platform_camera_stop()` | scan screens | stop + wipe buffer | stop bridge / camd quiesce |
| `platform_camera_still()` / `_band()` / `_still_free()` | handwritten page reader | 240×180 still; 480×360 zoomed bands | downscale latest camd frame (still) + same frame at 2× (bands) |
| `platform_camera_long_exposure(bool)` | seed scan AE cap | sensor exposure cap 40 ms | camd-ctl exposure clamp |
| `platform_camera_zoom(bool)` | Scan QR 2× chip | center crop of zoomed capture | center crop in adapter |
| `platform_camera_rotate()` | mis-mounted cameras | flip frame order | flip in adapter (or no-op after orientation is fixed) |
| `platform_camera_still_average()` | dim-light stills | average ≤8 frames | average camd frames (or return false; Nexus sensor is far more sensitive) |
| `platform_parallel(fn,a,b)` | word reader NN halves | RP2350 core1 | pthread (spawn+join or a small pool) |
| `platform_backlight(pct)` | brightness panel/screensaver | PWM | `bsp_display_brightness_set` (exists) |
| `platform_landscape(on)` | turned typing screens | panel scan direction + touch | phase-2 option; no-op + hidden menu item for v1 |
| `platform_reboot_to_bootloader()` | Update firmware (Home version tap) | `rp2040.rebootToBootloader()` | existing BCB+IMEM reboot-to-fastboot path |

Rules that make this tractable: `src/app` must not touch hardware (enforced
by convention; no Arduino/pico includes leak into `src/app` — verified by
grep), the `test` env builds logic modules without LVGL, and the sim gives
the app an exactly-budgeted heap (92 KB app heap) so memory failures show
up on the desktop.

### 3.2 UI scalability

- Layout is metric-driven: `theme.h` defines `W=240, H=320, M=16, CW=208,
  BAR=48, BTN_H=48`, card paddings; `theme.cpp` implements topbar/cards/kv
  rows/buttons on top of those. `ui.cpp` (5231 lines) references the
  constants pervasively but only calls size/pos setters ~130 times.
- Fonts are generated C arrays at fixed pixel sizes (Inter 13/15/17,
  Rethink 24/32, Mono 16/22/26, Lucide icons 17/34/40) — see
  `fonts/README.md` for the `lv_font_conv` recipes. Nexus needs roughly
  4–4.5× linear scale: regenerate at e.g. 56/64/72 px text, 96–160 px
  icons, or parameterize font selection per target.
- The camera preview is a 240×180 `lv_image` drawn at native size
  (`PREV_W/PREV_H` in `ui.cpp`); on the Nexus it needs `lv_image_set_zoom`
  or a larger preview buffer fed from the higher-res camd frame.
- QR display sizes (signed-PSBT frames, xpub QR, SeedQR backup blocks) are
  computed from screen metrics in `ui.cpp`; they adapt once `W/H` do, but
  the dense-QR pixel-size steps (6/5/4/3/2 px per module, tuned for a
  240-px-wide screen and laptop webcams) should be re-derived for a
  1080-px-wide panel — a rare case where the Nexus is strictly better.
- Screensaver (swimming goldfish at 10% backlight after 1 min idle) is
  internal to `ui.cpp` (lv_timer idle check), no platform work beyond
  `platform_backlight`.

### 3.3 Dependencies vs. kern-nexus's stack

| Dependency | Goldfish | kern-nexus today | Port implication |
|---|---|---|---|
| libwally | 1.6.1 pinned `f7b0a15`, amalgamation, `BUILD_MINIMAL`, custom `config/config.h` | odudex fork 1.7.0 (`bca9b47`), amalgamation `combined.c`, `BUILD_MINIMAL + BUILD_STANDARD_SECP + ECMULT_WINDOW_SIZE=8` | API surface used is small (65 `wally_*` symbols: bip39/32/85, psbt, descriptor, tx, script, ec). Vendor Goldfish's pinned amalgamation build for parity with its tests (1.7 changed PSBT prevout strictness on parse/set — Goldfish's review tests forge prevouts through setters and expect review-level rejections). Revisit after port stabilizes. |
| QR decode | vendored upstream quirc (ISC); uses `quirc_internal.h` `num_capstones` | k_quirc fork (multi-QR grouping, long-block ECC fixes) | Vendor Goldfish's quirc initially; `num_capstones` may not exist in k_quirc. Evaluate k_quirc later (its ECC fixes are attractive). |
| LVGL | 9.2.2 pinned archive, 16 bpp, `LV_OS_NONE`, 96 KB heap | kern's vendored tree (post-9.3.0, "9.5"), 32 bpp, pthread OS, CLIB malloc, fbdev+evdev | Separate binary ⇒ own `lv_conf.h`. Vendor the pinned 9.2.2 archive for v1 parity (screenshots/e2e expectations), or adapt to kern's LVGL and absorb 9.2→9.5 drift in `ui.cpp`/`theme.cpp` (`lv_image_dsc_t` fields are the likeliest break). Recommend vendoring 9.2.2 first. |
| Fonts/images | generated C arrays (OFL/ISC) | kern fonts via LVGL | Regenerate at Nexus sizes per `fonts/README.md`; license files already in-tree. |
| mbedTLS/zlib | not used (libwally only) | pinned 3.6.7 + zlib 1.3.1 via `build-deps.sh` | Goldfish binary needs neither — smaller dependency set. |

C++ on the target: `arm-linux-gnueabihf-g++` 15.2 is present and static
`libstdc++.a` exists (`/usr/lib/gcc-cross/arm-linux-gnueabihf/15/`). The
toolchain file already sets the CXX compiler. App code is C++ without
exceptions/RTTI in practice (no `throw`/`new` in logic paths; one
`<arm_acle.h>` NEON use in `word_reader.cpp`, fine on Cortex-A15).

### 3.4 Tests and build health

- Unit: 14 native Unity suites (`pio test -e test`) covering SeedQR vectors,
  BIP-39 vectors, derivation vs embit, UR fountain, multisig descriptors
  (many spellings + refusals), PSBT review attack cases, nonce determinism
  (RFC6979 low-R vs embit), address verify, BIP-85, word/page reader
  synthetic + real-board shots, hole-punch geometry for all 2048 numbers.
- E2E: pytest plays user + embit wallet against the headless simulator on a
  fake clock (reads the screen, taps, feeds camera images, scans signer
  QRs). This is the strongest argument for Goldfish's UI claims.
- Fuzz + oracle: ASan/UBSan fuzzers over everything a scanned QR reaches;
  oracle builds random honest/attack PSBTs and compares review/signing
  against embit.
- Reproducible releases: pinned toolchain image, `toolchain.sha256`,
  `-ffile-prefix-map`, SHA256SUMS + provenance attestation from `v*` tags.
- Activity: ~408 commits since 2026-11-01, latest `ea64363` (2026-12-23),
  releases `v0.1.0`…`v0.5.2` (2026-12-12). One-person project per
  `SECURITY.md` ("replies are best effort… no bounty", "Only the latest
  release is fixed"), PR-only master with green CI.

Host validation for this assessment (2026-12-23): created the pinned
PlatformIO venv from `requirements/platformio.txt` (copied from upstream `.github/requirements/platformio.txt`)
(hash-checked) and ran `pio test -e test` in `firmware/` against
`ea64363` — **all 170 test cases passed** (14 suites: address, amount,
bip85, entropy_check, multisig, page_reader, psbt, qrscan, seed_create,
seedqr, ur, wallet, washer, word_reader; ~82 s wall time). The `sim` env
was also built (`pio run -e sim`, 38 s, 3.5 MB binary) and its scripted
headless flow `SIM_SHOTS=<dir> .pio/build/sim/program` ran to completion:
**181 PPM screenshots** written (Home → menus → seed entry → backup QR →
scan hand-written page → PSBT sign → multisig verify), rc=0, no X11
needed when `SIM_SHOTS` is set. The sim's `SIM_CONTROL=1` stdin remote
control is the hook for scripted interactive e2e without a display.

## 4. Kern-nexus platform: what can be reused

The port should **not** fork the Nexus platform. Reusable as-is:

- **Bare boot**: `components/nexus5/bare_init.c` (PID 1 setup, mounts,
  Vol+ gate by-name, BCB snapshot/wipe handling, fb0 bridge, per-transport
  dev shells, firmware servant) + `bare_supervisor_start()` (secret-free
  PID 1, kern child forked before secrets, INIT_ON_FREE zeroing on exit,
  grace + poweroff→wipe reboot). Goldfish's stateless model composes
  perfectly: seed lives only in the kern-child address space.
- **Wipe arming**: `wipe_arm()` in `main_nexus5.c:prepare_tmpfs_paths()`
  (writes `/sys/kernel/wipe/arm` after the gate) — the Goldfish binary's
  `main` should do the same before `ui_build()`. Kernel wipe paths
  (3.4 `mem_init`, 6.16/7.3 `qcom_wipe_early`) are app-agnostic.
- **Display/touch**: `components/nexus5/bsp_nexus5.c` (`bsp_display_start`
  creates the LVGL fbdev display, sets the MSMFB/FBIOPAN-aware flush and
  render-ready commit, creates Synaptics pointer + gpio-keys keypad
  indevs, lazy fb0 reopen). Goldfish `ui_build()` runs on the LVGL display
  it creates. Backlight via `bsp_display_brightness_set()` (dual classdev
  paths + mainline curve already handled).
- **Camera**: `components/camera/camd.c` (+ `camd_v4l2.c` transport on
  6.16/7.3, CPP firmware path on 3.4) compiled in-process
  (`kern_camera_launch()`/`kern_camera_run_child()` in
  `components/camera/kern_camera.c`), publishing Y8 frames through
  `/tmp/kern/frame` (seqlock header: w/h/y_size/frame_seq/src dims/pub_ns)
  with control socket `/tmp/kern/camd-ctl.sock` (exposure `E`, gain `G`,
  VMAX `V`, focus `F/A/R/r`, snapshot `q`). `app_video_camera.c` already
  implements the shm reader + AE/AF bridge; the Goldfish adapter needs
  only the pull side (latest-frame copy under the seqlock, frame_seq
  freshness) plus exposure clamping for animated QRs.
- **Deferred-probe display fix** (all four mainline branches): fb0 now
  reliably appears during initcalls, so the BSP's lazy-retry paths are a
  safety net, not the boot path.
- **Image pipeline**: `scripts/build-image.sh` (kernel selection via
  `env.sh`, `build-deps.sh`, `bootimg.py` packing with measured header
  defaults, sidecar `.img.manifest` with sha256/fingerprint/pack args,
  publish step) — a Goldfish variant only needs a different app binary
  and output names (`goldfish-nexus-bare-<kind>-{dev,release}.img`).
- **Device loop**: dev shells on UART/ACM, YMODEM `rx/sx`, `push-kern.py`,
  `screen-grab.py`, `reboot-fastboot.sh` (marker-clear → native reboot →
  adb fallback) — all app-agnostic.

What Goldfish does **not** need (and should not link): kern's pages/core,
SeedKeeper/NFC components, sim NVS/flash/sdcard stubs, mbedTLS, zlib,
`storage.c` settings/PIN machinery. The binary gets smaller and the audit
surface shrinks accordingly.

## 5. Port scope and work outline

### Task 0 — Sim-first project bootstrap (do this first, ≈1–2 days)

**Status: completed 2026-12-23** — see `docs/task0-report.md` for what was
populated, verification results and the open gap list.  Target root env is
`GOLDFISH_NEXUS_TMP` (default `/tmp/goldfish-nexus`).

Populate the new `goldfish-nexus` project just enough that **its own**
simulator builds and runs from the project tree, before any Nexus/device
work starts. This is the cheapest place to discover what the port plan
forgot: every screen, flow and feature requirement can be exercised on
the host at 240×320, fast and repeatably.

Scope:
- Establish the project layout inside `../goldfish-nexus` (separate from
  the upstream Goldfish bare mirror): app sources populated from
  the `ea64363` snapshot with license/provenance notes, a `scripts/`
  directory modeled on kern-nexus's target roots (`KERN_NEXUS_TMP`,
  `artifacts/{build,deps,tests}`, `artifacts/downloads/`), and the pinned
  dependency inputs (LVGL 9.2.2 archive hash-checked, libwally `f7b0a15`
  amalgamation + `config/config.h`, vendored quirc) so the build is
  self-contained and reproducible.
- Add the project's host simulator build target (PlatformIO `sim` env
  for the host per §4.8; `test` env kept too) plus convenience wrappers
  (`scripts/build-sim.sh`, `scripts/run-sim.sh`) that build and run the
  scripted headless flow (`SIM_SHOTS`) and the `SIM_CONTROL=1` interactive
  driver.
- Add the small sim-side hooks the port needs to be testable before
  device: `platform_power_off()` stub (prints/exits), and a card/NFC
  stand-in (mock SeedKeeper card or skip-friendly hook) so the planned
  NFC screens and power-off latch can be laid out and clicked through in
  the simulator. Add a host runner for the 166 unified-sighash vectors
  once transplanted (§4.7) so the digest is validated before any device.
- Exercise the full scripted screenshot flow and record a gap list:
  screens/flows/features not yet covered by the plan (baseline run now
  writes 181 screenshots; compare against the planned additions —
  power-off, card source, unified-sighash review chip, device fingerprint
  — to see what else is missing before the device port).

Exit criteria: a fresh checkout of `goldfish-nexus` builds and runs the
sim headlessly with one command; the scripted screenshot flow completes
with rc=0 and the full screenshot set is reviewed; `pio test -e test`
still passes; pinned dependency hashes are recorded; the gap list is
filed in `docs/`.

### Phase 0 — Host baseline (≈2–3 days)
- Build Goldfish `test` + `sim` envs unmodified in the pinned venv;
  run unit suites and a slice of e2e; record results.
- Vendor the pinned dependencies into the goldfish-nexus build inputs:
  LVGL 9.2.2 archive (hash-pinned like `artifacts/downloads/` tarballs),
  libwally `f7b0a15` amalgamation, quirc as-is.
- Exit criteria: green host tests on this machine; dependency hashes recorded.

### Phase 1a — Simulator NFC/SeedKeeper harness (≈2–3 days, do before device UI work)

Goal: run the real SeedKeeper protocol stack and Goldfish card UI in the
host simulator so NFC/SeedKeeper screens can be iterated quickly without
the phone.  Kern already has the reusable pieces; do not invent a second
applet implementation.

- **Port from kern-nexus** (`kern` submodule commit `5a0f6cc`), recording
  source commit and deviations in `docs/provenance.md` / per-component
  README:
  - `kern/components/seedkeeper/seedkeeper.c|h` +
    `seedkeeper_transport.h` — applet protocol, secure channel
    (`SEEDKEEPER_SECURE_CHANNEL=1`), BIP39 Masterseed pack/unpack,
    authentikey/fingerprint checks, status-word descriptions, plaintext
    refusal policy.
  - `kern/components/nfc/nfc.c|h` + `nfc_backend.h` — reader dispatcher.
  - `kern/components/nfc/nfc_pcsc.c` — host PC/SC backend (libpcsclite +
    pcscd; enumerates all readers, `wait_card`/`reactivate`/`transmit`/
    `cancel`), compiled with `KERN_NFC_BACKEND_PCSC=1`.
- **Host support pieces**:
  - **Crypto / mbedTLS:** `seedkeeper.c`'s secure channel uses
    `mbedtls_sha256`, `mbedtls_md` HMAC-SHA1, and `mbedtls_aes_*`
    CBC with manual padding.  Goldfish's pinned libwally exposes
    `wally_sha256` and raw `wally_aes` ECB, but no HMAC-SHA1 and no
    no-padding CBC helper, so either:
    - **Option A (recommended for the first port):** pin mbedTLS 3.6.7
      (same tarball/hash as kern-nexus) and build only `mbedcrypto`
      host-static in `scripts/build-deps.sh`; `seedkeeper.c` stays
      byte-identical to kern's proven secure-channel code.  Cost: one
      extra pinned dependency for goldfish-nexus builds (the RP2350 board
      env remains untouched; it does not compile these components).
    - **Option B (no new dependency):** patch the four small crypto
      wrappers in `seedkeeper.c` to `wally_sha256` + CBC-by-block using
      `wally_aes` + a local SHA1/HMAC-SHA1, and reuse the same
      `kern_ecdh_raw_x` helper.  Smaller binary/deps, but diverges from
      kern's crypto wrapper and needs extra secure-channel tests.
  - **No ESP-IDF shim needed:** `seedkeeper.c` already selects host
    fallbacks under `!defined(ESP_PLATFORM)` (`/dev/urandom` for random,
    `/dev/kmsg` for trace); `nfc_pcsc.c` only needs its `ESP_LOG*` calls
    routed to a portable log macro/stderr (tiny local patch, or a
    ~20-line local `esp_log.h` only if keeping the source untouched).
    No `esp_random.h` is needed on host.  Add the small `kern_ecdh_raw_x`
    helper using Goldfish's pinned libwally secp256k1 (copy the helper
    from kern `kern_wally.c`, not the allocator policy wrapper).
  - PlatformIO sim build: include the C stack with
    `SEEDKEEPER_SECURE_CHANNEL=1`; keep a null-backend build (card
    operations fail cleanly "NFC device unavailable") and an optional
    PC/SC build (`scripts/build-sim.sh --pcsc`, libpcsclite-dev at build
    time, pcscd + reader/card at run time).
  - **Mock/virtual card backend (recommended in addition to PC/SC):**
    implement `kern_nfc_reader_ops_t` (or a transport) with an in-process
    virtual SeedKeeper applet (PIN `1234`, preloaded 12-word secret,
    generate/import/export/list/delete, secure-channel responses) so
    headless `SIM_SHOTS`/e2e and UI iteration need no reader/card; replace
    or retire the Task 0 high-level `card_backend_sim.cpp` when the UI
    binds directly to `kern_seedkeeper_t`.  PC/SC remains the path for
    testing against a real card.
  - Port kern's SeedKeeper host tests (mock transport; currently
    `SEEDKEEPER_SECURE_CHANNEL=0`, mbedTLS-only) into Goldfish's host test
    runner and add a secure-channel test; keep plaintext refused for
    PIN/secret operations.
- **UI binding**: Goldfish's New/Load Seed, Back up and hamburger
  SeedKeeper screens call the kern `kern_seedkeeper_*` API through the NFC
  dispatcher; reuse kern's PIN-first single-presentation flow and secure
  channel/downgrade latch; UI is written with Goldfish widgets
  (`topbar`, `list_row`, `btn_primary`, child-number keypad pattern), not
  by copying kern's LVGL pages.
- **Verification**: `scripts/run-tests.sh` includes SeedKeeper tests;
  `scripts/build-sim.sh` builds with null and PC/SC backends; simulated
  card flows work headlessly via `SIM_CONTROL`/screenshots; `pcsc_scan`
  / real card reader test on a host where a CCID reader is attached.
  Host note (2026-12-23): `libpcsclite-dev` 2.4.1 and `pcscd` are
  installed; a CCID reader is available on demand (attach it when running
  live PC/SC tests).  At planning time no reader was attached, so
  PC/SC compile + null/mock paths can be verified without hardware and
  live card-through-simulator runs once the reader/card is attached.

### Phase 1 — Nexus platform layer (≈1–2 weeks)
New `components/goldfish/` (CMake target `goldfish-nexus`, modeled on
`components/nexus5/CMakeLists.txt`):
- `main_goldfish.cpp`: `--camd` child dispatch (reuse
  `kern_camera_run_child`), `bare_init_setup()` + `bare_supervisor_start()`
  when PID 1, `wipe_arm()` equivalent, `bsp_display_start()`, `ui_build()`,
  LVGL timer loop with the physical power-button poll (§4.9): short press
  <400 ms fast-forwards the screensaver idle counter to 0; long press
  >=400 ms opens the PowerOff page.  (Goldfish screensaver hides the
  fingerprint; no toggle/double-press lock.)
- Camera adapter (`platform_*` in `qrscan.h` terms): camd launch via
  `kern_camera_launch()`, shm seqlock reader, frame copy with orientation
  transform matching kern's scanner conventions, still = center-crop
  downscale to 240×180, band = rows of the same snapshot downscaled to
  480×360, zoom = center crop, long-exposure = camd-ctl exposure clamp,
  stop = bridge stop/quiesce + buffer wipe. `platform_camera_error()`
  from camd socket/log state.
- `platform_backlight` → `bsp_display_brightness_set`;
  `platform_parallel` → pthread pair; `platform_reboot_to_bootloader` →
  existing BCB+IMEM reboot-to-fastboot logic (`reboot_bootloader.c` as a
  function); `platform_landscape` → no-op for v1 (menu entry hidden).
- Own `lv_conf.h`: kern's nexus5 conf as base (32 bpp, pthread, CLIB
  malloc, fbdev+evdev) + Goldfish requirements (QRCODE widget, dark theme,
  Montserrat 14), `LV_MEM_SIZE` sized for 1080×1920 layers.
- Build integration: `scripts/build-image.sh --goldfish` (or a sibling
  `build-image-goldfish.sh` during bring-up) reusing kernel/deps/pack/
  manifest machinery; output names `goldfish-nexus-bare-<kind>-*.img`.
- Exit criteria: functional signer on dev image at 240×320 logical UI
  scaled into the panel (fast path) — type words, scan SeedQR, sign a
  testnet PSBT from a camera photo feed or live camera; revised UI entry
  points (§4.9) in place.
- Phase 1b (NFC/SeedKeeper, §4.6/§4.9): uses the C stack already linked
  in the simulator in Phase 1a; New/Load Seed menu → SeedKeeper new +
  SeedKeeper load; Back up (loaded seed) → SeedKeeper save; hamburger menu
  → SeedKeeper maintenance hub. PIN pad reuses the child-number keypad
  pattern.
- Unified sighash (§4.7): allow 0x21 in review, custom sign/verify branch
  for segwit ECDSA inputs, 166-vector host tests. Part of Phase 1 exit.

### Phase 2 — UI adaptation to 1080×1920 (≈1–2 weeks)
- Parameterize `theme.h` metrics for the Nexus (`W=1080, H=1920`, margins,
  `BAR`, `BTN_H`, card padding) — ideally as compile-time target config so
  the RP2350/sim builds keep 240×320 values.
- Regenerate fonts/icons/logo images at Nexus sizes (`lv_font_conv`
  recipes in `fonts/README.md`); preview image zoom (`lv_image_set_zoom`
  or a 480×360 preview buffer fed from camd).
- Re-derive signed-QR module pixel sizes and scan-preview geometry for the
  large panel; verify every screen via simulator-style screenshots
  (adapt Goldfish's `SIM_SHOTS` run or screen-grab on device).
- Decide on turned (landscape) typing screens: implement via LVGL display
  rotation if cheap, else drop the menu entry on Nexus.
- Exit criteria: all screens legible/tappable at arm's length on device;
  screenshot set reviewed.

### Phase 3 — Device bring-up per kernel (≈1 week)
- 7.3 first, then 6.16, then 3.4: camera orientation/AE per transport
  (3.4 CPP packed-luma path vs mainline raw CAMSS), animated-QR scan rates
  at short exposure, handwritten-page capture accuracy at Nexus distances,
  AF behavior (Goldfish has no AF UI; camd bridge AF must not fight the
  shutter-stillness detection).
- Exit criteria: scan/sign/verify flows pass on all three kernels with the
  test vectors from Goldfish's `sim/samples` + live camera.

### Phase 4 — Product integration (decisions taken 2026-12-23)
- **D1 — PIN/stateless: resolved — pure stateless.** No PIN, no settings
  storage, nothing written by the app at all (matching Goldfish's
  invariant). The seed lives in RAM in the kern-child address space and
  dies with it (supervisor exit → `INIT_ON_FREE` zeroing → wipe reboot).
  The powered-on-carried-phone concern is mitigated by the screensaver
  hiding the fingerprint and by Forget/power-off wiping (§4.5); an
  idle-auto-wipe timer remains a possible Nexus-only follow-up, not v1.
  Settings (brightness, screensaver/session timeout) is optional much
  later (§4.9); session-timeout semantics are deferred.
- **D2 — Power-off: hamburger PowerOff page + long-press power (§4.5/§4.9).**
  Add `platform_power_off()` and the PowerOff page; enter from the Home
  hamburger menu's PowerOff row and from long-press (>=400 ms) of the
  physical power button. On confirm: `psbt_clear()` + `multisig_clear()` +
  `wallet_wipe()`, then `platform_power_off()` (scrub framebuffer, exit
  child → supervisor wipe reboot). Short power press (<400 ms)
  fast-forwards the screensaver idle counter to 0. Existing Forget seed
  row stays as forget-only.
- **D3 — NFC/SeedKeeper: resolved — required (Phase 1b).** New/Load Seed
  menu hosts SeedKeeper new and load; Back up menu after loading the seed
  gets SeedKeeper save; hamburger menu opens the SeedKeeper maintenance
  hub (§4.6/§4.9).
- **D4 — Coexistence:** separate `goldfish-nexus-bare-*` images alongside
  `kern-nexus-bare-*` in the new `goldfish-nexus` project; Kern images
  remain the default until Goldfish passes the same device verification.

### Phase 5 — Optional follow-ups (not in initial scope)
- Camera-entropy seed creation (Nexus has hwrng + camd; Goldfish
  deliberately has no RNG — adding one is a product decision, not a port fix).
- Taproot/miniscript/BBQr/descriptor inputs (libwally 1.7 in kern could
  support some; Goldfish's review rules would need redesign).
- NFC/SeedKeeper is required from v1 (Phase 1b, §4.6) rather than a
  follow-up; remaining optional NFC work is PC/SC simulator support.
- Upstreaming the Nexus platform layer to getAlby/goldfish (the Nexus
  platform files are additive — a `src/nexus5/` platform dir plus CMake —
  which is exactly the shape upstream's board/sim split invites).

### 4.5 Power-off, lock and forget surfaces in Goldfish (revised §4.9)

Goldfish has no lock/PIN concept. Revised after the Task 0 simulator
review:

- **Home hamburger menu:** the Home top-right version string/Update tap is
  replaced by a hamburger menu button.  Its entries:
  - **PowerOff** → PowerOff page (below);
  - **SeedKeeper** → SeedKeeper maintenance hub (§4.6);
  - **AnalyzeDevice** — optional, much later (omitted/disabled until then);
  - **Settings** — optional, much later (brightness, screensaver timeout,
    session timeout, etc.; brightness panel already opens by top-edge drag;
    session-timeout semantics to be decided when implemented).
  The version/Update firmware screen is no longer the Home top-right
  action; version/board-specific update can move under Settings/About
  later.
- **PowerOff page:** dedicated page (or power-off mode sharing the
  `UI_WIPE_CONFIRM` builder) styled like Goldfish's confirm screens, with
  Cancel and Power off.  On confirm: `psbt_clear()` + `multisig_clear()` +
  `wallet_wipe()`, scrub, then `platform_power_off()` (Nexus: exit kern
  child → supervisor wipe reboot).  Entry points: hamburger PowerOff and
  physical power-button long press >=400 ms.
- **Forget seed** (Wallet options → `UI_WIPE_CONFIRM`): "Forget seed?"
  confirm remains forget-only (`psbt_clear()` + `multisig_clear()` +
  `wallet_wipe()` → Home).  Unplug on the RP2350 board corresponds to
  power-off + wipe-reboot on the phone.
- **Power button — short press <400 ms:** fast-forwards the screensaver idle
  counter to 0, so the normal screensaver path engages immediately; tap
  still dismisses it; no lock/wipe.  **Long press >=400 ms:** opens the
  PowerOff page.  No short-press toggle/double-press lock semantics.
- **Screensaver** (idle timeout, default 1 min on Home/Wallet only): dims to
  10% (or the brightness setting if lower), hides the fingerprint, tap
  wakes without pressing anything underneath.  It is *not* a lock — the
  seed stays loaded.  Nexus main loop polls `pm8941_pwrkey` by name.
- **Update firmware → Restart** (`platform_reboot_to_bootloader`): no longer
  on Home top-right; board-specific update/restart can move under
  Settings/About later.  On Nexus the reboot-to-fastboot path is BCB+IMEM
  and only with no seed loaded; never a general power-off path.
- Everything else wipes by construction: leaving flows calls
  `page_flow_wipe()`/`new_seed_wipe()`/`pass_wipe()`, screen transitions
  wipe freed LVGL memory (`lvgl_wipe_free` timer), camera buffers are
  zeroed on stop (`scan_stop`). The Nexus supervisor + kernel wipe then
  covers the RAM that Goldfish's userspace wipes cannot (freed pages,
  other processes), provided the marker is armed (`wipe_arm()` after the
  Vol+ gate, as in kern).

### 4.6 NFC / SeedKeeper integration sketch (required, revised §4.9)

Reuse kern-nexus's proven stack unchanged: framed BCM2079x transport
(`/dev/bcm2079x`, `CONFIG_NFC` off), `kern/components/nfc` (NCI layer),
`kern/components/seedkeeper` (applet protocol, secure channel, downgrade
latch — plaintext-mode cards refused for PIN/secret ops by default).
Cards are trusted by policy (kern design §11).

- **New (New/Load Seed menu):** the renamed New/Load Seed menu gains
  **SeedKeeper new**: generate a new 24-word seed via the trusted card
  (card-side generation; export the temp secret, delete it from the card,
  turn the 32-byte entropy into a BIP-39 mnemonic, review/load in RAM only,
  no passphrase; nothing is kept on the card until the user saves it via
  Back up → SeedKeeper).  Goldfish has no local RNG: this path uses the
  card's generator, leaving dice/coins/draw paths unchanged; any device
  entropy mixing would be an explicit future decision.
- **Load (New/Load Seed menu):** **SeedKeeper load** row (no card/camera
  toggle on Scan seed): tap card → PIN pad (patterned on the BIP-85
  child-number keypad; card PIN 4–16 chars per `SEEDKEEPER_PIN_MIN/MAX`) →
  list mnemonic-type secrets → export → derive mnemonic/entropy →
  `wallet_load()` (reuse kern's load-flow decode, including combined
  mnemonic+passphrase secret shape).  PIN-first, single presentation per
  operation, as in kern.
- **Save (Back up menu after loading the seed):** Wallet options → Back up
  (`UI_BACKUP_OPTIONS`) gains a **SeedKeeper** row alongside Words /
  SeedQR / Word numbers / Hole punch, available once a seed is loaded.
  Flow: offline warning → label entry (default = seed fingerprint, mirroring
  kern's label step) → tap card → PIN → `seedkeeper_import_secret()`.
  The new-seed Seed ready backup menu need not offer it in v1.
- **Maintenance (Home hamburger menu → SeedKeeper):** hub screen with card
  status/memory, Identify (authentikey fingerprint words via
  `seedkeeper_sc_identify`), secret list with per-secret properties, delete
  by id.  All PIN-gated operations follow kern's PIN-before-tap-prompt order.
- Simulator/dev: `card_backend.h` + `card_backend_sim.cpp` stand-in exists
  (Task 0); PC/SC backend (`nfc_pcsc.c`) is optional follow-up.
- Estimated addition: **1–2 weeks** on top of Phase 1 (mostly the new
  screens + PIN pad; the protocol stack links as-is).

### 4.7 Unified sighash (0x21) — required, currently refused by Goldfish

Kern implements the Bitcoin Knots opt-in unified sighash: sighash byte
`0x21` (`UNIFIED 0x20 | ALL 0x01`), BIP143-style preimage with tagged
SHA-256 (tag `"UnifiedSighash"` for the final hash in
`kern/main/core/unified_sighash.c`, 439 lines), ECDSA + taproot
key/script-path signing in `kern/main/core/psbt_sign.c`, gated by
`psbt_sighash_is_supported`/`psbt_sighash_is_unified` in
`psbt_audit.c`, with 166 generated test vectors
(`kern/tools/gen_unified_sighash_vectors.py` →
`test_unified_sighash_vectors.c`). The digest commits to every input's
amount and script (like taproot's), so for a signer it is *not* a
weakening relative to ALL — it is a different, opt-in commitment that
wallets (Knots and compatible) may request. Losing it would make the
Goldfish port unable to sign Knots-style PSBTs that Kern signs today.

Goldfish today refuses it at three hardcoded points, all in
`psbt_review.cpp`:

1. Review gate (`:314`): `in.sighash != 0 && != WALLY_SIGHASH_ALL` →
   `PSBT_SIGHASH` ("It asks for a sighash other than ALL…").
2. Signing (`psbt_sign()`): `wally_psbt_sign_bip32(..., EC_FLAG_GRIND_R)`
   only — libwally 1.6.1 does not know 0x21.
3. Post-sign verification (`signatures_match_review`): trailing byte and
   `wally_tx_get_btc_signature_hash(..., WALLY_SIGHASH_ALL)` hardcoded.

Port design (segwit-v0 ECDSA only — taproot inputs stay refused by
Goldfish's existing type rules, so kern's taproot unified paths are not
needed):

- **Gate:** allow `0`, `ALL (0x01)`, `UNIFIED|ALL (0x21)` per input;
  refuse everything else as today. Mixed ALL+UNIFIED in one PSBT is
  allowed (kern precedent). Goldfish's existing rules already supply the
  context the digest needs: every input must have a best-utxo amount +
  scriptpubkey, multi-input PSBTs must carry full prevtxs (amounts
  checked), and scriptCodes are claim-derived (single-sig pubkey script
  or descriptor witness script), never taken from PSBT-carried scripts.
  A lone unified input may rely on its witness utxo, exactly like the
  existing lone-input amount rule (a false amount invalidates the only
  signature).
- **Context build (mirror kern `unified_ctx_build`):** serialize the
  global tx once; `spent[i] = {best_utxo.satoshi, best_utxo.script}` for
  *every* input of the PSBT (ours or not — the digest commits to all).
- **Sign:** when any input is unified, sign every input through a custom
  per-input path (do not call `wally_psbt_sign_bip32` on unified inputs):
  ALL inputs via `wally_tx_get_btc_signature_hash`, unified inputs via
  `ush_sighash` (script_type=segwit), both with
  `wally_ec_sig_from_bytes(..., EC_FLAG_ECDSA | EC_FLAG_GRIND_R)` (low-R
  preserved, matching Goldfish's nonce tests), DER + trailing sighash
  byte (`0x01`/`0x21`). Without any unified input, keep the existing
  wally path untouched.
- **Verify:** `signatures_match_review` branches per input: trailing
  byte must equal the input's sighash; digest recomputed as above with
  the claim-derived scriptCode; ECDSA verify as today. This preserves
  Goldfish's "sign only what review showed" invariant for both types.
- **UI:** review overview shows a `UNIFIED|ALL` chip/line when any input
  requests it (kern labels it in review; Goldfish must not hide a
  sighash change inside an otherwise identical review screen).
- **Digest implementation:** transplant kern's `unified_sighash.c`
  (self-contained C; rawtx parser + tagged hashing). Its only backend
  dependency is streaming SHA-256: kern uses PSA via `crypto_utils`
  because legacy `mbedtls_sha256_*` streaming computes wrong digests in
  the ARM build (verified on device). Reuse that PSA shim (or wally's
  streaming SHA-256) — either way, gate on the vectors below *on device*.
- **Tests:** port the 166 vectors into Goldfish's `test_psbt` (host) and
  add PSBT-level cases (single + multisig unified signing verified
  against the unified digest; mixed ALL+UNIFIED; false-amount and
  wrong-script refusals). The Python generator doubles as the oracle
  extension for `fuzz/`/`oracle/`. Effort: ~3–5 days inside Phase 1.

### 4.8 Build system and toolchain integration

**Recommendation: hybrid — PlatformIO stays for the host, CMake builds the
Nexus target.** Do not add a PlatformIO env for the phone: PIO's value here
is the pinned host flows (`test`, `sim`, e2e, fuzz), and there is no
suitable PIO platform for a static Linux userspace binary that calls
`mount(2)`/`fork`/`exec` as PID 1 — the Arduino framework is the wrong
shape. The Nexus build follows kern-nexus's proven pattern instead:

- **Host (unchanged upstream flows):** `firmware/platformio.ini` keeps its
  `test` and `sim` envs exactly as-is (pinned venv from
  `.github/requirements/platformio.txt`). `pio test -e test` remains the
  logic gate for every app change; the X11 sim remains the 240×320
  reference UI. The `rp2350_touch_lcd_2` board env also stays untouched
  (upstream dev flow; the Nexus port must not break it).
- **Nexus target (new CMake target):** `components/goldfish/CMakeLists.txt`
  modeled on `components/nexus5/CMakeLists.txt`, reusing
  `components/nexus5/toolchain-armhf.cmake` verbatim (already sets C *and*
  CXX cross compilers, ccache launchers, `-static -pthread`,
  `-march=armv7-a -mtune=cortex-a15 -mfpu=neon-vfpv4 -mfloat-abi=hard`;
  static `libstdc++.a` is present in the cross toolchain). Sources:
  Goldfish `src/app/*.cpp` (C++17, matching the Arduino core's default;
  the app uses no exceptions/RTTI in practice) + the Nexus platform subset
  (`bsp_nexus5.c`, `bare_init.c`, camera/KERN-camera in-process launch,
  `app_video_camera.c` or a thin shm adapter, `reboot_bootloader` logic,
  `unified_sighash.c` + PSA shim) + camd for the selected kernel
  (3.4 transport vs `camd_v4l2.c` on 6.16/7.3, exactly as the nexus5
  CMake parameterizes it).
- **Dependencies vendored at Goldfish's pins** (parity with its tests):
  LVGL 9.2.2 archive (commit `7f07a129…`, hash-checked — today only
  upstream's release workflow checks it, against `toolchain.sha256`;
  goldfish-nexus should pin + verify it in its `build-deps.sh`-style
  downloader, mirroring kern-nexus's `artifacts/downloads/` pattern),
  libwally `f7b0a15` amalgamation compiled as one TU with Goldfish's
  `lib/wally/config/config.h` + `BUILD_MINIMAL` (the same shape kern's
  CMake already uses for its fork), quirc as vendored upstream.
- **`lv_conf.h`:** a Nexus-specific merge — kern-nexus's conf as base
  (32 bpp, CLIB malloc, pthread OS, fbdev+evdev, QRCODE widget) plus
  Goldfish's requirements (dark default theme, Montserrat 14 default
  font). `LV_MEM_SIZE`/heap-budget machinery is dropped on Nexus (2 GB
  RAM); `heap_check.py` stays board-env-only. `version.py` is replaced
  by CMake `git describe` generating `version.h` into the build dir
  (the pattern nexus5 already uses for `KERN_APP_VERSION`).
- **Images/scripts:** goldfish-nexus copies/adapts kern-nexus's
  `scripts/env.sh` (target roots, clean guards, kernel selection),
  `build-kernel.sh` (incl. the `all.banlist` check),
  `build-deps.sh --only arm` (mbedTLS for the PSA shim; zlib only if
  camd linkage needs it) and `build-image.sh` (add `--app goldfish` or a
  sibling script during bring-up), publishing
  `goldfish-nexus-bare-<kind>-{dev,release}.img` + `.img.manifest` with
  the same provenance pattern as kern images. Kernel configs are copied
  from kern-nexus (`components/nexus5/kernel-configs/`); the 7.3
  deferred-probe kernel fix is already in all four mainline branches.
- **Reproducibility:** downloads hash-pinned in the downloader,
  `-ffile-prefix-map` for build paths (CMake equivalent of upstream's
  PIO flag), image manifests recording SHA-256 + pack args. Full
  bit-for-bit reproducibility (upstream's Docker/attestation story) is
  a follow-up; kern-nexus's manifest level is the v1 bar.

Integration cost: ~2–4 days inside Phase 1 (CMake source lists, lv_conf
merge, version generation, script adaptation) — the toolchain and script
patterns already exist on both sides.

### 4.9 UI revisions from Task 0 simulator review (2026-12-23)

Decisions taken after exercising the Goldfish simulator; these supersede the
earlier placements in §4.5/§4.6 and in Appendix A:

1. **Home top-right hamburger menu** replaces the version-string firmware
   upgrade tap (`build_home` currently opens `UI_UPDATE` from `FW_VERSION`).
   Entries: **PowerOff**, **SeedKeeper** (maintenance hub),
   **AnalyzeDevice** (optional, much later), **Settings** (optional, much
   later: brightness, screensaver timeout, session timeout, etc.).  The
   version string/tap and Update firmware screen are no longer the Home
   top-right action.
2. **Physical power button:** short press **<400 ms** fast-forwards the
   screensaver idle counter to 0 (normal saver path, no lock/wipe); long
   press **>=400 ms** opens the PowerOff page.  Replaces the earlier
   screensaver-toggle/double-press-lock shape.
3. **SeedKeeper save:** Back up menu (`UI_BACKUP_OPTIONS`) **after loading
   the seed** gains a SeedKeeper row; flow as §4.6.
4. **New/Load Seed menu:** Home `Create new seed` / `UI_NEW_SEED` title
   `New seed` is renamed **New/Load Seed**.  Existing Dice rolls / Coin
   flips / Draw words rows and Seed words 12|24 menu remain; add
   **SeedKeeper new** and **SeedKeeper load** rows (§4.6).  Existing Home
   `Scan` / `Enter words` shortcuts stay unless a later review moves them
   into this menu.

### Capability delta vs. Kern (if Goldfish replaced it)

Lost: taproot (key+script path), legacy/nested-segwit, miniscript,
descriptors beyond `wsh(sortedmulti)`, BBQr input (assumed non-issue by
the user pending research — animated UR covers Sparrow/Dove flows),
PIN-locked persistence, SD/flash file workflows, Analyze Device hardware
fingerprint + power-off words, XBT. NFC/SeedKeeper (§4.6) and unified
sighash for segwit ECDSA (§4.7) are retained as required port items, not
lost; taproot unified sighash remains out (Goldfish refuses taproot). Gained:
handwritten-backup OCR, hole-punch/metal backup diagrams, word-number
entry, BIP-85 child export, stateless no-storage posture, single-resolution
UI discipline, reproducible-release story.

## 6. Risks

- **Upstream churn:** ~400 commits in 7 weeks; `ui.cpp` is one 5231-line
  file. A vendored copy will drift fast. Mitigation: keep the Nexus delta
  confined to `components/goldfish/platform/` + theme parameterization;
  rebase like kern-nexus rebases kern (topic commits, tree-identical
  verification). Consider upstreaming the platform layer early.
- **UI adaptation scope creep:** 240×320 → 1080×1920 touches every screen.
  Mitigation: scaled-logical-resolution milestone first (Phase 1 exit),
  proper adaptation second (Phase 2), screenshot-driven review.
- **Unified-sighash correctness:** a transplant bug here signs a valid
  but wrong digest (funds-safe only if wallets reject it — they would
  reject the signature, but a signer that signs the wrong preimage under
  user-confirmed review breaks the core invariant). Mitigation: kern's
  166 vectors as host tests *and* an on-device vector run before any
  unified PSBT is signed for real; PSA streaming (not legacy mbedTLS
  streaming, proven wrong on this ARM build) as the hash backend.
- **Camera semantics:** Goldfish scan loop assumes board-camera exposure
  caps and stability detection tuned to OV5640 at 240×180. Nexus camd AE
  hunts differently per kernel transport. Mitigation: adapter-level
  exposure clamp + device testing per kernel (Phase 3); QR decode itself
  is orientation/format-agnostic.
- **Dependency drift:** libwally 1.6.1 (Goldfish pin) vs kern fork 1.7.0
  (stricter PSBT parsing), LVGL 9.2.2 vs kern's 9.5-dev tree, upstream
  quirc vs k_quirc. Mitigation: vendor Goldfish's pinned set for v1;
  upgrade one dependency at a time with the unit suites as the gate.
- **Governance:** Goldfish is also concentrated (one-person project, no
  audit planned, "Only the latest release is fixed"). The improvement over
  Kern is process (PR-only master, CI, reproducible releases, private vuln
  reporting), not decentralization. The port should not claim more.
- **Security posture change:** stateless ≠ locked. A powered-on Nexus with
  a loaded seed is comparable to a powered RP2350 board, but a phone gets
  carried around powered. D1 must be an explicit, documented decision;
  the screensaver/idle behavior and power-button semantics need care.

## 7. Recommendation

Proceed with Task 0 first (bootstrap the separate project until its own
sim builds and runs headlessly), then Phase 0–1 as a spike (host baseline
+ scaled-logical UI on device), then re-evaluate Phases 2–4 with working
evidence. Keep Kern
images as the default until Goldfish passes the same on-device
verification rituals; publish Goldfish images under their own names with
manifests from day one.

---

## Appendix A — New-session port prompt

Copy everything below into a fresh session in `/home/user/Develop/src/kern-nexus`
(or `goldfish-nexus`) to start the port:

> **Task: bootstrap Goldfish (upstream `ea64363`; full bare mirror at
> `../goldfish-nexus/artifacts/downloads/goldfish.git`, project tree in
> `../goldfish-nexus/firmware`) as a separate project (borrowing
> platform code/knowledge from kern-nexus, with provenance recorded per
> file) targeting the LG Nexus 5 as parallel bare images
> (`goldfish-nexus-bare-<kind>-*.img`). Read
> `../goldfish-nexus/docs/bootstrap.md` first (feasibility, phases 0–4;
> decisions D1–D4 are taken: pure stateless/no PIN, power-off via the
> hamburger PowerOff page + long-press power, NFC/SeedKeeper required per
> §4.6, unified sighash required per §4.7; UI revisions from sim review
> are in §4.9). **Start with Task 0 (§5): populate the new
> project enough that its own simulator builds and runs headlessly** —
> project layout, pinned vendored deps, `scripts/build-sim.sh` +
> `scripts/run-sim.sh`, run the scripted `SIM_SHOTS` flow and interactive
> `SIM_CONTROL=1` driver, add sim-side stubs for `platform_power_off()`
> and a SeedKeeper card/NFC stand-in so power-off and card screens can be
> exercised before the device port, and record a gap list of anything the
> plan forgot. Then Phase 0 (host baseline), Phase 1 (scaled-logical-UI
> milestone) and the Phase 1b NFC sketch; stop and report before Phase 2
> UI adaptation.
>
> **Hard rules (kern-nexus `AGENTS.md`):** Nexus 5 ARMv7-A hard-float static
> binary; kernels from shared `../linux` (`KERNEL_TREE`), branches
> `qcom-msm8974-7.3.y-wipe` (default), `qcom-msm8974-6.16.y-wipe`,
> `airgap-cam-wipe` (3.4); never flash `boot` (dev = `fastboot boot`,
> delivered = `recovery` only); no network/Wi-Fi/BT/cellular (NFC is the
> only wireless interface; NFC/SeedKeeper is required, §4.6); no Python
> on target; start kern only from complete power-off, USB disconnected
> (dev loop: device in fastboot, use `scripts/dev/reboot-fastboot.sh`);
> generated output only under `<target>/artifacts/{build,deps,tests}`
> (`KERN_NEXUS_TMP`, default `/tmp/kern-nexus`), downloads cached in
> `artifacts/downloads/` with pinned SHA-256; push only when told.
>
> **Architecture to build:**
> - New `components/goldfish/` CMake target modeled on
>   `components/nexus5/CMakeLists.txt`: Goldfish `src/app` (C++) + vendored
>   pinned deps (LVGL 9.2.2 archive, libwally `f7b0a15` amalgamation with
>   `BUILD_MINIMAL` + Goldfish `config/config.h`, upstream quirc) + Nexus
>   platform subset (`bsp_nexus5.c`, `bare_init.c`, camera/KERN camera
>   in-process launch, `reboot_bootloader` logic). Own `lv_conf.h` based on
>   `components/nexus5/lv_conf.h` (32 bpp, pthread, CLIB) + QRCODE/dark theme.
> - `main_goldfish.cpp`: `--camd` dispatch via `kern_camera_run_child()`
>   (see `main_nexus5.c`), then if PID 1: `bare_init_setup()` +
>   `bare_supervisor_start()`, `wipe_arm()` (`/sys/kernel/wipe/arm` after
>   gate), `bsp_display_start()`, `ui_build()`, loop =
>   `lv_timer_handler()` + power-button poll: short press <400 ms
>   fast-forwards screensaver idle counter to 0; long press >=400 ms opens
>   the PowerOff page.
> - Platform hooks (see `firmware/src/app/qrscan.h`, `ui.h`, `word_reader.h`):
>   camera frames from `/tmp/kern/frame` shm seqlock (header in
>   `components/camera/camd.c:1156`, reader pattern in
>   `components/nexus5/app_video_camera.c` `shm_attach`/`camera_thread`);
>   orientation must match kern scanner conventions (flip both axes as in
>   `capture_entropy.c`); still = center-crop downscale to 240×180,
>   band = rows of the same snapshot downscaled to 480×360;
>   long-exposure via `/tmp/kern/camd-ctl.sock` `E` clamp;
>   `platform_parallel` via pthreads; `platform_backlight` via
>   `bsp_display_brightness_set()`; `platform_reboot_to_bootloader` via
>   existing BCB+IMEM path; `platform_landscape` no-op for v1.
> - Build system (report §4.8): hybrid — PlatformIO (`test`/`sim` envs)
>   stays untouched for host logic/UI reference; the Nexus target is a new
>   CMake target modeled on `components/nexus5/CMakeLists.txt` reusing
>   `toolchain-armhf.cmake`, with Goldfish's pinned deps vendored
>   (LVGL 9.2.2 hash-checked archive, libwally `f7b0a15` amalgamation +
>   its `config/config.h`, upstream quirc), a Nexus `lv_conf.h` merged
>   from kern-nexus's, and `version.h` generated by CMake git-describe
>   instead of `version.py`. Do not add a PlatformIO env for the phone.
> - Image integration: extend `scripts/build-image.sh` (kernel selection
>   from `scripts/env.sh` `kernel_kind_normalize`, `build-deps.sh` for ARM
>   deps, `bootimg.py` packing, sidecar `.img.manifest` with sha256 +
>   fingerprint + pack args, publish to `artifacts/goldfish-nexus-bare-…`).
>   Do not disturb existing `kern-nexus-bare-*` names.
>
> **Verification:** host first — Task 0 sim build + headless scripted
> screenshots (`SIM_SHOTS`), then `pio test -e test` in the pinned venv
> (`requirements/platformio.txt`, copied from upstream), plus
> `scripts/run-tests.sh` for kern regressions; then device: boot timing
> milestones in UART log (PID 1 → fb0 → framebuffer cleared → supervisor
> forked → commit), `verify` shell command, screen-grab screenshots per
> screen, scan/sign/verify flows from `firmware/sim/samples`, Vol+ gate on
> release (hold Vol+ during early gate window; timeout reboots Android),
> power dialog warning with cable attached. Camera is in a dark
> environment — expect dark frames; use sample QR images via the sim
> camera path or printed charts for decode tests.
>
> **UI revisions from sim review (report §4.9, decided):** Home top-right
> version/Update tap becomes a **hamburger menu** with PowerOff, SeedKeeper,
> AnalyzeDevice (optional, much later), Settings (optional, much later:
> brightness, screensaver timeout, session timeout, etc.).  Power button:
> short press <400 ms fast-forwards screensaver idle counter to 0; long
> press >=400 ms opens PowerOff page.  SeedKeeper save lives in Backup menu
> after loading the seed.  New Seed menu is renamed **New/Load Seed** and
> hosts SeedKeeper new and load rows.
>
> **Power-off design (D2, decided):** Goldfish has no lock/PIN; add a
> PowerOff page (can share the `UI_WIPE_CONFIRM` builder/warning style)
> reachable from hamburger PowerOff and long-press power >=400 ms.  On
> confirm: `psbt_clear` + `multisig_clear` + `wallet_wipe`, scrub, then
> `platform_power_off()` (sim: exit; Nexus: scrub framebuffer + exit kern
> child → supervisor wipe reboot).  Existing Forget seed row in Wallet
> options stays forget-only.
>
> **Simulator NFC/SeedKeeper (Phase 1a, before device UI work):** port
> kern-nexus's `components/seedkeeper` + `components/nfc` C stack into the
> goldfish-nexus simulator.  Crypto: either pin host mbedTLS 3.6.7
> (mbedcrypto only; `seedkeeper.c` unchanged, recommended) or patch the
> four crypto wrappers to libwally SHA-256/AES + local HMAC-SHA1.  No
> ESP-IDF shim is required: seedkeeper already has host `/dev/urandom`
> and trace fallbacks; make `nfc_pcsc.c` logging portable.  Add the small
> `kern_ecdh_raw_x` helper over Goldfish's libwally secp256k1.  Build with
> null backend, optional `--pcsc` (`KERN_NFC_BACKEND_PCSC=1` + libpcsclite)
> and a mock/virtual SeedKeeper card backend for headless UI/e2e; keep
> `SEEDKEEPER_SECURE_CHANNEL=1` and port kern's SeedKeeper host tests.
> Host has libpcsclite-dev/pcscd and a CCID reader available on demand
> (attach when running live PC/SC tests).
>
> **NFC/SeedKeeper (required, Phase 1b):** reuse kern-nexus's stack
> unchanged (`kern/components/nfc`, `kern/components/seedkeeper`,
> framed `/dev/bcm2079x` transport, secure channel default-on with
> downgrade latch, PIN-first single presentation). Wire as: **New/Load Seed**
> menu → SeedKeeper new (trusted card generation: temp export/delete,
> 24-word review/load, no passphrase) and SeedKeeper load (card → PIN pad
> patterned on the BIP-85 child keypad → pick mnemonic secret → export →
> `wallet_load`); **Back up** menu after loading the seed → SeedKeeper save
> (offline warning, label defaults to seed fingerprint, tap card, PIN,
> import); **hamburger menu → SeedKeeper** maintenance hub
> (status/memory/identify/list/delete).
>
> Keep Goldfish's security invariants intact (nothing written to flash
> by the app, review rules, no RNG introduction). BBQr input is assumed
> a non-issue for v1 (user researching separately); animated UR covers
> the Sparrow/Dove flows.
>
> **Unified sighash (required, report §4.7):** Goldfish currently refuses
> sighash 0x21 at the review gate, signing and verification are hardcoded
> to ALL (`psbt_review.cpp`). Port kern's unified sighash for segwit-v0
> ECDSA only: allow 0/ALL/0x21 in review; build the spent context from
> every input's best-utxo amount+script; scriptCode claim-derived
> (descriptor for multisig); custom sign/verify branch
> (`ush_sighash` digest, `EC_FLAG_ECDSA|EC_FLAG_GRIND_R`, trailing byte
> 0x21) when any input is unified, existing wally path otherwise; show
> a UNIFIED|ALL chip in review. Transplant
> `kern/main/core/unified_sighash.c` (tagged SHA-256, PSA streaming via
> `crypto_utils` — legacy mbedTLS streaming is wrong on this ARM build)
> and gate on kern's 166 vectors
> (`kern/tools/gen_unified_sighash_vectors.py`) in host tests and on
> device before signing any unified PSBT for real. Taproot unified is
> out of scope (Goldfish refuses taproot inputs anyway).

## Verification note (host baseline)

2026-12-23: PlatformIO pinned venv from
`requirements/platformio.txt` (hash-checked pip install),
then `pio test -e test` in `firmware/` against `ea64363`:
**170 test cases, 170 succeeded** (14 suites, ~82 s). Full log was captured
in the session (`/tmp/opencode/gf/pio-test.log` at the time of writing).
The `sim` env was built and exercised too: `pio run -e sim` succeeded in
38 s (3,545,480-byte binary), and `SIM_SHOTS=/tmp/opencode/gf-shots
.pio/build/sim/program` ran to completion (rc=0) writing **181 PPM
screenshots** (Home, menus, seed entry, backup QR, page scan, PSBT sign,
multisig verify), headless — no X11 required with `SIM_SHOTS` set. This
is the working baseline for Task 0 (sim-first project bootstrap).
