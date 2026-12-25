# Hardware posture: modem/radio and TrustZone/QSEECOM

Imported from the sibling kern-nexus investigation and re-checked against
this port's mainline Linux 7.3 kernel, DTS and config:
`kern-nexus/docs/archive/research/hardening-kern-nexus5.md` (boot chain,
modem strip, radio partition), `kern-nexus/docs/hardware.md` (modem
inactivity, wireless banlist), `kern-nexus/docs/kernel.md` §3 (reserved
memory/carveouts) and `kern-nexus/docs/design.md` §10 (modem posture,
QSEECOM/TZ).  Mainline 7.3 differs from kern's 3.4/6.16 work in driver
names (Q6V5 versus PIL) and QSEECOM implementation; the facts below were
checked in `../linux` and on the Nexus 5 dev image (2026-12-25).

## 1. Modem (MPSS) and radio

### How the modem is loaded on hammerhead
The MSM8974 modem is a separate Hexagon DSP (MPSS / q6) with its own
reset, clocks, regulators and DDR carveout.  The OEM boot chain does not
load it: the `bootloader` container (SBL1, TZ, RPM, aboot, SDI, imgdata)
has no MPSS payload, and SBL1/LK only load `boot`/`recovery` images.
MPSS is loaded only by the HLOS: a Linux remote-processor driver
(`qcom_q6v5_mss` / the older PIL driver) authenticates and starts the MBA
first, then loads the modem firmware from the modem/radio partition
(`modem` in the GPT; the factory `radio-hammerhead-*.img` target) using
the reserved `mpss` + `mba` memory regions, then deasserts the MSS reset
and enables the Q6 clocks.  `modemst1`/`modemst2` (EFS) and the radio
FAT contents are only touched by that driver/stack.

### What happens in goldfish-nexus (modem never used)
- **Drivers off:** both kernel configs disable the mainline loaders:
  `# CONFIG_QCOM_Q6V5_MSS`, `# CONFIG_QCOM_Q6V5_ADSP`,
  `# CONFIG_QCOM_Q6V5_PAS`, `# CONFIG_QCOM_Q6V5_WCSS`,
  `# CONFIG_QCOM_WCNSS_PIL`, `# CONFIG_QCOM_WCNSS_CTRL`,
  `# CONFIG_QCOM_APR`, `# CONFIG_QRTR`.  `CONFIG_QCOM_MDT_LOADER=y` is
  only a helper; with no Q6V5/PIL client nothing calls it.  The old 3.4
  symbol `CONFIG_MSM_PIL_MSS_QDSP6V5` is also banned in
  `components/nexus5/kernel-configs/all.banlist`; the build gate now bans
  the mainline Q6V5/WCNSS/APR/QSEECOM symbols too, so a future config
  change cannot silently enable them.
- **DTS nodes unbound:** the shared DTS declares
  `remoteproc@fc880000` (`qcom,msm8974-mss-pil`) and
  `remoteproc@fe200000` (`qcom,msm8974-adsp-pil`) with `status = "okay"`,
  but with the drivers absent they stay unbound platform devices
  (`fc880000.remoteproc`/`fe200000.remoteproc` exist, no driver/module
  bound).  No probe, no firmware request, no `/dev/subsys_modem`, no
  `/dev/subsys_adsp`.
- **Core held off:** no driver deasserts the MSS reset or enables the
  modem clocks.  The clock controller disables unused clocks at boot; on
  the dev image `/sys/kernel/debug/clk/clk_summary` showed
  `gcc_mss_q6_bimc_axi_clk` and `gcc_lpass_q6_axi_clk` with enable and
  prepare counts **0** (the boot log also notes the clock controller's
  `sync_state()` pending on the unbound `fc880000.remoteproc`, after
  `clk: Disabling unused clocks`).  With the core not started it cannot
  master DDR, has no running firmware, and no QMI/QRTR/SMD modem
  endpoints exist (SMD/RPMSG kept enabled are for RPM/regulators, not a
  modem).
- **Reserved memory untouched:** the DTS reserves the modem-side regions
  with `no-map`: `mpss@8000000` (81 MiB), `mba@d100000` (1 MiB — the MBA
  loader image area), `wcnss@d200000` (10 MiB), `adsp@dc00000` (25 MiB),
  `venus@f500000` (5 MiB), `smem@fa00000` (2 MiB), `tz@fc00000` (1.375
  MiB), `rfsa@fd60000` (128 KiB).  Linux's allocator never hands them
  out and no driver maps `mpss`/`mba`/`wcnss`/`adsp`/`venus`; `smem` is
  mapped only for RPM/SMP2P state/regulator communication (not modem
  firmware or payload), and `tz` is the secure-world carveout the normal
  kernel cannot map.  `/proc/iomem` does not list `no-map` regions (it
  showed none of `mpss/mba/adsp/tz/smem`); the DT nodes and sizes are the
  authoritative record.
- **Radio/EFS untouched:** the kernel and app never mount or read the
  `modem` partition, `modemst1`, `modemst2`, `fsg`, `fsc`, `DDR`, or
  `ssd`; release builds perform no flash writes at all (BCB is ignored;
  `misc` is read only for the lock byte by `device_verify`, dev images keep
  dev-only shell BCB helpers).  `radio` and EFS are not modified by a
  signer boot or by the power-off wipe.
- **No cellular connectivity:** with no modem stack, no QMI/QRTR, no
  network drivers and the kernel banlist (`WLAN`/`WIRELESS`/`BT`/`WWAN`/
  `RMNET`/`QRTR`, etc.), the device has no cellular, Wi-Fi or Bluetooth
  function; NFC is the only wireless interface (see `design.md`).

### Implications and residual risks
- **Reduced attack surface:** no modem firmware upload path, no running
  MPSS/Q6V5 firmware, no `/dev/subsys_modem`, no QMI/QRTR network
  endpoints, no modem DMA into Linux memory; the modem cannot observe or
  modify the signer's memory.
- **Residual hole is Android in `boot`:** a plain power-on boots the
  untouched Android kernel, whose 3.4 kernel *does* contain the modem
  PIL driver and will load the signed MPSS from the `modem` partition and
  touch EFS/radio.  Goldfish cannot prevent Android from doing this.  On
  a signer unit, neutralize/remove Android (`boot`); see `security.md`
  §4.  Boot hygiene matters too: start the signer only from a complete
  power-off (cold boot, USB disconnected), not from a running/previous
  Android or charger boot, so no previously started MPSS retains DDR
  access across a warm reset.
- **Radio-partition removal proposal (from kern hardening research, not
  done/tested here):** erasing/emptying the `modem` partition
  (valid-FAT replacement, or erase) stops Android from loading MPSS
  firmware.  LK/SBL1 never read that partition and fastboot can restore
  the factory `radio` image, so it should not brick fastboot; the exact
  Android boot/init effects need a sacrificial-test before fleet use.
  Keep the factory `radio` image for restore.  This is optional hardening
  beyond the normal Goldfish installation.
- **Verification recipe:** on a dev image (`bash scripts/build-image.sh
  --dev`, `fastboot boot`), check: no `/dev/subsys_modem`/`adsp`; no
  driver bound to `fc880000.remoteproc`/`fe200000.remoteproc`;
  `clk_summary` shows `gcc_mss_q6_bimc_axi_clk`/`gcc_lpass_q6_axi_clk`
  enable/prepare counts 0; the DTS reserved-memory nodes exist.  A true
  cold-boot clock check (as kern did on 3.4) is recommended for the
  audit; the goldfish check above was on a warm `fastboot boot` dev
  image.

## 2. TrustZone (TZ) and QSEECOM

### What TZ is on hammerhead
The OEM boot chain authenticates and loads TZ (Qualcomm secure world)
from the `tz` partition, alongside RPM/SDI/aboot (`tz_region` is
`no-map`, 1.375 MiB at `0xfc00000`; `tzb`/`tz` GPT entries are part of
the bootloader chain hashed by Analyze Device).  TZ runs independently
of Linux; it hosts the Qualcomm secure services and is the anchor of the
fused OEM secure-boot chain up to `aboot`, but on this device LK does
**not** verify the `boot`/`recovery` images, and our unlocked bootloader
means our image is not authenticated by TZ/LK.

### What QSEECOM is, and what is present here
- **kern-nexus context:** the 3.4 Android-derived kernel had the old
  `CONFIG_QSEECOM` driver (`/dev/qseecom`), the interface Android uses to
  load/sign TrustZone applications (TAs) from userspace.  kern stripped
  it from release bare builds and kept it in dev only for bench
  experiments: the driver registered its char device and nothing in kern
  opened it; enabling it adds the ~3.5k-line ioctl parser + SCM channel
  attack surface, and fused secure boot rejects arbitrary TZ apps
  anyway.  It never provided a secret store for kern (TZ-backed key
  needs TA images plus a client protocol, and the unlocked bootloader
  caps trust; the sealed-vault/pairing work was parked for that reason).
- **goldfish-nexus mainline 7.3:** mainline has a different
  `CONFIG_QCOM_QSEECOM` (`drivers/firmware/qcom/qcom_qseecom.c`), a
  client-framework driver for the Secure Execution Environment (for
  example the UEFI Secure Application `uefisecapp`, which needs EFI);
  it is not the old Android TA-loader char device.  Both kernel configs
  have `# CONFIG_QCOM_QSEECOM is not set` (and its UEFI-secapp client
  depends on it, so off too), and `CONFIG_QCOM_SCM=y` remains only as
  the kernel-internal SCM call plumbing needed by platform drivers.
- **What runs when unused:** TZ itself is still loaded by the OEM chain
  and runs in the secure world; Linux has no QSEECOM client, no
  `/dev/qseecom`/`/dev/qsee`, no TEE app loader, no TA loaded by us, no
  UEFI secapp/efivarfs, and no userland path to issue TEE operations.
  The `tz` carveout is `no-map` and never mapped by Linux.  `QCOM_SCM`
  is used by kernel drivers for low-level firmware calls; it is not a
  general userland TEE interface.

### Implications
- **Smaller attack surface:** no `/dev/qseecom` ioctl parser, no TA
  loading path, no UEFI secure-app client exposed to userspace; the
  secure world is not reachable by the signer's userland.
- **No secure-world secret protection:** Goldfish cannot store keys,
  PINs or anti-phishing secrets in TZ; seeds/keys/passphrase remain in
  Linux RAM only (mlockall + non-dumpable + supervisor exit/INIT_ON_FREE
  + RAM wipe).  A TEE-backed store on this port would require enabling
  QSEECOM, shipping TA images and a client protocol, and would still be
  capped by the unlocked bootloader/no OEM key provisioning — the same
  conclusion as kern's parked sealed-vault work.
- **No trust from "SECURE BOOT - enabled" on the fastboot screen:** the
  fused chain authenticates PBL→SBL1→TZ/RPM→aboot only.  It does not
  authenticate our `recovery`/`boot` images; external hash comparison
  via a RAM-booted dev image remains the trust anchor (`security.md` §4).
- **Verification:** on the dev image `/dev` has no `qseecom`/`qsee`
  node, and the built `.config` confirms `CONFIG_QCOM_QSEECOM` off and
  `CONFIG_QCOM_SCM=y`.

## 3. Boot-chain and hardening research carried over

The kern research notes also cover the OEM boot proof-of-work chain,
bootloader locking (locked refuses fastboot boot/flash/erase on
hammerhead but does not verify images; unlocking remains available from
the menu), EDL/chip-off caveats, and the `no-map` reserved-memory map
(127 MiB of modem/ADSP/WCNSS/Venus/SMEM/TZ/RFSA/MBA carveouts).  Those
findings are summarised in `security.md` §1–§3; the full kern documents
remain the detailed source for this port's shared hardware.

## References
- kern-nexus: `docs/archive/research/hardening-kern-nexus5.md`,
  `docs/archive/research/kern-nexus-bootloader-locking.md`,
  `docs/hardware.md`, `docs/kernel.md`, `docs/design.md` (§10).
- This repo: `docs/security.md`, `docs/design.md`,
  `components/nexus5/kernel-configs/{7.3.config,7.3-dev.config,all.banlist}`.
