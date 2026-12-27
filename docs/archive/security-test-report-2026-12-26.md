# goldfish-nexus: security testing report (archive reference)

**Prepared:** 2026-12-26
**Subject:** Bitcoin signer firmware — Alby GoldFish ported to the Google Nexus 5
(`eugenesan/goldfish` + the `eugenesan/goldfish-nexus` workshop + the
`eugenesan/linux-msm8974` kernel, branch `qcom-msm8974-7.3.y-wipe`).

This document records *what was tested and how* across several review rounds, so
the testing can be understood, repeated, or extended later. The findings
themselves and their fixes are tracked separately (initial review `G1`–`G16`;
follow-up `F1`–`F7`). The crash/power-off wipe gap has its own document
(`goldfish-nexus-crash-wipe-analysis.md`). Round 4 (section 10) records the
removal of the mbedTLS dependency.

---

## 1. Scope and commits

| Round | Date | goldfish-nexus | goldfish | kernel |
|---|---|---|---|---|
| 1 — initial audit (G1–G16) | 2026-12-25 | `e40bedf` | `ac29842` | `b1e397c` |
| 2 — follow-up (F1–F7) | 2026-12-25 | `a809eef` | `6ab7dd7` | `e769008` |
| 2 — re-verify after fixes | 2026-12-26 | `7583852` | `bf81ab5` | `e769008` (pinned) |
| 3 — re-verify after crash→wipe + RNG | 2026-12-26 | `b17478a` | `6c39671` | `19bb92a` (pinned) |
| 4 — re-verify after mbedTLS removal | 2026-12-26 | `03e9f76` | `ea633f5` | `19bb92a` (pinned) |

Round 3 confirmed the crash→wipe failsafe (F4), the SeedKeeper session-RNG
hardening, and the CI/behaviour changes listed in section 9. Round 4 confirmed
the crypto-provider migration (mbedTLS/PSA removed, replaced by libwally plus a
vendored public-domain SHA-1) in section 10. The round-3 branch was later rebased,
so those changes carry new commit hashes under the round-4 HEADs; the work is the
same.

The published `v0.6.0-rc0` release (built from `2bf9a34`) was also downloaded
and unpacked, and the device `aboot` bootloader from
`bootloader-hammerhead-hhz20h.img` was disassembled (section 6).

**Accepted product decisions (not treated as findings):** unlocked bootloader
kept; no card pairing; no local RNG for seeds (card-only entropy); no valuable
data stored on the device; the unified-sighash `0x21` handling and the
`XBT`/`BTC` notification wording.

---

## 2. Test environment

- x86-64 Linux cloud workspace, no phone attached and no ARM hardware.
- The project targets PlatformIO; its package registry was unreachable here, so
  the simulator, unit tests, and host tests were compiled and linked by hand
  against the project's own sources, using Unity for the unit harness and a
  prebuilt LVGL/libwally dependency set (mbedTLS was part of this set through
  round 3; round 4 removed it — see section 10).
- No ARM cross-toolchain in round 1, so kernel options were read from the
  Kconfig sources; in round 2 the configuration embedded in the *published
  release kernel image* was extracted and inspected directly.
- Disassembly: capstone 5.0.7 (ARM/Thumb).

Because the harnesses were hand-built, compiler flags may differ slightly from
the project's CI. Where a result depends on running the project's own code
unmodified (unit, e2e, host tests), that is noted; where it depends on a
custom attack harness, the harness is described so it can be rebuilt.

**Evidence levels used below:**
- **Reproduced** — demonstrated by running code on the PC.
- **Confirmed in the release** — read from the published artifact itself.
- **By reading** — concluded from source or disassembly without execution.

---

## 3. Test suites run (project's own tests)

Run against the current HEADs (round 3: `b17478a` / `6c39671`). The e2e and GPT
host tests were re-run in round 3 after the SeedKeeper RNG/ECDH source changes;
the unit count is from the equivalent firmware/test tree (unchanged in round 3).

| Suite | Count | Result |
|---|---|---|
| Unit (Unity) | 183 | 0 failures |
| End-to-end (simulator + pytest) | 133 collected | 0 failures |
| Device-verify host tests (partition/GPT) | incl. 2 new | pass |
| SHA-256 startup self-test | 1 | pass |

The e2e count is what the hand-built simulator collects and runs (133, all
passing). The project records **136**; the ~3-test gap is target- or
screenshot-dependent cases this simulator build does not exercise (one case,
`test_forget`, also skips at runtime because the simulator's memory can't be
read under the sandbox's `ptrace_scope`). A hang/lockup guard suite
(`test_hang_guards.py`) is included in the 133.

Unit suite breakdown (183): `test_address` 15, `test_amount` 1, `test_bip85` 5,
`test_entropy_check` 8, `test_multisig` 23, `test_page_reader` 16, `test_psbt`
54, `test_qrscan` 9, `test_seed_create` 11, `test_seedqr` 9,
`test_unified_sighash` 1, `test_ur` 9, `test_wallet` 9, `test_washer` 4,
`test_word_reader` 6, `test_seedkeeper` 3.

The e2e count rose from 133 (round 2, pre-fix) to 136 after the fixes, the three
added tests being the SeedKeeper security regressions described in 5.1.

---

## 4. The simulator and UI attack harness

Most SeedKeeper attacks are about *timing and card identity across a live NFC
session*, which can only be exercised with the worker threads running. Two
harnesses were built:

**4a. Headless threaded UI harness.** The firmware's `app` layer (UI state
machine, SeedKeeper card worker, wallet) was compiled with the worker threads
enabled (`GOLDFISH_NEXUS_WORKERS`) against a *mock NFC reader*. The mock exposes
controls the real card cannot: present/remove a card, swap between two distinct
cards (different authentikeys/fingerprints), replay a previous handshake, inject
a dropped link after login, and delay responses. Instrumentation counts, per
card, how many times a PIN or a save was actually sent to it. Attacks drive the
real UI (tapping real on-screen buttons by text) and then assert on those
counters — i.e. "did the firmware send the PIN to a card the user rejected?".

**4b. Full LVGL simulator.** The complete firmware simulator was hand-built with
X11/LVGL so the project's own `pytest` end-to-end suite could run against it
unmodified. The e2e tests tap buttons, read the screen, and issue dev-shell
commands (card swap, home, etc.).

---

## 5. Attack catalogue

Each attack is listed with what it targets, how it is constructed, and the
result on old vs. fixed code.

### 5.1 SeedKeeper card-identity and session attacks

| # | Attack | Construction | Old code | Fixed code |
|---|---|---|---|---|
| A1 | **Handshake replay** (`G1`) | Record a card's secure-channel handshake reply and replay it from a second mock card that lacks the private key. Targets the fact that the applet's handshake signature does not cover the host public key. | **Reproduced** — replayed reply accepted | Fails — live `EXPORT_AUTHENTIKEY` (0xAD) proof must recover to the pinned authentikey |
| A2 | **Card swap on reconnect** (`G2`) | Identify card A, then present card B on the reconnect/login. | **Reproduced** | Fails — session fingerprint re-checked |
| A3 | **Cancel-then-late-card on save** (`G3`) | Start a save, Cancel while waiting, let the card arrive afterwards. | **Reproduced** — save proceeded | Fails |
| A4 | **Cancel during read, then load** (`G3`) | Cancel during a card read and immediately load a local seed; check the cancelled worker does not resurrect. | **Reproduced** | Fails |
| A5 | **Rejected card still gets the PIN** (`F1`) | Present an unfamiliar card, reach the "Check card" screen, press **Cancel** (or use standalone Identify), then try again. Earlier code marked the card "identified" as soon as it was *read*, so the retry skipped the check and sent the PIN. Also tested: a different genuine card after one was accepted. | **Reproduced on round-2 code** — PIN sent to the rejected card | Fails — acceptance only on **Send PIN**; Cancel forgets; a different card is refused then re-shown. Three e2e regressions added (`test_seedkeeper_rejected_card.py`) |

A5 was the main new finding of the follow-up. Its three regression tests fail on
the pre-fix tree and pass on the current HEAD.

### 5.2 Measurement / partition-table attacks

| # | Attack | Construction | Old code | Fixed code |
|---|---|---|---|---|
| B1 | **Crafted GPT** (`G4`) | A host program feeds `device_verify` synthetic disk images with corrupted or inconsistent primary/backup GPTs, bad CRCs, out-of-range entries. | **Reproduced** — some malformed tables accepted | Fails — both tables' header+entries CRC, equality, range and duplicate-name checks enforced |
| B2 | **Bootloader name alias** (`F3`) | A rogue partition entry whose name is `recovery` only in the low bytes of each UTF-16 unit (high byte set), placed earlier in the table. The bootloader (which keeps only the low byte and takes the first match) selects it; the verifier read full UTF-16 and saw a different name. The real recovery image's logical hash still matched, so the baseline passed. | **Reproduced on round-2 code** — `ok=1`, genuine-looking hash while the bootloader would boot the rogue image | Fails closed — `ok=0`, measurement refuses; verifier now rejects any high byte and compares names up to the terminator as the bootloader does. Two host tests added |

B2's confirmation against the real device bootloader is in section 6.

### 5.3 Boot-flow / RAM-residue checks

- Missed Vol+ gate powers off (through the wipe) rather than booting Android
  (by reading). The gate window was later shortened to 3 s (section 9).
- Release build never writes flash (by reading).
- Framebuffer scrubbed before power-off (by reading).
- **Crash / panic / lockup RAM wipe (F4): implemented and hardware-validated**
  (vendor, 2026-12-26). The panic notifier now does a direct, atomic-safe warm
  reset (pre-mapped IMEM reason + `PS_HOLD`) instead of the unsafe
  `kernel_restart()`, and soft/hard lockup detectors with panic-on-lockup turn a
  total hang into a panic that reaches the same reset. A kernel test trigger
  (`/sys/kernel/wipe/test`, cases `irq` and `hang`) drove the validation. Runs
  recorded: sysrq panic → recovery wipe boot → wiped → verified → blink → power
  off; hard-IRQ panic → warm reset; `local_irq_disable` hang → hardlockup
  detector → panic → direct reset; hard-lockup → recovery wipe end-to-end. Full
  analysis in `goldfish-nexus-crash-wipe-analysis.md`. Not reproduced here (no
  hardware); the code paths were read and the e2e hang-guard suite runs green.

---

## 6. Bootloader binary analysis (F3 confirmation)

To confirm B2 reflects the *actual* LG bootloader rather than the public LK
source, the device bootloader package was analysed.

1. `bootloader-hammerhead-hhz20h.img` is a `BOOTLDR!` container; unpacked into
   six images: `sbl1`, `tz`, `rpm`, `aboot`, `sdi`, `imgdata`.
2. `aboot` (the LK "little kernel", the stage that parses the GPT and resolves
   `recovery`/`boot`) carries a Qualcomm MBN header: loads at `0xf900000`,
   code `0x513c4` bytes, signed (signature at `0xf9513c4`). The code payload
   begins 40 bytes in.
3. It is **stock Qualcomm `partition_parser.c`** — the source path string
   `platform/msm_shared/partition_parser.c` and the GPT error strings are
   present verbatim.
4. Disassembly (ARM) located the partition-name decode at two sites
   (`0xf90537c`, `0xf906260`), identical:

   ```
   mov   r3, #0                 ; n = 0
   ldrb  r2, [base, r3, lsl #1] ; r2 = UTF16_name[n*2]  -> low byte only
   strb  r2, [dst, r3]          ; name[n] = r2
   add   r3, r3, #1
   cmp   r3, #0x24              ; 36 = MAX_GPT_NAME_SIZE/2
   bne   loop
   ```

   The high byte of each UTF-16 unit is read past and discarded — exactly the
   behaviour B2 exploits.
5. The name comparator (`0xf91d3f8`) is `strncmp` (length in `r2`, returns 0
   when exhausted), i.e. a length-bounded prefix match, as in stock LK.

**Not fully traced:** `partition_get_index`'s first-match loop (its call site is
in a Thumb region that was awkward to pin down). The decode and the comparator —
what the attack and the fix depend on — are confirmed. Signatures were not
verified; the analysis is of the code payload only.

**Conclusion:** `F3` is real on the actual device, and the same parse/compare
path resolves both `recovery` and `boot`, so the fix (which validates the whole
table before resolving any name) protects both.

---

## 7. What was NOT tested (honest gaps)

- **Anything on a phone.** No boot, no flashing, no NFC with a real SeedKeeper
  card. The project's own `status.md` records a separate hardware validation
  (camera scanning on the release kernel, SeedKeeper, battery/charger on
  2026-12-26); that is the vendor's record, not reproduced here.
- **Crash/panic → RAM wipe.** Now implemented and hardware-validated by the
  vendor (section 5.3). Not independently reproduced here, as it needs a phone.
- **ARM builds and the reproducible-build pipeline.** The release image's
  embedded kernel config was inspected, but no image was built here, and the CI
  attestations were not verified.
- **Camera drivers.** `F2` (release kernel missing `CONFIG_UNIX`) was found from
  the published image's config and fixed in the config; the end-to-end camera
  path was not built here (the vendor reports it hardware-validated).
- **Screenshot comparison** (228 deterministic screenshots in CI) was not run.
- **Fuzzing** of the PSBT/UR/address parsers and of upstream or third-party
  (libwally, LVGL, quirc, SeedKeeper applet) code.
- **Physical / side-channel / supply-chain** attacks beyond the GPT and
  bootloader-selection logic.

---

## 8. Reproducing this testing

1. Clone all three repos at the commits in section 1; point
   `goldfish-nexus/goldfish` at the fork clone; keep the kernel at the pinned
   commit (`components/nexus5/kernel-commit`).
2. Build the dependency set (libwally, LVGL for host; no mbedTLS from round 4 on).
3. Unit tests: compile each `firmware/test/test_*` against the app sources with
   Unity; run.
4. e2e: build the LVGL/X11 simulator; point the pytest suite at it
   (`GOLDFISH_NEXUS_SIM_BINARY`); run.
5. Attacks A1–A5: build the threaded UI harness with the mock NFC reader and the
   per-card PIN/save counters.
6. Attacks B1–B2: build the `device_verify` host test with crafted disk images
   (including the high-byte `recovery` alias).
7. Bootloader: unpack the `BOOTLDR!` image, take out `aboot`, disassemble from
   `0xf900000`.

The attack harnesses live outside the repo; the unit/e2e/host tests are the
project's own and are the canonical regressions going forward.

---

## 9. Round-3 changes (2026-12-26) beyond the F-findings

Changes made alongside the crash→wipe work, noted for the record:

- **Crash→wipe failsafe (F4)** — kernel `de73122` (direct panic reset),
  `19bb92a` (test trigger), nexus `3ec9365` (lockup detectors with
  panic-on-lockup). Hardware-validated. See section 5.3 and the crash-wipe doc.
- **SeedKeeper session RNG hardening** (nexus `5c42b56`). The secure-channel
  session randomness (ECDH ephemeral / context blinding) now comes from the
  device hardware RNG: `seedkeeper_random_bytes()` reads `/dev/hwrng` →
  `/dev/hw_random` and **fails closed** on target (the host simulator falls back
  to `/dev/urandom` so tests run). This hardens the channel randomness; it does
  **not** change seed generation, which remains card-only entropy by design. The
  raw-ECDH helper was renamed (`kern_wally.c` → `seedkeeper/seedkeeper_ecdh.c`).
  Verified: full e2e still green after the change.
- **Vol+ startup gate shortened to 3 s** (nexus `4b5b4c3`). A behavioural/UX
  change to the window for holding Vol+ to start the signer. The gate's
  fail-safe behaviour (a missed gate powers off through the wipe, never boots
  Android) is unchanged.
- **CI reproducibility approach changed** (nexus `5d6c48d`, `00d3762`). The
  two-independent-CI-build matrix was replaced by a single CI release build
  (with ccache, pinned Ubuntu snapshot toolchain) whose artifact is validated by
  comparing a **local clean build's** SHA-256/logical hash against the CI
  artifact/manifest. This is a sound trade: the local and CI builds share no
  ccache, so the cache cannot make them falsely agree, and a local-vs-CI match
  is a stronger independence test than two jobs on the same CI infrastructure.
  The cost is that the comparison is now a manual developer step rather than an
  automated gate; the project recorded performing it (two clean builds matched,
  2026-12-26). Releases are now published as **pre-release**, which correctly
  marks rc artifacts as not-for-production.
- **Docs** — the project folded versions of this report and the crash-wipe
  analysis into its own `docs/` tree (nexus `b09ae43`).

None of these introduced new attack surface: the lockup detectors and test
trigger are local, the hardware RNG only strengthens channel randomness, and the
battery/power-supply drivers added earlier carry no network path.

---

## 10. Round-4 changes (2026-12-26): mbedTLS removed

The project depended on mbedTLS 3.6.7 for SHA-256, HMAC-SHA1, and AES-CBC. With
mbedTLS 3.6 LTS ending in March 2027 and the mbedTLS TLS/X.509 side being wound
down, and with libwally already a core dependency, the crypto provider was
replaced (goldfish `ea633f5`, nexus `03e9f76`).

### What changed

- A shared facade now lives at `components/crypto` (`crypto_utils.{c,h}`), used by
  both repos, exposing `crypto_sha256*` (one-shot + streaming), `crypto_hmac_sha1`,
  and `crypto_aes_cbc_encrypt/decrypt`.
- **SHA-256**: the facade's self-contained portable software implementation is now
  the only backend. The `GOLDFISH_USE_PSA` branch and all PSA use were removed.
- **HMAC-SHA1**: a generic HMAC over a vendored **Steve Reid public-domain SHA-1**
  (`components/crypto/sha1.c`). This differs from the original plan (which named
  the mbedTLS Apache-2.0 `sha1.c`); public domain is MIT-compatible and carries no
  attribution/NOTICE obligation, so it is a cleaner choice.
- **AES-CBC**: libwally's `wally_aes` raw block (ctaes, constant-time) with manual
  CBC chaining, no padding, in-place IV update matching `mbedtls_aes_crypt_cbc`.
  Temporary key material (AES schedule, HMAC ipad/opad, SHA-1 state) is scrubbed.
- `device_verify.c` and `seedkeeper.c` were repointed from mbedTLS to the facade;
  `unified_sighash.c` already used `crypto_sha256*` and was unchanged.
- mbedTLS and PSA were removed from the sources and the build
  (`CMakeLists.txt`, `build-deps.sh`, `env.sh`, the ARM/host dependency set, and
  `test_sha256.c`). The only remaining textual mention is `components/crypto/README.md`.

### Verification performed (reproduced, this round)

The migration was proven by provider-independent tests plus re-running the crypto
consumers on the new facade:

| Check | Result |
|---|---|
| Crypto KAT suite (`components/crypto/test/test_crypto.c`): SHA-256, SHA-1, HMAC-SHA1, AES-128-CBC, BIP340 tagged, incl. streaming million-a | pass |
| `device_verify` measurement on the facade (clean image) | valid hash produced |
| GPT high-byte alias attack (B2 / F3) on the facade | still fails closed (`ok=0`) |
| `unified_sighash` unit suite on the facade | pass |
| `seedkeeper` unit suite (HMAC-SHA1 + AES-CBC path) on the facade | pass |

The vendor additionally reports the suite was run dry (host/simulator) and on real
hardware. The migration approach was test-first and single-sweep: provider-
independent KATs and golden fixtures captured from the pre-migration build, run
green there, then the one-sweep swap, then the identical suite run green — no two
providers ever linked together.

### Build / release hardening in the same batch

Alongside the crypto work (not security findings, noted for completeness, by
reading): a pinned complete toolchain dependency closure so apt enforces exact
versions (`fde2e80`), a `release.sh` prep/push/verify/promote flow (`403c13a`),
the CI verify split into a `gh` fetch stage and a local verify stage (`4fac757`),
a release string made independent of git clone depth/tags (`bf2d20a`), and a
busybox update to 1.38.0 (`6f6065e`). The toolchain-closure pinning in particular
strengthens the reproducible-build independence discussed in section 9.

**Net:** the mbedTLS dependency and the entire mbedTLS/TF-PSA-Crypto maintenance
question are gone; the crypto primitives are now libwally plus ~300 lines of
frozen, public-domain SHA-1/HMAC and a small CBC wrapper, all covered by standard
known-answer tests.
