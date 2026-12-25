# Security model, limitations and secure use

**Scope:** the Nexus 5 device firmware of goldfish-nexus: `components/nexus5`,
`components/goldfish`, `components/camera`, `components/nfc`,
`components/seedkeeper`, the goldfish firmware fork changes
(`goldfish/firmware/src/app/{ui,seedkeeper_card,qrscan,psbt_review,unified_sighash}*`),
the Nexus kernel configs (`components/nexus5/kernel-configs/7.3*.config`), the
shared-kernel wipe/PON changes in `../linux/arch/arm/mach-qcom/wipe.c`, and the
image build/publish scripts.

**Out of scope:** the Dove companion app, desktop simulator/dev tooling as
deployed code, and the inherited upstream Goldfish core (wallet, PSBT parser,
UR/QR decoders, word reader) beyond the deviations recorded in
[`design.md`](design.md).  Those are not re-audited or fuzzed here.

**Status:** this is the project's own security review, prepared as the
starting point for an external audit — not an external audit result.  It
incorporates the kern-nexus audit findings and follow-up review and records
what carries over, what is different on the stateless Goldfish port, and
what remains accepted risk.

## 1. Trust model and hardware limits

- **Boot chain:** the hammerhead SoC chain (PBL → SBL1 → TZ/RPM → `aboot`/LK)
  is OEM-signed, but LK does **not** authenticate the `boot` or `recovery`
  images.  The project installs the release image in `recovery` and leaves
  `boot` untouched.  The bootloader is **unlocked**: anyone with physical USB
  access can `fastboot boot`, `fastboot flash` or `fastboot erase`.
  Locking (`fastboot oem lock`) blocks fastboot on this device but does not
  add image authentication (the device lacks signed-kernel/AVB support), and
  it would block the trusted RAM-boot verification procedure below; the
  project does not treat a locked bootloader as a trust boundary.
- **Co-installed Android:** the untouched `boot` partition boots stock
  Android on a plain power-on.  Root on that Android can write flash
  (including `recovery`), load the modem (radio partition firmware) and
  persist across signer uses.  A device trusted with real funds should be a
  dedicated signer unit with Android neutralized/removed (see §5); a daily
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
  build/verification host.  Source archives are SHA-256 pinned; the build is
  not reproducible (§4.7).

## 2. What is in place

- **Stateless signer:** seed, keys, passphrase, PSBT and settings live in
  RAM only.  Settings (brightness, screensaver, session timeout) reset on
  every boot.  Release images do not mount or read device storage; there is
  no `/data` mount, no persist partition handling, and the app writes nothing
  to flash.  The only flash writes are boot-hygiene BCB clears in the kernel/
  init (`misc` page) and the kernel's own wipe-boot BCB clear.
- **No network / minimal target:** Wi-Fi, Bluetooth and cellular drivers are
  excluded by the kernel config banlist; the kernel modem loader
  (`MSM_PIL_MSS_QDSP6V5`) is banned; NFC (BCM2079x) is the only wireless
  interface.  No Python or MicroPython runs on target.  Release builds have
  no serial shell, no busybox, no selftests, no ACM endpoints, no UI command
  hooks; debugfs is not mounted.
- **RAM handling and wipe:** `mlockall`, non-dumpable process,
  `INIT_ON_FREE` + `INIT_ON_ALLOC`, framebuffer scrub before power-off and
  clear at boot.  The app runs as a child of a small PID 1 supervisor; on
  power-off the child exits (pages zeroed on free), the supervisor kills the
  remaining children, waits a grace period, then requests `POWER_OFF`.  The
  kernel intercepts it, writes the persistent-RAM wipe marker and warm-
  reboots into `recovery`; the wipe boot zeroes free RAM and unattached CMA,
  clears the marker and BCB, programs the PMIC shutdown path, blinks the
  notification LED (~2.4 s completion signal) and powers off.  The marker is
  armed by the app at every start, so a panic/watchdog restart that is
  followed by a signer boot wipes RAM then.  Session timeout in release
  builds defaults to 300 s (wipes and powers off); the screensaver (60 s)
  closes camera pages.
- **SeedKeeper/NFC:** real SeedKeeper C stack over NFC-A ISO-DEP polling
  only (no listen mode).  Cards without a secure channel are refused;
  plaintext mode is refused; the card's authentikey is recovered from its
  handshake signature and pinned for the operation; export signatures are
  verified; PIN and secret buffers are scrubbed; identification shows 4
  BIP39 words plus a 16-hex ID and the full SHA-256 fingerprint, with a
  volatile NEW CARD marker (nothing persisted).  `sk_card_fingerprint_words`
  and the identify screen are on the card flow only; the PIN is sent only
  inside the secure channel.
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
- **Device verification (About → Analyze Device):** computes logical
  boot/recovery hashes, hashes of the bootloader chain (`sbl1`, `sbl1b`,
  `rpm`, `rpmb`, `tz`, `tzb`, `sdi`, `aboot`, `abootb`, `laf`), the full GPT
  (primary + backup headers/entries), and the lock flag; the whole-device
  fingerprint (domain v2) combines those with boot/recovery logical hashes.
  Power-off shows 4 fingerprint words (~44 bits); the full hashes are on
  the Analyze page.  The page states fingerprints are reference-only and
  that validation requires freshly flashed or `fastboot boot`ed firmware.
- **Kernel/build hardening:** kernel modules and Android RAM console are
  off; `PANIC_TIMEOUT=0`; release kernel disables `CONFIG_DEVMEM`,
  `CONFIG_DEVPORT`, `CONFIG_DEBUG_FS` and `KALLSYMS_ALL`, and enables
  `HARDENED_USERCOPY`, `SLAB_FREELIST_RANDOM/HARDENED`,
  `SECURITY_DMESG_RESTRICT`.  The release boot cmdline is quiet
  (`loglevel=3`, no earlycon); dev keeps debug interfaces and `loglevel=7`.
  Dependency archives are SHA-256 pinned; each manifest records the outer,
  goldfish and kernel commit IDs and the kernel config variant.
- **Dev vs release:** dev images are deliberately insecure (autostart
  without the Vol+ gate, serial shell + busybox + ACM shell/transfer/log
  endpoints, selftests, UI command FIFO, session timeout off, no power-off
  wipe-intercept kernel).  Use dev images only for development and for the
  trusted RAM-boot verification run, never with real funds.

## 3. Limitations and accepted residual risks

1. **No firmware authentication on the device (unlocked bootloader).**  A
   swapped `recovery` image can display any fingerprint, words or behavior.
   Runtime Analyze/fingerprint values are diagnostic only; the trusted check
   is a RAM-booted dev image from a trusted computer, plus external hash
   comparison (§5).  Fastboot RAM dumping/flashing, EDL, chip-off and physical
   resets bypass all on-device measures.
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
   the power-off page warns; disconnect USB before powering off.
3. **Co-installed Android.**  Root malware on the Android `boot` partition
   can rewrite `recovery`, read flash, and load the modem.  Use a dedicated
   unit with Android neutralized; do not rely on a dual-purpose phone for
   high-value seeds.  Boot-hygiene: start the signer only from a complete
   power-off with USB disconnected (hold Vol+), not from a running/crashed
   Android or charger boot.
4. **No device unlock PIN and no lock screen.**  The signer itself has no PIN;
   anyone who powers it on or picks it up while a seed is loaded can use it.
   The screensaver blanks the screen and closes camera pages but does not
   unload the seed.  The session timeout is the only automatic boundary; it
   is configurable in Settings and can be turned off.  Power off (menu,
   hold power ≥400 ms) when done; keep the session timeout enabled and short.
5. **SeedKeeper cards are trusted, not pinned.**  There is no pairing
   enforcement; a malicious/swapped card can complete the protocol, can
   supply a known seed in the card-new flow (card-generated entropy is not
   mixed with device entropy — project invariant), and can learn a PIN if
   the user ignores identification.  Identify shows 4 words plus the 16-hex
   ID and full SHA-256; compare them.  Prefer dice/coin-generated seeds for
   highest assurance; store the card tamper-evidently.
6. **SeedKeeper card PIN and retry limits** are enforced by the card; a
   backed-up/cloned card is outside the device's control.  The card's PIN is
   a card credential, not a device login.
7. **Unified sighash `0x21` is non-standard/experimental.**  The digest has
   no chain/genesis separation; if another chain adopts 0x21, a signature
   could be replayed across chains sharing the same transaction/UTXO.  Use
   it only with a wallet that understands it and where the replay
   assumption is acceptable.  Only segwit-v0 ECDSA is supported; taproot is
   not part of the signing path (helpers exist only for test vectors).
8. **Build supply chain / reproducibility.**  Source archives are hash-
   pinned, but PlatformIO toolchains/Unity test dependencies and the host
   toolchain are not fully pinned, and the build is not reproducible (the
   kernel build timestamp changes the logical hash and global fingerprint of
   a fresh build).  Compare against the published manifest of the exact
   release image (file SHA-256, logical SHA-256/words), not a rebuild.
   There is no on-device update or anti-rollback; flashing is manual via
   fastboot and old images can be reflashed by an attacker with USB access.
9. **Open attack surface / not audited here:** kernel and its drivers
   (camera V4L2/CAMSS, NFC, input, display), libwally/secp256k1/mbedTLS,
   quirc/UR/PSBT parsers, and the upstream Goldfish app core; no fuzzing was
   done in this pass.  The app runs as root; a memory-safety bug in any
   parsing path could break the RAM confidentiality of the loaded seed.
10. **Crypto random timing:** the card secure-channel ephemeral keys come
    from the kernel CRNG; the hardware RNG seeds it during boot, but there
    is no explicit userspace block until fully seeded (UI/PIN entry happens
    after boot; no evidence of a practical issue).

## 4. Secure-use recommendations

### Device preparation (dedicated signer)
- Use a dedicated Nexus 5 for real funds.  Install the release image to
  `recovery` (never flash `boot` with a dev image; release delivery is
  `recovery` only).  On a dedicated unit, neutralize or remove the Android
  `boot` partition (and consider the radio/modem partitions per the kern
  hardening notes) after understanding that this is outside the normal
  installation and must be tested on a spare unit; keeping a networked
  Android on the same phone is an accepted convenience risk only for
  low-value use.
- Keep the bootloader state in mind: it is unlocked for flashing and for
  trusted `fastboot boot` measurement; locking does not authenticate images.
  Keep physical custody; store phone and card separately and/or in
  tamper-evident bags; inspect for tampering; do not leave the device
  unattended while a seed is loaded.

### Verifying firmware before you trust it
1. Obtain the release image + manifest from a trusted source; verify the
   image file SHA-256 against the manifest (and the manifest's provenance
   commits/config variant).
2. Flash the release image to `recovery` with fastboot from your trusted
   computer.
3. Boot the **dev** image from that same trusted computer with
   `fastboot boot artifacts/goldfish-nexus-bare-dev.img` (nothing is
   flashed; this code comes from your host, not from the phone's flash).
   In the dev UI open About → Analyze Device, compare
   `Recovery (logical)` (SHA-256 and words) with the release manifest's
   logical hash/words; optionally compare the bootloader chain/GPT rows and
   the device fingerprint against your prior notes.  A mismatch means do not
   enter a seed or PIN on this unit.
4. Reboot the device normally (Vol+ held) to start the installed release
   image.  On the installed image, About → Analyze is diagnostic only; a
   match there proves nothing against a swapped firmware.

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
  wipe power-off can take the charger-boot path instead.
- Seed generation: prefer physical dice rolls or coin flips (or drawn
  words) over card-generated seeds.  Verify the written backup before
  loading the seed; memorize/check words in private (camera and display are
  visible; QR backups can be photographed).
- SeedKeeper: treat the card as trusted.  Before entering the card PIN, use
  SeedKeeper → Identify and compare the words **and** the full SHA-256 (and
  the short ID); a NEW CARD marker means first contact this session.  Use a
  strong 4–16 character PIN; keep the card physically safe; do not use
  untrusted or unknown cards for real seeds.
- Transactions: review every recipient, amount, fee and change on the signer
  screen; compare with the wallet app.  Use `UNIFIED|ALL` only if your
  wallet requires or understands 0x21 and you accept the experimental
  replay caveat; verify the chip/row.  Native segwit only.
- Watch for physical/visual observation (shoulder surfing, cameras): the
  screen shows seed words, SeedQR and PSBT data.

### Development and test devices
- Dev images are for development and the RAM-booted verification step only.
  Never load a real seed or card on a dev image; they expose serial shells,
  selftests and transfer endpoints and do not carry the release wipe kernel,
  default-on session timeout, or release kernel hardening.  Use the
  `--release` variant for any delivered signer; verify its binary/manifest
  (no shell/busybox/selftest strings, release cmdline, release config).

## 5. Kern-audit findings: disposition for goldfish-nexus

| Kern finding | Status here |
|---|---|
| Hardcoded PIN/anti-phishing HMAC key | N/A — goldfish has no device PIN or persistent state; card PIN is verified by the card over the secure channel. |
| Trusting Android `/data` | Fixed by design — no `/data` mount or read in release; camd dev-file loads compile out; `/tmp` ramfs only. |
| No chain of trust; Android can rewrite recovery; plain boot root/TWRP | Accepted hardware limit documented above; recommendations: dedicated unit, neutralize Android, external hash check via RAM-booted dev image. Release has no TWRP UI; phone image is bare. |
| SeedKeeper never authenticated / plaintext downgrade / card-only seed | Auth/secure-channel/plaintext/export-signature fixes carried in the C stack and `seedkeeper_card`; identification shows words + 16-hex ID + full SHA-256. Card trust and card-only entropy remain accepted per project invariant; documented. |
| RAM wipe easy to sidestep | Marker armed at every start; power-off intercept + warm reboot into wipe boot; modules/RAM console off; supervisor exit + `INIT_ON_FREE`; PON shutdown programming; dev/prod kernels split. Crash/hard-reset/charger/dumper residuals documented. |
| Seed randomness unchecked | Goldfish does not generate seed entropy locally (dice/coins/draw/card); no local RNG. Card entropy trust documented. |
| Unified sighash taproot/script-hash gaps | Not applicable to this port's signing path: segwit-v0 ECDSA only; script code derived from descriptor claim; 166-vector gate; chain-separation risk documented. |
| Hygiene: memory scrubbing, NFC listen mode, logs, unpinned inputs | SeedKeeper scrubs PIN/secrets; NFC discovery is poll-only; release has no shell/ACM/selftest; pinned archives; remaining logs are non-secret trace values and UART console is quieted in release. |
| 1a runtime check presented as verification | About/Analyze wording states fingerprints are reference only, Recovery/Boot must match the firmware manifest, and Device fingerprint aggregates the complete state; trusted procedure documented (RAM-booted dev image). |
| 1b words too short | Power-off keeps 4 words (~44 bits) with full SHA-256 on Analyze; card identify shows 4 words + 16-hex ID + full SHA-256 (64 hex). Compare hex/full hash for paranoid checking. |
| 1c fingerprint drift | Not applicable — no persistent `/data` seed file; fingerprint covers stored flash state only. |
| 1d fingerprint depends on measuring image | Fixed — fingerprint covers stored state only (GPT, bootloader chain, boot/recovery logical, lock). |
| 1e bootloader-chain/backup GPT coverage | Implemented in device_verify: full primary+backup GPT and `sbl1/sbl1b/rpm/rpmb/tz/tzb/sdi/aboot/abootb/laf` chain aggregate; domain bumped to v2. |
| 2.1 NFC discovery params garbled | Fixed in `nfc_nci.c`: poll-only corrected parameter array. |
| 2.2 Unified tapscript leaf-version | N/A — taproot/tapscript not in the signing path. |
| 2.3 HMAC key file regeneration | N/A — no file-backed key. |
| 3.1 Card entropy mixing | Accepted trust in the card (project invariant: no local RNG; SeedKeeper new uses card generator). Documented. |
| 3.2 Unlocked-bootloader RAM dumper | Accepted residual; documented above with Vol-Down/fastboot/EDL/physical caveats. |
| 4.x BCB/partition/format edge cases | BCB wipe handling removed with `/data` handling (stateless); device_verify uses GPT names with safe fallbacks; no mkfs/e2fs use; cross-checked. |

## 6. Open items / audit notes

- External audit still needs to cover upstream Goldfish core parsers and
  third-party crypto/QR libraries (not fuzzed here), kernel drivers/camera
  stack, and the hardware attack surface.
- No reproducible build yet; release trust is manifest/hash based.
- PlatformIO/toolchain dependency pinning and screenshot/test reproducibility
  remain build-process hardenings.
- Unified sighash chain separation is a specification question upstream.
- Card trust (no pairing latch, card-only entropy for card-new) is an
  accepted product decision recorded in the project invariants.

Verification pointers: build/dev commands in [`build.md`](build.md),
camera pipeline in [`camera.md`](camera.md), architecture/deviation rationale
in [`design.md`](design.md), and current status/open items in
[`status.md`](status.md).
