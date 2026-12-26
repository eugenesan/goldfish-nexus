# Security model, limitations and secure use

**Scope:** the Nexus 5 device firmware of goldfish-nexus: `components/nexus5`,
`components/goldfish`, `components/camera`, `components/nfc`,
`components/seedkeeper`, the goldfish firmware fork changes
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
  builds are reproducible under the toolchain recorded in the manifest (for
  final release tags CI builds twice on separate fresh runners with ccache
  disabled and compares bytes; pre-releases/manual runs build once with ccache
  allowed and are not reproducibility-gated; see §3.8).  Release runners
  install the pinned Ubuntu 26.04 snapshot toolchain
  (`scripts/ci-release-toolchain.sh`); the base runner image is not
  digest-pinned, so local reproduction should run the same script (or match
  the manifest's toolchain versions).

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
  panic/oops marks RAM and restarts warm into the wipe boot (`PANIC_ON_OOPS`,
  panic notifier; `PANIC_TIMEOUT=1` fallback).  Session timeout in release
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
  only inside the secure channel.  The card remains trusted at the physical
  level (no pairing enforcement; see §3.5).
- **Seeds / randomness:** no local RNG is used for seed generation; entropy
  comes from physical dice rolls, coin flips, drawn/typed words, or the
  SeedKeeper card's generator (card-new).  Crypto session randomness comes
  from the kernel CRNG (`/dev/urandom`; hardware RNG is present and seeds
  the CRNG early in boot).
- **Transaction review:** strict upstream review rules (every input belongs
  to the seed, change only if re-derived, amounts/fees verified, native
  segwit P2WPKH / `wsh(sortedmulti)` only).  Unified sighash `0x21` is
  accepted only for segwit-v0 ECDSA inputs, with script code derived from
  the descriptor claim (not from PSBT-supplied scripts); review shows
  `UNIFIED|ALL`; the 166-vector table gates the implementation.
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
   cannot start in this failure path; the kernel crash-restart path still
   needs the hardware verification listed in §6.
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
   still applies.  A missed gate does not restart into `boot` (which would
   loop): it requests poweroff, so the release kernel performs the normal
   warm-reboot wipe and powers off; hold Vol+ during the window to start the
   signer.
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
   a card credential, not a device login.
7. **Unified sighash `0x21` is for XBT, not BTC.**  Bitcoin (BTC) does not
   accept `0x21`; XBT (eX Bitcoin) uses it as its standard.  The PSBT itself
   requests it, so review and the sign screen show an explicit warning that
   the PSBT is not valid on BTC and is likely XBT, and instruct to sign only
   if that is intended.  The digest has no chain/genesis separation (replay
   across chains sharing the same transaction/UTXO if another chain adopts
   0x21).  The XBT/BTC choice is the user's; the explicit review/sign
   notification is the accepted treatment.  Only segwit-v0 ECDSA is
   supported; taproot is not in the signing path.
8. **Build supply chain / reproducibility.**  Source archives are hash-
   pinned, but PlatformIO toolchains/Unity test dependencies are not fully
   pinned.  Deterministic inputs (fixed kernel timestamp/user/host, initramfs
   mtime, `gzip -9n`, `SOURCE_DATE_EPOCH`) are used; verified 2026-12-25 by
   two consecutive `--clean --release` builds producing byte-identical images
   (`e31e84dc…`, logical words `congress lucky habit rare`, after the
   follow-up, battery and SeedKeeper fixes) and identical logical SHA-256.  Manifests are produced only by `--clean` builds
   and record full commit IDs, kernel config, toolchain identity and epoch;
   they are unsigned and come from the same channel as the image, so trust
   still depends on a trusted source/independent channel.  Manifest
   generation/signing and supply authenticity are handled by the GitHub CI
   workflow (`.github/workflows/ci.yml`): host tests/e2e/screenshots, a kernel
   commit pinned in `components/nexus5/kernel-commit`; final version tags
   (`v?X.Y.Z`) build twice on separate fresh runners with ccache disabled,
   pinned Ubuntu 26.04 snapshot toolchain packages
   (`scripts/ci-release-toolchain.sh`), and compare image/manifest/SHA256SUMS
   bytes before attesting the exact compared bytes/publishing; pre-release
   tags and manual runs build once with ccache allowed and are not
   reproducibility-gated; malformed version tags fail; manifest/image SHA-256
   cross-check, action pins by commit hash, artifact upload, and GitHub build
   provenance attestations; upstream build authenticity is not a project
   concern.  Verify an artifact with
   `gh attestation verify <file> --repo eugenesan/goldfish-nexus` and
   `sha256sum -c SHA256SUMS`.  Compare full SHA-256 values (4 words are
   convenience only).  No on-device update or anti-rollback; flashing is
   manual via fastboot.
9. **Open attack surface / not audited here:** kernel and its drivers
   (camera V4L2/CAMSS, NFC, input, display), libwally/secp256k1/mbedTLS,
   quirc/UR/PSBT parsers, and the upstream Goldfish app core; no fuzzing was
   done in this pass.  The app runs as root; a memory-safety bug in any
   parsing path could break the RAM confidentiality of the loaded seed.
   Hardware/physical attacks and upstream build authenticity are out of
   scope.
10. **Crypto random timing:** the card secure-channel ephemeral keys come
    from the kernel CRNG; the hardware RNG seeds it during boot, but there
    is no explicit userspace block until fully seeded (UI/PIN entry happens
    after boot; no evidence of a practical issue).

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
  (recovery/gate loop).  Clear only that first 2 KiB once from a dev
  image/TWRP (never erase the whole `misc` partition; the lock byte is at
  `misc+0x4010`).  Hardware verification of stale-BCB boot modes is still
  pending (see `status.md`).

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
   than the installed one; hold Vol+ during the gate window.  CI does not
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
  (wait a few seconds, hold Vol+ while powering on).  Do not enter the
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
  missed Vol+ gate powers off through the normal wipe path (boot-loop safe
  when the signer is installed to both `boot` and `recovery`).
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
  secrets and delete any leftover `goldfish-temp` temporary secret.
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

Full review archived at `archive/security-review-2026-12-25.md` (reviewed
`e40bedf` / goldfish `ac29842` / kernel `b1e397c`).  Fixes landed:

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
  warning; `PANIC_ON_OOPS`, panic notifier marks RAM + warm restarts
  recovery, `PANIC_TIMEOUT=1` fallback; power-off immediate independent of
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
- **G12 (unified sighash):** explicit XBT-not-BTC warning on review + sign
  screens (sign only if intended); chain-separation caveat documented.
- **G13:** transport reactivate hook; header arrays 128; only Masterseed
  secrets offered for load; no label-scan deletion of user secrets.
- **G14:** manifest only on `--clean` builds; toolchain identity/versions +
  `SOURCE_DATE_EPOCH`; deterministic kernel/initramfs inputs; two clean
  release builds after the Linux 7.3.11 + Goldfish v0.6.0 rebase and
  follow-up fixes verified byte-identical 2026-12-25 (`e31e84dc…`, logical
  words `congress lucky habit rare`).
  Manifest generation/signing and supply authenticity are handled by the
  GitHub CI workflow (`.github/workflows/ci.yml`, build provenance
  attestations); upstream build authenticity is out of scope.
- **G15:** startup SHA-256 self-test in `main_goldfish.cpp` (refuses to
  start on mismatch); dev `--selftest sha` passes on the Nexus 5 for
  legacy mbedTLS one-shot/streaming, PSA one-shot/streaming, and the plain
  `crypto_utils` fallback (2026-12-25).  `device_verify.c` and
  `seedkeeper.c` both use the verified mbedTLS implementation; the old
  wrong-digest comments were a caller stack/seek bug, now documented and
  covered by the host backend test + on-device self-test.
- **G10:** simulator builds run the pthread workers
  (`GOLDFISH_NEXUS_WORKERS=1`) against the fault-injecting mock card
  (`mock_delay`, `mock_drop_after_login`, `mock_drop_next`, `mock_swap`,
  `mock_replay`, `mock_stats`); e2e regressions cover replay (no PIN sent),
  swap after login on load/save/delete (card B untouched, same-card retry),
  cancel during delayed operations (no partial state, PIN still accepted).
  `device_verify` accepts a test disk path and host tests cover bad header
  CRC, primary/backup mismatch, duplicate names, missing recovery, and
  missing chain partitions (all fail closed).
- **Open / hardware only:** release delivery test to `recovery` and hardware
  verification of stale-BCB boot behavior (ignored by design; check normal
  boot, Vol+ gate timeout, wipe boot on power-off and panic with stale
  `boot-recovery` / `bootonce-bootloader` in `misc`).  GitHub CI workflow is
  added for manifest/image supply + provenance attestations.  Audit code
  findings G1–G16 are closed (see §5.2 for the follow-up review);
  accepted decisions: XBT/BTC notification sufficient, SeedKeeper treatment
  sufficient, Android co-existence user choice (mitigation: flash release to
  both `boot` and `recovery`), crash/unexpected-power-off mitigation is a
  follow-up firmware boot+power-off (another power-off cycle triggers the
  wipe) or forced-bootloader power-off without a charger.

## 5.2 2026-12-25 follow-up review disposition

Follow-up review archived at `archive/security-review-followup-2026-12-25.md`
(reviewed outer `a809eef` / goldfish `6ab7dd7` / kernel `e769008`; it also
inspected the published `v0.6.0-rc0` image).  **`v0.6.0-rc0` is not for use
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
- **F4 (Medium, crash wipe) — accepted with documented mitigation.**  A
  wipe power-off is expected to perform a short second (wipe) boot with a
  few quick notification-light blinks before powering off.  If that
  second boot/completion signal does not happen, assume wipe failure and
  perform another firmware boot and power-off (another power-off cycle
  triggers the wipe), or force the bootloader with Volume-Down + Power and
  choose **Power off** there, without a charger.  Flash the release image to
  both `boot` and `recovery` so Android cannot start.  Forced crash/panic
  wipe testing on hardware remains open.
- **F5 (Medium, release process) — addressed except base-image digest
  pinning.**  Kernel commit is pinned in `components/nexus5/kernel-commit`
  and checked by the environment/build/CI; final tags matching `v?X.Y.Z`
  build twice on independent fresh runners with ccache disabled and compare
  bytes, while pre-releases/manual runs build once with ccache and are not
  gated; malformed version tags fail; actions are pinned by commit hash;
  version detection accepts both `v*` and numeric tags; the release runners
  install pinned Ubuntu 26.04 snapshot toolchain packages via
  `scripts/ci-release-toolchain.sh`; the manifest records exact toolchain
  versions.  Pinning the base runner image by digest remains a documented
  optional hardening item.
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

## 6. Open items / audit notes

- External audit still needs to cover upstream Goldfish core parsers,
  third-party crypto/QR libraries (not fuzzed here), and kernel
  drivers/camera stack.  Hardware/physical attacks and upstream build
  authenticity are out of scope.
- Reproducible release builds are verified locally on two clean builds
  (`e31e84dc…`, logical words `congress lucky habit rare`, after the
  follow-up, battery and SeedKeeper fixes); GitHub CI
  (`.github/workflows/ci.yml`) builds final tags (`v?X.Y.Z`) twice on separate
  fresh runners with ccache disabled and pinned Ubuntu snapshot toolchain
  packages against the pinned kernel commit, checks byte-identical
  image/manifest, attests the exact compared bytes, and uploads them (RC/manual
  runs build once with ccache and are not reproducibility-gated).  Local
  manifests are unsigned files; supply trust comes from the CI attestation +
  hash check.  Digest-pinning the base runner image and full PlatformIO
  dependency pinning remain open build-process hardening items (screenshots
  and host/e2e tests are reproducible in repeated runs).
- Hardware validation of the release image (2026-12-26) passed for camera
  scanning with `CONFIG_UNIX=y`, SeedKeeper, and battery/charger.  Still
  pending: delivery to `recovery` on hardware, power-off wipe completion
  (second boot with a few quick completion blinks), a forced crash/panic
  wipe, and stale-BCB boot modes.  `v0.6.0-rc0` must not be used; publish a
  new release from this tree.
- XBT/BTC selection and SeedKeeper card trust are accepted project decisions
  (explicit warning; trusted card model); no further audit action.

Verification pointers: build/dev commands in [`build.md`](build.md),
camera pipeline in [`camera.md`](camera.md), architecture/deviation rationale
in [`design.md`](design.md), and current status/open items in
[`status.md`](status.md).
