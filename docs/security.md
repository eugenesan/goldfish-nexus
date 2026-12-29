# Security model, limitations and secure use

**Scope:** the Nexus 5 device firmware of goldfish-nexus: `components/nexus5`,
`components/goldfish`, `components/camera`, `components/nfc`,
`components/crypto`, `components/seedkeeper`, the goldfish firmware fork changes
(`goldfish/firmware/src/app/{ui,seedkeeper_card,qrscan,psbt_review,unified_sighash}*`),
the Nexus kernel configs (`components/nexus5/kernel-configs/7.3*.config`), the
shared-kernel wipe/PON changes in `../linux/arch/arm/mach-qcom/wipe.c`, and the
image build/publish scripts.

**Out of scope:** the Dove companion app, desktop simulator/dev tooling as
deployed code, hardware/physical attacks, upstream build authenticity, and
the inherited upstream Goldfish core (wallet, PSBT parser, UR/QR decoders,
word reader) beyond the deviations recorded in [`design.md`](design.md).
Those are not re-audited or fuzzed here.

**Status:** this is the project's own security review, prepared as the
starting point for an external audit — not an external audit result.  It
incorporates the kern-nexus audit findings and follow-up review and records
what carries over, what is different on the stateless Goldfish port, and
what remains accepted risk.

## 1. Trust model and hardware limits

- **Boot chain:** the hammerhead SoC chain (PBL → SBL1 → TZ/RPM → `aboot`/LK)
  is OEM-signed, but LK does **not** authenticate the `boot` or `recovery`
  images.  The project installs the release image in `recovery` by default
  and leaves `boot` untouched; flashing the release image to both `boot` and
  `recovery` is an optional mitigation when choosing to remove Android (see
  §3/§4; never flash a dev image to `boot`).  The bootloader is **unlocked**:
  anyone with physical USB
  access can `fastboot boot`, `fastboot flash` or `fastboot erase`.
  Locking (`fastboot oem lock`) blocks fastboot on this device but does not
  add image authentication (the device lacks signed-kernel/AVB support), and
  it would block the trusted RAM-boot verification procedure below; the
  project does not treat a locked bootloader as a trust boundary.
- **Co-installed Android:** the untouched `boot` partition boots stock
  Android on a plain power-on.  Root on that Android can write flash
  (including `recovery`), load the modem (radio partition firmware) and
  persist across signer uses.  A device trusted with real funds should be a
  dedicated signer unit with Android neutralized/removed (see §4); a daily
  Android phone with the Goldfish image in `recovery` is a convenience setup,
  not a hardened one.
- **No hardware root of trust / TEE:** there is no secure element or
  hardware-backed key on the phone side; all signer code runs as root in one
  Linux userland.  SeedKeeper card security is the card's own; the card is
  treated as a trusted external device (§4).  Modem/radio and
  TrustZone/QSEECOM posture (drivers off, what stays uninitialized and
  untouched, implications) is detailed in [`hardware.md`](hardware.md).
- **Physical attacker:** fastboot RAM dumping/flashing, EDL, chip-off, a
  10-second power-button reset, battery pull, or holding Volume-Down during
  a reboot are outside what software on the device can prevent.  Tamper
  evidence rests on external hash comparison and physical custody.
- **Build host:** release artifacts are trusted only as far as the trusted
  build/verification host.  Source archives are SHA-256 pinned and release
  builds are reproducible under the toolchain recorded in the manifest.
  CI builds once with ccache enabled and the pinned Ubuntu 26.04 snapshot
  toolchain (`scripts/setup-toolchain.sh`); validation is by comparing
  a local clean build of the same tag/commits using that toolchain against
  the CI artifact/manifest image SHA-256 and logical hash (see §3.8).  The
  base runner image is not digest-pinned, so local reproduction should run
  the same script or match the manifest's toolchain versions.

## 2. What is in place

- **Stateless signer:** seed, keys, passphrase, PSBT and settings live in
  RAM only.  Settings (brightness, screensaver, session timeout) reset on
  every boot.  Release images do not mount or read device storage; there is
  no `/data` mount, no persist partition handling, and nothing writes to
  flash in release builds: neither the app, the kernel wipe boot, nor PID 1
  touches the bootloader control block (BCB) or any other flash page.
  `misc` is read only for the lock byte by `device_verify`; dev builds keep
  explicit shell `reboot` BCB helpers (dev-only).  Stale BCB commands left
  by Android/TWRP/fastboot remain a bootloader concern: clear the first BCB
  page once from a dev image/TWRP if the unit shows a recovery/gate loop
  (never erase the whole `misc` partition: the lock byte is at `+0x4010`).
- **No network / minimal target:** Wi-Fi, Bluetooth and cellular drivers are
  excluded by the kernel config banlist; the kernel modem loader
  (`MSM_PIL_MSS_QDSP6V5`) and mainline Q6V5/QSEECOM/WCNSS/APR symbols are
  banned; NFC (BCM2079x) is the only wireless interface.  Release kernel
  disables network protocol families (IPv4/IPv6, packet; local unix sockets stay for the camera process),
  USB host/gadget/HID, serial SysRq, BPF, kprobes, user namespaces,
  io_uring, PCI, ATA/SATA/NBD and Android Binder; a minimal `CONFIG_NET`
  core remains only because the NFC driver's Kconfig entry lives under
  `net/nfc/Kconfig` (see `hardware.md`).  No Python or MicroPython runs on
  target.  Release builds have no serial shell, no busybox, no selftests,
  no ACM endpoints, no UI command hooks; debugfs is not mounted.
- **RAM handling and wipe:** `mlockall`, non-dumpable process,
  `INIT_ON_FREE` + `INIT_ON_ALLOC`, framebuffer scrub before power-off and
  clear at boot.  The app runs as a child of a small PID 1 supervisor; on
  power-off the child exits (pages zeroed on free), the supervisor kills the
  remaining children, waits a grace period, then requests `POWER_OFF`.  The
  kernel intercepts it, writes the persistent-RAM wipe marker (with
  preemption pinned across write/cache-flush) and warm-reboots into
  `recovery`; the wipe boot zeroes free RAM and unattached CMA, clears the
  marker, programs the PMIC shutdown path, blinks the notification LED
  (sampled post-wipe verification gates the ~2.4 s completion signal)
  and powers off.  The marker is armed by the app at every start after the
  Vol+ gate; release shows a permanent "WARNING: RAM wipe unavailable" on
  Home if arming fails, and the build gate requires wipe/INIT_ON_* options
  and wipe source.  Confirmed power-off is independent of the fingerprint
  worker (never waits for/joins the flash scan).  A release-kernel
  panic/oops marks RAM and directly forces a warm recovery reset from the
  panic notifier (pre-mapped IMEM recovery reason + QCOM PS_HOLD drop, with
  `PANIC_TIMEOUT=1` fallback; no blocking `kernel_restart()` in atomic panic
  context).  Hard-IRQ/atomic panics and hard/soft lockups therefore use the
  same direct warm-reset path: `CONFIG_SOFTLOCKUP_DETECTOR`,
  `CONFIG_HARDLOCKUP_DETECTOR_BUDDY` and panic-on-lockup are enabled in both
  kernels (the buddy detector compares per-CPU hrtimer-interrupt counters
  and sends an NMI/backtrace before panicking; no hardware watchdog driver
  is required).  Userspace marker arming programs PM8941 PON PS_HOLD type to
  WARM_RESET; the wipe boot programs SHUTDOWN before powering off.  Session
  timeout in release
  builds defaults to 300 s (wipes and powers off); the screensaver (60 s)
  closes camera pages.
- **SeedKeeper/NFC:** real SeedKeeper C stack over NFC-A ISO-DEP polling
  only (no listen mode).  Cards without a secure channel are refused;
  plaintext mode is refused.  The handshake's authentikey signature is
  recovered and proven live by an encrypted EXPORT_AUTHENTIKEY (0xAD)
  round-trip through the fresh ECDH session (a replayed handshake reply
  cannot answer it); the first login in a boot shows the card's words/ID/
  full SHA-256 on a "Check card" screen.  Only **Send PIN** accepts that
  fingerprint; **Cancel** forgets it, and standalone Identify does not count
  as acceptance.  The accepted fingerprint is required at login; a different
  card is refused once and shown for checking again.  Reconnects after a link
  loss require the same card fingerprint (no PIN/seed/delete to a swapped card);
  Cancel calls `kern_nfc_cancel`, sets the transport cancel hook, checks
  cancellation before PIN/write/delete, and card results are applied on the
  UI thread only if still current (wallet load/new seed moved out of the
  worker).  Export signatures are verified; PIN copy and secret/SC buffers
  are scrubbed (compiler-proof); camera frame/crop use anonymous memfds (no
  /tmp file); card listing supports up to 128 secrets.  Identification shows
  4 BIP39 words plus a 16-hex ID and full SHA-256 (words are a convenience;
  compare full SHA-256), with a volatile NEW CARD marker; the PIN is sent
  only inside the secure channel.  Card maintenance stays in the same secure
  channel: blank-card setup (`0x2A`) requires fresh `0x81` handshake + Check
  card confirmation (blank applets refuse `0xAD` until setup), validates PIN
  locally, and generates three independent 16-byte discarded values via the
  fail-closed random source before any APDU (no deterministic/known PUK;
  no PIN recovery); Change PIN (`0x44`) preserves secrets and burns one PIN
  try without automatic retry on wrong current PIN; Factory reset (v0.2 only,
  two confirmations) is the burn method: prompted wrong PIN tries to blocked,
  then prompted wrong PUK tries to `FF00`, stage/tries re-derived from
  GET_STATUS, correct PIN/PUK aborts, interrupt/cancel leaves the card
  reusable, and `setup_done=0` is confirmed after reset.  There is no
  PIN-unblock UI; the PUK is never stored or displayed (Card info shows only
  PUK tries).  Counter-burning APDUs are never blindly resent after link
  loss (GET_STATUS is re-read); PIN/PUK/random buffers are scrubbed on exit
  paths and setup inputs are cleared on cancel/error/result.  Host
  provisioning (`scripts/seedkeeper-provision.py`) is host-only, verifies the
  pinned CAP SHA-256 from the hash-verified artifact cache, refuses
  non-virgin/unverified cards, fails closed on GP auth and warns loudly that
  default PIN `123456` is public knowledge and must be changed on the signer
  before loading real secrets; host dependencies are fetched via pinned
  URL+SHA-256 into `artifacts/downloads/` and Python packages are installed
  only from verified local files with pip `--no-index` (no PIP URL installs or
  APT caching).  The card
  remains trusted at the physical level (no pairing enforcement; see §3.5).
- **Seeds / randomness:** no local RNG is used for seed generation; entropy
  comes from physical dice rolls, coin flips, drawn/typed words, or the
  SeedKeeper card's generator (card-new).  SeedKeeper session randomness
  (ephemeral ECDH key and IVs) and secp256k1 blinding read the Qualcomm
  hardware RNG `/dev/hwrng` directly (the target fails closed if no hardware
  RNG node is available; host sim/tests fall back to `/dev/urandom`).  It is
  never mixed into seed entropy.
- **Transaction review:** strict upstream review rules (every input belongs
  to the seed, change only if re-derived, amounts/fees verified, native
  segwit P2WPKH / `wsh(sortedmulti)` only).  Unified sighash `0x21` is
  accepted only for segwit-v0 ECDSA inputs, with script code derived from
  the descriptor claim (not from PSBT-supplied scripts); review shows
  `UNIFIED|ALL`; the 166-vector table gates the implementation.
- **Cryptographic primitives:** the shared `components/crypto` facade provides
  software SHA-256, RFC 2104 HMAC-SHA1 over vendored public-domain Steve Reid
  SHA-1 (required only by the SeedKeeper applet secure channel), and raw
  AES-128-CBC over libwally's `wally_aes` block primitive (no padding, IV
  updated to the last ciphertext block).  mbedTLS/TF-PSA-Crypto/PSA is not
  linked or vendored; HMAC pads, SHA-1/SHA-256 state and AES temporaries are
  scrubbed after use.  Host KATs (RFC 2202, FIPS 180-1, NIST SP 800-38A,
  BIP340 tagged hash) plus golden `device_verify` digests guard the
  implementation, and dev `--selftest sha` exercises the same primitives on
  the Nexus 5.
- **Device verification (About → Analyze Device):** validates GPT strictly
  (CRC32 of both headers and entry arrays, primary/backup entries identical,
  unique names, in-range entries) and computes logical boot/recovery hashes,
  bootloader-chain hashes (`sbl1`, `sbl1b`, `rpm`, `rpmb`, `tz`, `tzb`,
  `sdi`, `aboot`, `abootb`, `laf`), full GPT hashes and the lock flag.  The
  whole-device fingerprint (domain v2) combines GPT, aboot, bootloader
  chain, boot/recovery and lock.  The page shows **Device fingerprint**,
  **Recovery (logical)** and **Boot (logical)** with full SHA-256 (four
  words are convenience only); any read/hash/GPT failure shows
  "Measurement incomplete" and no fingerprints (power-off shows
  "Measurement incomplete" instead of words).  The page text states:
  "Device fingerprint (also shown on Power off page) represent the
  aggregate state of the device. Please see documentation for details."
  Validation of the trusted copy requires freshly flashed or
  `fastboot boot`ed release firmware (see the baseline method in §4).  GPT
  validation rejects high-byte/non-ASCII partition names and duplicate names
  matched the way the Qualcomm bootloader compares them (up to the
  terminator), protecting both `boot` and `recovery` name resolution against
  the partition-name alias described in §5.2 F3.
- **Kernel/build hardening:** kernel modules and Android RAM console are
  off; release kernel disables `CONFIG_DEVMEM`, `CONFIG_DEVPORT`,
  `CONFIG_DEBUG_FS`, `KALLSYMS_ALL`, USB/HID/gadget, serial SysRq, BPF,
  kprobes, user namespaces, io_uring, PCI, ATA/SATA/NBD, Binder and network
  protocol families, and enables `HARDENED_USERCOPY`,
  `SLAB_FREELIST_RANDOM/HARDENED`, `SECURITY_DMESG_RESTRICT`,
  `INIT_STACK_ALL_ZERO`, `PANIC_ON_OOPS` (`PANIC_TIMEOUT=1`).  The build
  gate also requires `CONFIG_POWER_SUPPLY`, `CONFIG_BATTERY_MAX17040`,
  `CONFIG_CHARGER_QCOM_SMBB`, `CONFIG_CHARGER_BQ24190`, `CONFIG_EXTCON` and
  `CONFIG_EXTCON_QCOM_SPMI_MISC` so the release battery/charger status cannot
  silently disappear under config trimming.  The release
  boot cmdline is quiet (`loglevel=3`, no earlycon); dev keeps debug
  interfaces and `loglevel=7`.  Dependency archives are SHA-256 pinned; a
  manifest is written only by `--clean` builds and records commits, kernel
  config, `SOURCE_DATE_EPOCH` and gcc/ld/make/python toolchain identity;
  fixed build timestamp/user/host, normalized initramfs mtimes and
  `gzip -9n` are used for reproducibility.
- **Dev vs release:** dev images are deliberately insecure (autostart
  without the Vol+ gate, serial shell + busybox + ACM shell/transfer/log
  endpoints, selftests, UI command FIFO, session timeout off, no power-off
  wipe-intercept kernel).  Use dev images only for development/diagnostics,
  never with real funds; the trusted RAM-boot verification uses the verified
  release image.

### Startup gate (release)

The release image starts only if the physical Volume-Up key is held during
`bare_vol_gate()` in PID 1 setup, immediately after proc/sys/devtmpfs mounts
and cmdline parsing and before the fb0 wait/app startup.  The default window
is **3000 ms** (`goldfish_bare.gate_ms=<n>` overrides it for diagnostics;
dev images use `goldfish_bare.autostart=1` and skip the gate):

- **Counting starts** at entry to `bare_vol_gate()`.  Measured on the Nexus
  5 with Linux 7.3, that is about 3.5 s after kernel start and about 0.9 s
  after the `lm3630a` backlight probe changes panel intensity — the visible
  boot cue.  The first UI frame (Home) appears about 1.5 s after Vol+ is
  accepted (about 2 s after the cue if Vol+ is held from the cue).
- **Counting ends** immediately on the first held/pressed Vol+ (`EVIOCGKEY`
  and `KEY_VOLUMEUP` event checks), or at the 3 s deadline.  A key held from
  power-on is caught by the by-name lookup and level re-check.
- **On timeout** PID 1 clears the framebuffer and requests kernel
  `POWER_OFF`.  On the release wipe kernel this writes the persistent RAM
  wipe marker, warm-reboots into the **recovery wipe image**, wipes free
  RAM/CMA, verifies sampled pages, blinks the notification LED and powers
  off.  It never restarts the boot partition, so a missed gate cannot fall
  through to Android or enter a boot loop when the release is installed in
  both `boot` and `recovery` (and an uninitiated user sees a brief
  wipe/power-off, not the signer).
- If the gpio-keys device cannot be opened within the window, the gate
  fails open and starts Goldfish so the phone does not wedge.  The gate is
  an accidental-activation/UI filter, not authentication: holding Vol+
  continuously from power-on still passes.

## 3. Limitations and accepted residual risks

1. **No firmware authentication on the device (unlocked bootloader).**  A
   swapped `recovery` image can display any fingerprint, words or behavior.
   Runtime Analyze/fingerprint matching is tamper-evidence only, assuming
   physical access was restricted: a changed fingerprint means stop, while a
   matching one is not proof against replaced firmware.  The trusted check is
   RAM-booting the verified release image from a trusted computer, plus
   external hash comparison (§4).  If access was not restricted or tampering
   is suspected, assume tampering and repeat the baseline procedure.  Fastboot
   RAM dumping/flashing, EDL, chip-off and physical resets bypass all
   on-device measures.
2. **Physical attacker / RAM persistence.**  Reserve-memory carves (camera
   ION/CMA allocations, display reserved regions) are not covered by the
   kernel free-RAM wipe; the framebuffer is scrubbed by the app before
   power-off and cleared at boot.  Crash/panic, a 10-second hard reset,
   battery pull, or removing USB/power mid-wipe can leave RAM unwiped until
   a later signer boot (the armed marker is honored only by the goldfish
   kernel; the next boot may be Android, which can reuse/overwrite RAM).
   Holding Volume-Down during the wipe reboot or unlocking the bootloader to
   `fastboot boot` a dumper skips the wipe entirely.  Powering off with USB
   attached can enter the bootloader's charger boot path (Android kernel);
   the power-off page warns; disconnect USB before powering off.  **Crash /
   unexpected-behavior mitigation:** a normal wipe power-off performs a
   short second (wipe) boot and signals completion with a few quick
   notification-light blinks before powering off.  If that second boot with
   the completion blink does not occur (or there is an unexpected reboot or
   panic), assume the wipe failed and treat RAM as potentially unwiped:
   perform another firmware boot and power off normally (another power-off
   cycle triggers the wipe), or force the bootloader with Volume-Down + Power
   and choose **Power off** there, without a charger attached.  Do not boot
   Android or leave the unit running with the old RAM contents.  Flashing the
   release image to both `boot` and `recovery` is recommended so Android
   cannot start in this failure path.  The panic direct-reset path was
   hardware-validated 2026-12-26 (sysrq panic -> warm recovery reset -> marker
   wipe boot with sampled verification OK, completion blink and powerdown).
   The lockup detectors were also hardware-validated (hrtimer hard-IRQ panic
   -> direct warm reset; `local_irq_disable` hang -> CPU3 buddy detector
   hard-LOCKUP on CPU0, NMI timeout -> panic -> direct warm reset).  Detection
   can take roughly 8 s plus the 10 s NMI timeout when the stuck CPU cannot
   acknowledge the NMI.  A fault that also disables the detector CPUs or
   hangs before the detector starts still has no hardware watchdog backstop
   (`CONFIG_WATCHDOG` remains off; see §6).
3. **Co-installed Android is the user's choice.**  Root malware on the
   Android `boot` partition can rewrite `recovery`, read flash, and load the
   modem.  This is accepted only for low-value/convenience use; do not rely
   on a dual-purpose phone for high-value seeds.  Recommended mitigation when
   co-existence is chosen: flash the release image to **both `boot` and
   `recovery`** (removes Android's boot path; never flash a dev image), or
   otherwise neutralize Android.  Boot-hygiene: start the signer only from a
   complete power-off with USB disconnected (hold Vol+), not from a
   running/crashed Android or charger boot.  With the signer on both
   partitions both normal and recovery boots reach the signer; the Vol+ gate
   still applies.  An uninitiated user who just powers on sees Android (if
   only `recovery` was replaced) or a missed-gate wipe/power-off that looks
   like a broken recovery/boot (if both `boot` and `recovery` were
   replaced), not the signer; an advanced user knows to hold Vol+ at the
   backlight cue through the 3 s gate (see §2).  A missed gate does not
   restart into `boot` (which would loop): it requests poweroff, so the
   release kernel performs the normal warm-reboot wipe and powers off.
   Co-existence with Android remains discouraged for real funds because
   Android/root malware can rewrite `recovery` or read flash.
4. **No device unlock PIN and no lock screen.**  The signer itself has no PIN;
   anyone who powers it on or picks it up while a seed is loaded can use it.
   The screensaver blanks the screen and closes camera pages but does not
   unload the seed.  The session timeout is the only automatic boundary; it
   is configurable in Settings and can be turned off.  Power off (menu,
   hold power ≥400 ms) when done; keep the session timeout enabled and short.
5. **SeedKeeper cards are trusted, not pinned — accepted as sufficient.**
   There is no pairing enforcement; a malicious/swapped card that passes the
   live handshake and whose ID the user accepts can supply a known seed in the
   card-new flow (card-generated entropy is not mixed with device entropy —
   project invariant).  First login per boot shows words/ID/full SHA-256 on
   the Check card screen; only Send PIN accepts it, Cancel forgets it, and
   Identify does not accept it.  Reconnects require the same card fingerprint,
   and Identify shows full SHA-256 (4 words are convenience only).  If
   card-new fails or is cancelled after card writes, a temporary
   `goldfish-temp` secret can remain on the card; check card secrets and
   delete it.  The current treatment is the accepted product decision; use
   trusted cards, compare full SHA-256, prefer dice/coin seeds for highest
   assurance, and store cards tamper-evidently.
6. **SeedKeeper card PIN and retry limits** are enforced by the card; a
   backed-up/cloned card is outside the device's control.  The card's PIN is
   a card credential, not a device login.  Cards set up here use a random,
   discarded PUK with one try: a forgotten PIN means factory reset (secrets
   lost, card reusable), never PIN recovery; a known PUK would allow
   PIN-unblock/retry cycling.  Change PIN preserves secrets; factory reset
   destroys them by definition.
7. **Unified sighash `0x21` is for XBT, not BTC.**  Bitcoin (BTC) does not
   accept `0x21`; XBT (eX Bitcoin) uses it as its standard.  The PSBT itself
   requests it, so the review screen shows an explicit warning that the
   transaction uses Unified SIGHASH (0x21) and is valid only on XBT (Bitcoin
   on Blake2b), and instructs to sign only if that is intended.  The Confirm
   screen keeps the generic "This only signs. Your wallet sends it." footer
   instead of repeating the warning.  The digest has no chain/genesis
   separation (replay across chains sharing the same transaction/UTXO if
   another chain adopts 0x21).  The XBT/BTC choice is the user's; the explicit
   review notification is the accepted treatment.  Only segwit-v0 ECDSA is
   supported; taproot is not in the signing path.
8. **Build supply chain / reproducibility.**  Source archives are hash-
   pinned, but PlatformIO toolchains/Unity test dependencies are not fully
   pinned.  Deterministic inputs (fixed kernel timestamp/user/host, initramfs
   mtime, `gzip -9n`, `SOURCE_DATE_EPOCH`) are used; verified 2026-12-26 by
   two consecutive `--clean --release` builds producing byte-identical images
   (`9410600a…`, full `9410600a293fb42b114d69179cd42362a47118a8dfad154f24733bf32496dd36`, logical words `term also tip divorce`, after the
   lockup-recovery, hardware-RNG, toolchain-config and 3 s-gate changes) and
   identical logical SHA-256.  Manifests are produced only by `--clean` builds
   and record full commit IDs, kernel config, toolchain identity and epoch;
   they are unsigned and come from the same channel as the image, so trust
   still depends on a trusted source/independent channel.  Manifest
   generation/signing and supply authenticity are handled by the GitHub CI
   workflow (`.github/workflows/ci.yml`): host tests/e2e/screenshots, a kernel
   commit pinned in `components/nexus5/kernel-commit`; CI validates version
   tags, installs pinned Ubuntu 26.04 snapshot toolchain packages
   (`scripts/setup-toolchain.sh`), builds `--clean --release` once with
   ccache enabled, attests/uploads the built image/manifest/SHA256SUMS, and
   publishes on tags; validation is comparing a local clean build of the
   same tag/commits (same toolchain) against the CI image SHA-256/logical
   hash.  Manifest/image SHA-256 cross-check, action pins by commit hash, and
   GitHub build provenance attestations; tag releases are marked GitHub
   Pre-releases pending local validation; upstream build authenticity is not a
   project concern.  Verify an artifact with
   `gh attestation verify <file> --repo eugenesan/goldfish-nexus` and
   `sha256sum -c SHA256SUMS`.  Compare full SHA-256 values (4 words are
   convenience only).  No on-device update or anti-rollback; flashing is
   manual via fastboot.
9. **Open attack surface / not audited here:** kernel and its drivers
   (camera V4L2/CAMSS, NFC, input, display), libwally/secp256k1,
   `components/crypto` (vendored public-domain SHA-1, software SHA-256,
   AES-CBC over libwally `wally_aes`), quirc/UR/PSBT parsers, and the
   upstream Goldfish app core; no fuzzing was
   done in this pass.  The app runs as root; a memory-safety bug in any
   parsing path could break the RAM confidentiality of the loaded seed.
   Hardware/physical attacks and upstream build authenticity are out of
   scope.
10. **Crypto random timing:** the card secure-channel ephemeral keys and
    IVs come from the Qualcomm hardware RNG `/dev/hwrng` directly on target
    (qcom,prng driver), failing closed if it is unavailable; this avoids
    depending on software CRNG seeding time.  It is used only for session
    crypto/blinding, never seed entropy.

## 4. Secure-use recommendations

### Device preparation (dedicated signer)
- Use a dedicated Nexus 5 for real funds.  Install the release image to
  `recovery` by default (never flash `boot` with a dev image).  On a
  dedicated unit, neutralize or remove Android's `boot` partition (and
  consider the radio/modem partitions per the kern hardening notes) after
  understanding that this is outside the normal installation and must be
  tested on a spare unit.  Co-installed Android is the user's choice and an
  accepted convenience risk only for low-value use; recommended mitigation is
  to flash the release image to **both `boot` and `recovery`**.
- Keep the bootloader state in mind: it is unlocked for flashing and for
  trusted `fastboot boot` measurement; locking does not authenticate images.
  Keep physical custody; store phone and card separately and/or in
  tamper-evident bags; inspect for tampering; do not leave the device
  unattended while a seed is loaded.
- BCB provisioning: release goldfish ignores the bootloader control block
  and performs no flash writes.  A device that previously ran Android/TWRP
  or was booted via `adb reboot recovery` may still have a `boot-recovery`
  command in the first 2 KiB of `misc`, which LK will honor on later boots
  (recovery/gate loop).  Hardware-verified 2026-12-26: stale
  `boot-recovery` is honored persistently (normal recovery boot; Vol+ gate
  timeout gives one wipe/powerdown without USB, while USB attached lets the
  charger boot path repeat the gate-timeout/wipe cycle until cleared); stale
  `bootonce-bootloader` is logged by LK but ignored on normal boot (it boots
  the boot partition and leaves the command), while recovery reboot reasons
  (power-off, gate timeout, panic) take precedence and still boot the
  recovery wipe image.  Panic with either stale command completed the wipe
  and powerdown.  Clear only that first 2 KiB once from a dev image/TWRP
  (never erase the whole `misc` partition; the lock byte is at
  `misc+0x4010`); the lock byte remained `01` in testing.

### Establishing a trusted device baseline (recommended safe-use method)
Follow this sequence on a trusted computer when preparing the unit, and
repeat it from step (a) if tampering/alternation is suspected:
a. Install the latest stock factory image for hammerhead — Android 6.0.1
   (M4B30Z, Dec 2016) from
   https://developers.google.com/android/images#hammerhead — to get a known
   baseline and clear prior state.
b. Download and verify the latest goldfish-nexus release image + manifest:
   check the release image SHA-256 against the manifest and verify the
   GitHub CI artifact attestation when using a CI build.
c. Flash the verified goldfish-nexus release image to `recovery` and/or
   `boot` (`fastboot flash recovery ...`; optional Android-coexistence
   mitigation: flash both `recovery` and `boot`).  Never flash a dev image.
d. `fastboot boot` the verified release image from the trusted host for the
   measurement step, so the measured result comes from a trusted copy rather
   than the installed one; hold Vol+ through the 3 s gate window (see §2).
   CI does not
   publish a dev image, so do not substitute one here.
e. Open Menu → About (Analyze Device).  Validate that `Recovery (logical)`
   matches the manifest's logical SHA-256 (and `Boot (logical)` too when the
   image was installed to `boot`), and record the full `Device fingerprint`
   SHA-256 (4 words are convenience only).  If measurement is incomplete or
   does not match, do not enter a seed or PIN on this unit.
f. Store the device (and card) in a tamper-evident bag / separate custody.
   If device alternation is suspected, repeat from (a) to (e).
g. During normal use, comparing the displayed `Device fingerprint` (About or
   Power off page) against the recorded baseline is tamper-evidence only,
   assuming access to the device was restricted to you.  A changed
   fingerprint means stop.  A matching fingerprint is not proof against
   replaced firmware: if access was not restricted or tampering is suspected,
   assume tampering and repeat the guidelines from (a); to verify the phone,
   RAM-boot the verified release image from a trusted computer (d).

### Day-to-day use
- Start the signer only from a **complete power-off with USB disconnected**
  (wait a few seconds, hold Vol+ while powering on and through the 3 s
  gate).  Do not enter the
  signer from a running/crashed Android or while USB is attached; attaching
  USB while off boots the charger path (Android kernel).
- Power off (hold power ≥400 ms → Power off) immediately after use and
  disconnect USB first.  Do not rely on the screensaver as a lock: it does
  not unload the seed.  Keep Settings → Session timeout enabled (default
  300 s) and short; remember settings are RAM-only and reset each boot.
  The power menu warning about USB power is real: with a cable attached the
  wipe power-off can take the charger-boot path instead.  A normal wipe
  power-off performs a short second (wipe) boot and signals completion with
  a few quick notification-light blinks before powering off.  If that second
  boot with the completion blink does not happen (or an unexpected
  reboot/panic occurs), assume the wipe failed and treat RAM as potentially
  unwiped: perform another firmware boot
  and power off normally (another power-off cycle triggers the wipe), or
  force the bootloader with Volume-Down + Power and choose **Power off** there
  — do this without a charger attached.  Do not boot Android or leave the
  phone running with potentially unwiped RAM.  Flashing the release image to
  both `boot` and `recovery` is recommended so Android cannot start.  A
  missed Vol+ gate requests `POWER_OFF`, then the release kernel warm-reboots
  through the normal wipe image, verifies, blinks and powers off (it never
  restarts the boot partition, so it is boot-loop safe when the signer is
  installed to both `boot` and `recovery`).
- Seed generation: prefer physical dice rolls or coin flips (or drawn
  words) over card-generated seeds.  Verify the written backup before
  loading the seed; memorize/check words in private (camera and display are
  visible; QR backups can be photographed).
- SeedKeeper: treat the card as trusted.  Before entering the card PIN, use
  SeedKeeper → Identify and compare the words **and** the full SHA-256 (and
  the short ID); a NEW CARD marker means first contact this session.  On the
  Check card screen only **Send PIN** accepts the card, **Cancel** forgets it,
  and Identify does not accept it.  Use a strong 4–16 character PIN; keep the
  card physically safe; do not use untrusted or unknown cards for real seeds.
  If card-new fails or is cancelled after card writes, check SeedKeeper
  secrets and delete any leftover `goldfish-temp` temporary secret.  Secure a
  host-provisioned card with Change PIN before storing real secrets; remember
  there is no PIN recovery, so a forgotten PIN means Factory reset and loss
  of the card's secrets (the card can be set up again).  Do not provision a
  card with a known PUK if you rely on the reset burn protection.
- Transactions: review every recipient, amount, fee and change on the signer
  screen; compare with the wallet app.  Use `UNIFIED|ALL` only if your
  wallet requires or understands 0x21 and you accept the experimental
  replay caveat; verify the chip/row.  Native segwit only.
- Watch for physical/visual observation (shoulder surfing, cameras): the
  screen shows seed words, SeedQR and PSBT data.

### Development and test devices
- Dev images are for development and diagnostics only.  Never load a real
  seed or card on a dev image; they expose serial shells, selftests and
  transfer endpoints and do not carry the release wipe kernel, default-on
  session timeout, or release kernel hardening.  Use the `--release` variant
  for any delivered signer and for trusted RAM-boot verification; verify its
  binary/manifest (no shell/busybox/selftest strings, release cmdline, release
  config).

## 5. Kern-audit findings: disposition for goldfish-nexus

| Kern finding | Status here |
|---|---|
| Hardcoded PIN/anti-phishing HMAC key | N/A — goldfish has no device PIN or persistent state; card PIN is verified by the card over the secure channel. |
| Trusting Android `/data` | Fixed by design — no `/data` mount or read in release; camd dev-file loads compile out; `/tmp` ramfs only. |
| No chain of trust; Android can rewrite recovery; plain boot root/TWRP | Accepted hardware limit documented above; recommendations: dedicated unit, neutralize Android (optional mitigation: flash release to both `boot` and `recovery`), external hash check via RAM-booted verified release image. Release has no TWRP UI; phone image is bare. |
| SeedKeeper never authenticated / plaintext downgrade / card-only seed | Auth/secure-channel/plaintext/export-signature fixes carried in the C stack and `seedkeeper_card`; identification shows words + 16-hex ID + full SHA-256. Card trust and card-only entropy remain accepted per project invariant; documented. |
| RAM wipe easy to sidestep | Marker armed at every start; power-off intercept + warm reboot into wipe boot; modules/RAM console off; supervisor exit + `INIT_ON_FREE`; PON shutdown programming; dev/prod kernels split. Crash/hard-reset/charger/dumper residuals documented. |
| Seed randomness unchecked | Goldfish does not generate seed entropy locally (dice/coins/draw/card); no local RNG. Card entropy trust documented. |
| Unified sighash taproot/script-hash gaps | Not applicable to this port's signing path: segwit-v0 ECDSA only; script code derived from descriptor claim; 166-vector gate; XBT/BTC is the user's choice with explicit notification; replay caveat documented. |
| Hygiene: memory scrubbing, NFC listen mode, logs, unpinned inputs | SeedKeeper scrubs PIN/secrets; NFC discovery is poll-only; release has no shell/ACM/selftest; pinned archives; remaining logs are non-secret trace values and UART console is quieted in release. |
| 1a runtime check presented as verification | About/Analyze shows Device fingerprint, Recovery (logical) and Boot (logical) full SHA-256; wording says aggregate state/see docs and validation is via a RAM-booted verified release image; `device_verify.h` comment corrected. |
| 1b words too short | 4 words are convenience only; full SHA-256 shown for Device/Recovery/Boot and card identify; docs require comparing full SHA-256, not words. |
| 1c fingerprint drift | Not applicable — no persistent `/data` seed file; fingerprint covers stored flash state only. |
| 1d fingerprint depends on measuring image | Fixed — fingerprint covers stored state only (GPT, bootloader chain, boot/recovery logical, lock). |
| 1e bootloader-chain/backup GPT coverage | Implemented and strict: GPT CRC32 + primary/backup equality + unique names with bootloader-compatible UTF-16/high-byte and terminator duplicate checks; chain aggregate; domain v2; fails closed; Device/Recovery/Boot rows shown. |
| 2.1 NFC discovery params garbled | Fixed in `nfc_nci.c`: poll-only corrected parameter array. |
| 2.2 Unified tapscript leaf-version | N/A — taproot/tapscript not in the signing path. |
| 2.3 HMAC key file regeneration | N/A — no file-backed key. |
| 3.1 Card entropy mixing | Accepted trust in the card (project invariant: no local RNG; SeedKeeper new uses card generator). Documented. |
| 3.2 Unlocked-bootloader RAM dumper | Accepted residual; documented above with Vol-Down/fastboot/EDL/physical caveats. |
| 4.x BCB/partition/format edge cases | Release ignores the BCB and performs no flash writes (stateless); dev shell BCB helpers are dev-only; `device_verify` uses validated GPT names for reads and `misc+0x4010` lock byte read-only; no mkfs/e2fs use; cross-checked. |

## 5.1 2026-12-25 external review disposition

Review and testing record archived at `archive/security-test-report-2026-12-26.md`
(round 1 reviewed `e40bedf` / goldfish `ac29842` / kernel `b1e397c`).  Fixes landed:

- **G1/G2/G3 (High, SeedKeeper):** live encrypted 0xAD authentikey proof;
  identify-confirm screen before first PIN; identified fingerprint required
  at login and on reconnect (same-card; no save/delete on swap); cancel
  wired through NFC/transport and checked before PIN/writes; worker no
  longer mutates wallet/pending state (UI thread applies result if
  current); old worker joined before new work without wiping the typed PIN.
- **G4/G9 (High/Medium, device check):** GPT CRC32 both headers/entries,
  primary/backup match, unique names (including bootloader-equivalent
  high-byte/terminator duplicate checks), in-range entries; fail-closed
  incomplete measurements; About shows Device fingerprint, Recovery
  (logical) and Boot (logical) full SHA-256; compare full SHA-256 only.
- **G5/G7/G8/G16 (wipe/crash):** build requires QCOM_RAM_WIPE(_ON_POWEROFF)
  + INIT_ON_* + wipe source; `wipe_arm` failure visible as a permanent Home
  warning; `PANIC_ON_OOPS`, panic notifier marks RAM + directly writes warm
  recovery reason and drops QCOM PS_HOLD (PMIC type WARM_RESET at arm time),
  `PANIC_TIMEOUT=1` fallback; hard/soft-lockup detectors with panic-on-lockup
  (buddy hardlockup detector) are required by the build gate; power-off
  immediate independent of
  fingerprint worker; preempt-safe marker write; `wipe.c` runs sampled
  post-wipe verification (`wipe_check_free_ranges` + `wipe_check_cma_area`,
  retry once) whose result gates the completion blink (fail logs and blinks
  no LED; sampled, not exhaustive).  G16 is closed by not writing the BCB at
  all: boot-hygiene BCB clears and the kernel `misc` GPT-lookup/clear were
  removed; release performs no flash writes.  Dev-shell BCB helpers remain
  dev-only.  Stale BCB commands are handled at provisioning/bootloader level
  (clear the first 2 KiB of `misc` once from dev/TWRP if needed, never the
  whole partition).
- **G6 (release kernel):** USB/HID/gadget, serial SysRq, BPF/kprobes/user
  namespaces/io_uring/PCI/ATA/NBD/Binder and network protocol families off;
  `INIT_STACK_ALL_ZERO=y`.
- **G11 (scrubs/IPC):** `sk_pin_copy`, export/import stack buffers and SC
  keys/plaintext scrubbed; camera frame/crop use anonymous memfds (no
  `/tmp/goldfish/frame`).
- **G12 (unified sighash):** explicit XBT-not-BTC warning on the review
  screen (not repeated on Confirm; sign only if intended); chain-separation
  caveat documented.
- **G13:** transport reactivate hook; header arrays 128; only Masterseed
  secrets offered for load; no label-scan deletion of user secrets.
- **G14:** manifest only on `--clean` builds; toolchain identity/versions +
  `SOURCE_DATE_EPOCH`; deterministic kernel/initramfs inputs; two clean
  release builds after the Linux 7.3.11 + Goldfish v0.6.0 rebase and
  follow-up/crash->wipe/lockup/RNG/toolchain/3 s-gate fixes verified
  byte-identical 2026-12-26 (`9410600a…`, logical words `term also tip divorce`).
  Manifest generation/signing and supply authenticity are handled by the
  GitHub CI workflow (`.github/workflows/ci.yml`, build provenance
  attestations); upstream build authenticity is out of scope.
- **G15:** startup SHA-256 self-test in `main_goldfish.cpp` (refuses to
  start on mismatch).  mbedTLS/PSA was removed on 2026-12-26; the shared
  `components/crypto` facade provides software SHA-256, RFC 2104 HMAC-SHA1
  over vendored public-domain Steve Reid SHA-1, and raw AES-128-CBC over
  libwally `wally_aes`.  Host KATs cover SHA-256/SHA-1/HMAC-SHA1/AES-CBC/
  BIP340 tagged hash, plus golden `device_verify` digests captured before
  and after the change.  On the Nexus 5 (dev image RAM-booted via fastboot,
  2026-12-26) `--selftest sha` passed for SHA-256/HMAC-SHA1/AES-CBC and
  `--selftest vectors` passed 166/166; a real SeedKeeper card passed
  identify/login/info/list and card-generated temp-secret export/delete.
  `device_verify.c`, `seedkeeper.c` and the NFC mock all use the same facade.
- **G10:** simulator builds run the pthread workers
  (`GOLDFISH_NEXUS_WORKERS=1`) against the fault-injecting mock card
  (`mock_delay`, `mock_drop_after_login`, `mock_drop_next`, `mock_swap`,
  `mock_replay`, `mock_stats`); e2e regressions cover replay (no PIN sent),
  swap after login on load/save/delete (card B untouched, same-card retry),
  cancel during delayed operations (no partial state, PIN still accepted).
  `device_verify` accepts a test disk path and host tests cover bad header
  CRC, primary/backup mismatch, duplicate names, missing recovery, and
  missing chain partitions (all fail closed).
- **Open / hardware only:** real-card UI load/new/save/delete end-to-end on
  a disposable secret.  Release delivery in `recovery`, clean release
  power-off and stale-BCB behavior (`boot-recovery` / `bootonce-bootloader`)
  were hardware-verified 2026-12-26 (see §3.5 and §6).  GitHub CI workflow
  is added for manifest/image supply + provenance attestations.  Audit code
  findings G1–G16 are closed (see §5.2 for the follow-up review);
  accepted decisions: XBT/BTC notification sufficient, SeedKeeper treatment
  sufficient, Android co-existence user choice (mitigation: flash release to
  both `boot` and `recovery`), crash/unexpected-power-off mitigation is a
  follow-up firmware boot+power-off (another power-off cycle triggers the
  wipe) or forced-bootloader power-off without a charger.

## 5.2 2026-12-25 follow-up review disposition

Follow-up review and testing record archived at
`archive/security-test-report-2026-12-26.md` (reviewed outer `a809eef` /
goldfish `6ab7dd7` / kernel `e769008`; it also inspected the published
`v0.6.0-rc0` image).  Crash->wipe analysis is archived at
`archive/crash-wipe-analysis-2026-12-26.md`.  **`v0.6.0-rc0` is not for use
with real cards or funds**; use a later release built from this tree.

- **F1 (High, SeedKeeper card acceptance) — fixed.** Applied the proposed
  patch: only **Send PIN** accepts a card; **Cancel** forgets it; standalone
  Identify does not count as acceptance; a different card is refused and shown
  for checking again.  Added three e2e regressions (136 total); validated with
  a real card in the release image on hardware 2026-12-26.
- **F2 (High, release camera sockets) — fixed.** Release kernel keeps local
  `AF_UNIX` (`CONFIG_UNIX=y`, `CONFIG_UNIX_DIAG` off) for the camera process's
  `/tmp/goldfish/*.sock` channel; no network interface is enabled.  The kernel
  build requires `CONFIG_UNIX` and `CONFIG_MEMFD_CREATE`.  Camera scanning
  on a release image validated on hardware 2026-12-26 (along with SeedKeeper
  and battery/charger).
- **F3 (High, GPT partition-name alias) — fixed.**  Bootloader disassembly
  of the stock `hammerhead-hhz20h` `aboot` confirmed the LK low-byte-only
  UTF-16 partition-name decode and `strncmp` comparison, and that `boot` and
  `recovery` resolve through the same routine.  Applied patch 0002: GPT
  validation now rejects any active partition name with a high byte set and
  rejects duplicate names up to the terminator as the bootloader compares
  them, before either `boot` or `recovery` is resolved; two host tests cover
  the alias and terminator cases.  This makes GPT tampering evident (the
  measurement refuses and the fingerprint cannot validate); it does not stop
  the unlocked bootloader from booting a rogue image.  Starting from the
  stock factory image remains the primary baseline mitigation.  G4 remains
  closed.
- **F4 (Medium, crash wipe) — primary fix implemented and hardware-validated.**
  The panic notifier no longer calls the blocking `kernel_restart()` path;
  it writes the pre-mapped IMEM recovery reason and drops the QCOM PS_HOLD
  register (`0xfc4ab000`; the old poweroff-fallback address was wrong), while
  userspace arming sets PMIC PON PS_HOLD type to WARM_RESET.  Hardware tests
  2026-12-26: (a) bootloader-reason run reset directly into fastboot,
  confirming the MMIO/PS_HOLD path; (b) sysrq panic with recovery reason
  warm-reset into the recovery wipe image, which logged marker found,
  sampled verification OK, completion blink and powerdown; (c) dev test
  trigger panicking from hrtimer hard-IRQ context reset to fastboot;
  (d) `local_irq_disable` hang was detected as hard LOCKUP on CPU0 by the
  CPU3 buddy detector, reached `panic()` after the NMI timeout and reset to
  fastboot through the same notifier; (e) hard-lockup -> recovery-partition
  wipe end-to-end with the recovery release image logged marker found,
  sampled verification OK, completion blink and clean powerdown (also
  repeated with stale `boot-recovery` / `bootonce-bootloader`).  The
  documented second-boot/quick-blink detection and manual recovery remain as
  backstops; flash release to both `boot` and `recovery`.  A
  hardware-indistinguishable failure that takes out the detector itself is
  still not covered by a hardware watchdog (`CONFIG_WATCHDOG` off).
- **F5 (Medium, release process) — addressed except base-image digest
  pinning.**  Kernel commit is pinned in `components/nexus5/kernel-commit`
  and checked by the environment/build/CI; CI validates version tags, builds
  once with ccache enabled (no duplicate-build/ccache-disable gate) and
  installs pinned Ubuntu 26.04 snapshot toolchain packages via
  `scripts/setup-toolchain.sh`; validation is comparing a local clean
  build of the same tag/commits against the CI image SHA-256/logical hash.
  Actions are pinned by commit hash; version detection accepts both `v*` and
  numeric tags; the manifest records exact toolchain versions.  Pinning the
  base runner image by digest remains a documented optional hardening item.
- **F6 (Medium, documentation) — fixed.**  Safe-use wording now says a changed
  fingerprint means stop, a matching one is not proof, and normal-use
  comparison assumes restricted access; otherwise assume tampering and follow
  the baseline again.  Step (d) uses only the verified release image; About
  lists Device/Recovery/Boot; section references, reproducibility statement,
  release filenames and the `v0.6.0-rc0` warning are corrected.
- **F7 (Low) — fixed.**  Cancel is cleared only before the worker starts, not
  inside card worker entry points; card-new cleanup failures tell the user
  that a temporary `goldfish-temp` secret may remain so it can be deleted.
- **First-review status:** G1 was re-closed by the F1 fix and G4 is
  re-closed by the F3 hardening; all G1–G16 remain closed with the follow-up
  mappings above.

### Round-3 and round-4 re-verification (2026-12-26)

The archived review/testing report (`archive/security-test-report-2026-12-26.md`)
records round 3 at outer `b17478a` / goldfish `6c39671` / kernel `19bb92a`, which
re-verified the F4 crash->wipe failsafe (direct reset + lockup detectors,
hardware runs recorded in §7 and `archive/crash-wipe-analysis-2026-12-26.md`),
SeedKeeper `/dev/hwrng` session-RNG hardening, the 3 s Vol+ gate, and the
single-CI-build/local-validation approach.  It reported no new findings; the
one gap noted is that the external tester's hand-built simulator collected 133
of the project's 162 e2e cases (the project's full suite passes 162 locally).

The updated report's round 4 at outer `03e9f76` / goldfish `ea633f5` / kernel
`19bb92a` independently re-verified the mbedTLS/PSA removal and shared
`components/crypto` facade: the standards-based KAT suite (SHA-256, SHA-1,
HMAC-SHA1, AES-128-CBC, BIP340 tagged hash), `device_verify` measurement and
GPT high-byte alias fail-closed check, `unified_sighash` vectors and SeedKeeper
suites all passed on the new facade, with no new findings.  The report notes the
remaining gaps (no phone or ARM build in the external harness, no fuzzing) and
the vendor hardware run recorded in §5.2/G15.

## 6. Open items / audit notes

- External audit still needs to cover upstream Goldfish core parsers,
  third-party crypto/QR libraries (not fuzzed here), and kernel
  drivers/camera stack.  Hardware/physical attacks and upstream build
  authenticity are out of scope.
- Reproducible release builds are verified by comparing a clean local tag
  build with the CI build (`release.sh prep --two-builds` remains available
  for optional local repeatability testing).  Earlier local checks verified
  two clean builds (`9410600a…`, full `9410600a293fb42b114d69179cd42362a47118a8dfad154f24733bf32496dd36`, logical words `term also tip divorce`, outer
  `4b5b4c3`, goldfish `6c39671`, kernel `19bb92a`); GitHub CI
  (`.github/workflows/ci.yml`) builds each release once with ccache enabled
  and pinned Ubuntu snapshot toolchain packages against the pinned kernel
  commit, attests and uploads the built image/manifest/SHA256SUMS.  Local
  validation compares a clean local build of the same tag/commits with the
  CI image SHA-256 and logical hash.  Local manifests are unsigned files;
  supply trust comes from the CI attestation + hash check.  Digest-pinning
  the base runner image and full PlatformIO dependency pinning remain open
  build-process hardening items (screenshots and host/e2e tests are
  reproducible in repeated runs).
- Hardware validation (2026-12-26) passed for camera scanning with
  `CONFIG_UNIX=y`, SeedKeeper, battery/charger, release delivery in
  `recovery` and clean release power-off/wipe, the crash->wipe direct reset
  path (bootloader-reason fastboot return plus sysrq panic -> recovery wipe
  boot with marker wipe, sampled verification, completion blink and
  powerdown), hard-IRQ/atomic panic and buddy-detector hard-lockup direct
  warm resets to fastboot, hard-lockup -> recovery-partition wipe
  end-to-end, stale-BCB behavior (`boot-recovery` / `bootonce-bootloader`,
  first 2 KiB of `misc` cleared after testing, lock byte unchanged), and
  target `/dev/hwrng` (`qcom_hwrng`) presence/32-byte read.
  `v0.6.0-rc0` must not be used; publish a new release from this tree.
- XBT/BTC selection and SeedKeeper card trust are accepted project decisions
  (explicit warning; trusted card model); no further audit action.

## 7. Failsafe RAM-wipe: hardware test report (2026-12-26)

This report records the hardware validation data for the goldfish-nexus
failsafe wipe path so an auditor can draw conclusions from observed
behavior and UART logs.  Test unit: LG Nexus 5 `hammerhead` D820(H) 16GB,
serial `0643efdcf0eca63a`, bootloader `HHZ20h` (unlocked), stock Android
3.4 kernel in `boot`, goldfish-nexus release image in `recovery`.

Test builds:
- Release image used for the full wipe-path tests:
  `1a8d65cc34d3f63d03235f9d366fb7d064dc4913c8a2fae1f280123460223809`
  (outer `3409c190c49141ff5960f480d36a1482a60cda66`, goldfish
  `6c39671e0e3ebf2bd78c2ed0399dd7aa48e28d41`, kernel
  `19bb92a1af062f207692f9cf414a71fd63cb720a`).
  The 3 s-gate change was clean-rebuilt twice at outer `4b5b4c3`
  (`9410600a293fb42b114d69179cd42362a47118a8dfad154f24733bf32496dd36`, logical words `term also tip divorce`); the wipe mechanism code
  is unchanged and the new 3 s gate timeout/pass paths were hardware-tested
  separately (section 8).
- Temporary lockup test image: dev kernel from the same commit built with
  `CONFIG_QCOM_RAM_WIPE_ON_POWEROFF=y` and
  `CONFIG_QCOM_RAM_WIPE_TEST_TRIGGER=y` (test trigger is off in shipped
  configs; image `bce4407d…` was used only for these tests).

Raw UART captures referenced by host path were collected during testing;
the relevant excerpts are reproduced inline below.

### Mechanism under test

- Userspace marker arming writes `KRXW` magic + CRC into persistent RAM at
  `0x100f0000` and programs PM8941 PON PS_HOLD type to `WARM_RESET`.
- Clean power-off and panic/panic-notifier paths write the marker and request
  a warm reset with IMEM restart reason `0x77665502` (`recovery`).
  The panic path does this directly from the atomic notifier by writing the
  pre-mapped IMEM reason and dropping QCOM PS_HOLD (`0xfc4ab000`) without
  calling blocking restart code.
- The recovery partition is the goldfish-nexus release image.  At early boot
  `qcom_wipe_early()` sees the marker, wipes free RAM + unattached CMA,
  samples/verifies pages, programs PON `SHUTDOWN`, blinks the notification
  LED, clears the marker, and powers off (`qcom_wipe_poweroff`).
- If no marker/wipe mode is present, normal release boot continues; a missed
  Vol+ gate requests `POWER_OFF`, which enters this same warm-reboot wipe
  path instead of restarting the boot partition.

### Test results

#### 1. Bootloader-reason direct reset

Earlier hardware validation (recorded in `security.md` / `status.md`):
a warm reset with the pre-mapped IMEM recovery reason and direct QCOM
PS_HOLD drop returned to fastboot when the test path used the fastboot reason
`0x77665500`, confirming the MMIO/PS_HOLD path (`0xfc4ab000`; the old
`0xfd510820` fallback read 0).

#### 2. sysrq panic -> recovery wipe boot

UART excerpt (`/tmp/opencode/final-panic-wipe.log`):

```
/ # echo c > /proc/sysrq-trigger
[   17.358230] sysrq: Trigger a crash
[   17.358273] Kernel panic - not syncing: sysrq triggered crash
[   17.407156] wipe: panic: marking RAM and forcing warm re
[410] reboot_mode restart reason = recovery
[    0.000000] wipe: poweroff marker found, wiping this boot
[    0.000000] wipe: start (mode 1, test 0 MB, verify 0)
[    2.241246] wipe: pon: ps_hold ctl=0x4 enreg=0x80 rev=1
[    2.241293] wipe: pon: ps_hold type programmed to shutdown
[    2.245290] wipe: wipe: sampled verification OK
[    2.251100] wipe: wipe: led num_colors=3 trigger=none intensity0=511 max0=0
[    2.255288] wipe: wipe: led ON requested (max=511)
[    4.781328] wipe: wipe: led completion blink done
[    4.781375] wipe: wipe: powering off
[    4.804327] reboot: Power down
```

Observed: panic from sysrq, warm recovery reset, marker found, sampled
verification OK, completion blink, powerdown.

#### 3. Hard-IRQ context panic

Dev trigger `echo irq > /sys/kernel/wipe/test` scheduled a panic from an
hrtimer hard-IRQ callback (`/tmp/opencode/irq-panic2.log`):

```
[  162.190703] wipe: wipe test: scheduling hard-IRQ panic
[410] reboot_mode restart reason = fastboot
```

The panic notifier executed in atomic/hard-IRQ context, wrote the marker and
dropped PS_HOLD; bootloader returned to fastboot (the test image used the
fastboot test reason).  No blocking `kernel_restart()` call is taken in the
notifier.

#### 4. Hard lockup -> panic -> direct reset (fastboot test reason)

Dev trigger `echo hang > /sys/kernel/wipe/test` spins with local IRQs
disabled.  Buddy detector / NMI timeout (`/tmp/opencode/hang-lockup2.log`):

```
[  119.979318] wipe: wipe test: spinning with local IRQs disabled
[  128.211171] watchdog: CPU3: Watchdog detected hard LOCKUP on cpu 0
[  128.211220] Sending NMI from CPU 3 to CPUs 0:
[  138.219935] After 10 seconds, these CPUS still haven't responded to the NMI: 0
[  138.219982] Kernel panic - not syncing: Hard LOCKUP
[  140.005789] wipe: panic: marking RAM and forcing warm rec
[410] reboot_mode restart reason = fastboot
```

Observed: ~8 s detection + 10 s NMI timeout while the stuck CPU could not
acknowledge, then panic notifier marker write/direct reset to fastboot.

#### 5. Hard lockup -> recovery-partition wipe end-to-end

Temporary lockup test image with production recovery reason (`0x77665502`)
and temporary stale-marker ignore on the initial dev boot.  UART capture
(`/tmp/opencode/test1-lockup-e2e.log` + `test1-lockup-e2e-part2.log`):

```
[   63.432354] wipe: wipe test: spinning with local IRQs disabled
[   76.194836] watchdog: CPU0: Watchdog detected hard LOCKUP on cpu 1
[   76.194877] Sending NMI from CPU 0 to CPUs 1:
[410] reboot_mode restart reason = recovery
[640] Recovery command: 32 bootloader
[650] Loading boot image (7653376): start
[650] Loading boot image (7653376): done
[    0.000000] wipe: poweroff marker found, wiping this boot
[    0.000000] wipe: start (mode 1, test 0 MB, verify 0)
[    2.309071] wipe: pon: ps_hold ctl=0x4 enreg=0x80 rev=1
[    2.309115] wipe: pon: ps_hold type programmed to shutdown
[    2.313135] wipe: wipe: sampled verification OK
[    2.318970] wipe: wipe: led num_colors=3 trigger=none intensity0=511 max0=0
[    2.323200] wipe: wipe: led ON requested (max=511)
[    4.849092] wipe: wipe: led completion blink done
[    4.849140] wipe: powering off
[    4.867223] reboot: Power down
```

Physical observation: LCD froze ~10 s, reboot, wipe kernel ran with
notification blinks, then powered off.  The bootloader log also showed a
stale BCB `bootloader` command; the warm recovery reason took precedence.

#### 6. Final release clean power-off -> recovery wipe

Release image booted from fastboot, Vol+ gate passed, Home UI shown, USB
unplugged, touchscreen `hamburger -> Power off -> confirm`.  UART capture
(`/tmp/opencode/test2-release-poweroff.log`):

```
[    2.619884] wipe: pon: ps_hold ctl=0x1 enreg=0x80 rev=1
[    2.619928] wipe: pon: ps_hold type programmed to warm reset
[    2.624144] wipe: marker armed (userspace)
[   26.430663] wipe: marking RAM and restarting into recovery
[   26.537691] reboot: Restarting system with command 'recovery'
[410] reboot_mode restart reason = recovery
[640] Recovery command: 32 bootloader
[650] Loading boot image (7653376): start
[930] Loading boot image (7653376): done
[    0.000000] wipe: poweroff marker found, wiping this boot
[    0.000000] wipe: start (mode 1, test 0 MB, verify 0)
[    2.367444] wipe: pon: ps_hold ctl=0x4 enreg=0x80 rev=1
[    2.367490] wipe: pon: ps_hold type programmed to shutdown
[    2.371527] wipe: wipe: sampled verification OK
[    2.377294] wipe: wipe: led num_colors=3 trigger=none intensity0=511 max0=0
[    2.381538] wipe: wipe: led ON requested (max=511)
[    4.899071] wipe: wipe: led completion blink done
[    4.899120] wipe: powering off
[    4.922288] reboot: Power down
```

Physical observation: normal power-off/wipe sequence; completion blink and
powerdown with no charger path (USB disconnected).

#### 7. Stale-BCB cases

All BCB writes/clears touched only the first 2 KiB of `misc`
(`/dev/mmcblk0p15` through GPT lookup); lock byte `misc+0x4010` was checked
before and after every test and stayed `01`.

- **Stale `boot-recovery`**:
  - Bootloader honors it persistently: logs `Recovery command: 32
    boot-recovery` and boots the recovery partition release image even on a
    normal restart.
  - Normal boot + Vol+ gate + UI clean power-off completed marker -> warm
    recovery -> wipe/verification/blink/powerdown
    (`/tmp/opencode/test3-stale-boot-recovery-normal.log`).
  - Vol+ gate timeout: without USB, one wipe cycle and clean powerdown; with
    USB attached, the charger-boot path re-entered recovery and repeated the
    gate-timeout/wipe cycle until USB was removed (or BCB cleared).  This is
    expected stale-BCB behavior; release performs no BCB writes.
  - Hard lockup + panic with stale `boot-recovery` completed recovery wipe,
    sampled verification OK, blink, powerdown
    (`/tmp/opencode/test3-stale-boot-recovery-panic.log`); bootloader logged
    `restart reason = recovery` and `Recovery command: 32 boot-recovery`.
- **Stale `bootonce-bootloader`**:
  - A normal restart with it in `misc` logs `Recovery command: 32
    bootonce-bootloader` but LK does **not** enter fastboot and does not clear
    it; it falls through to the normal boot partition (stock Android 3.4,
    8,867,840-byte image).  Post-boot read showed the command still present
    (`/tmp/opencode/test3-bootonce.log`).
  - Panic, clean UI power-off, and Vol+ gate timeout with stale
    `bootonce-bootloader` all set recovery restart reason; LK logged the
    command but `restart reason = recovery` took precedence and loaded the
    recovery partition image (7,653,376 bytes).  Each completed marker found
    -> wipe -> sampled verification OK -> blink -> powerdown
    (`/tmp/opencode/test3-stale-bootonce-panic.log`,
    `test3-stale-bootonce-poweroff.log`, `test3-stale-bootonce-gate.log`).
- Cleanup after tests: first 2 KiB of `misc` zeroed and verified all-zero;
  `misc+0x4010` rechecked as `01`.

#### 8. 3 s startup gate (release change tested on dev no-autostart image)

Zero-marked Vol+ window (`goldfish_bare.gate_ms` default changed from
8000 ms to 3000 ms):

- Timeout (`/tmp/opencode/gate3s-timeout.log`): backlight probe
  `lm3630a_bl ... register OK` at `2.600734 s`; PID 1/gate at `3.518590 s`
  / `3.537326 s`; `gate: no Vol+ within 3000 ms; powering off` at
  `6.590640 s`; `reboot: Power down` at `6.703082 s`.
- Pass (`/tmp/opencode/gate3s-pass.log`): backlight probe at `2.450461 s`;
  gate at `3.256991 s`; `gate: Vol+ detected` at `3.350317 s`; first LVGL
  commit at `4.816534 s` (~1.47 s after acceptance, ~2.37 s after cue).

### Residual limitations / notes for auditor

- The wipe path covers free RAM and unattached CMA; hardware-protected
  no-map regions (TZ, modem, ADSP, WCNSS, Venus, SMEM, RFSA, RMTFS) are not
  writable by Linux.  Reserved display/camera allocations are not
  exhaustively wiped by the kernel (documented in this document).
- A failure that also prevents the lockup detector CPUs from running or
  hangs before the watchdog starts is not covered by a hardware watchdog
  (`CONFIG_WATCHDOG` remains off); `CONFIG_HARDLOCKUP_DETECTOR_BUDDY` only
  detects CPU stalls while another CPU can still run the timer interrupt.
- Stale `boot-recovery` can cause a recovery/gate/wipe retry loop,
  especially with USB attached (charger auto-boot); a user/provisioner must
  clear the first 2 KiB of `misc` (never full `misc`; lock byte at
  `+0x4010`).  Release never writes/clears the BCB.
- The test trigger (`/sys/kernel/wipe/test`) is development-only and off in
  shipped release/dev configs; the release build gate asserts it is unset.
- Hardware-physical attacks (EDL, chip-off, fastboot boot of a dumper,
  unlocked-bootloader flashing) are outside this failsafe-wipe guarantee.

Verification pointers: failsafe RAM-wipe hardware test evidence in §7 of
this document, build/dev commands in [`build.md`](build.md), camera pipeline
in [`camera.md`](camera.md), architecture/deviation rationale in
[`design.md`](design.md), and current status/open items in
[`status.md`](status.md).
