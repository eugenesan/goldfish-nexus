/*
 * Device-state measurement for the "Verify Device State" page.
 *
 * Hashes the flashed partitions that carry the boot chain, so the user
 * can compare the result against expected values (published image manifest
 * hashes/words).  Adapted from kern-nexus; no file-state hash is
 * included because goldfish-nexus keeps no persistent app files.
 * This is tamper-evidence, not verification: on an unlocked
 * bootloader nothing on the device can prove the measurement code
 * itself is the code the user thinks it is; a swapped firmware can
 * display any value.  A runtime match proves nothing -- the trusted
 * check is booting a known dev image from the host (fastboot boot) and
 * comparing the full SHA-256 values against the published manifest.
 * Measurement fails closed when any partition or GPT validation fails.
 *
 * All functions are blocking and read-only; call them on a worker
 * task.  Weak symbols: targets without this platform component
 * (host simulator) report "unavailable".
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

typedef struct {
  /* SHA-256 over the whole partition (raw bytes, partition size). */
  uint8_t aboot_sha[32]; /* aboot (LK) partition, located via GPT by
                            name (raw segment image on-device) */
  uint8_t bootloader_chain_sha[32]; /* aggregate over the bootloader-chain
                            partitions by GPT name: sbl1, sbl1b, rpm,
                            rpmb, tz, tzb, sdi, aboot, abootb, laf */
  uint8_t gpt_sha[32];   /* primary + backup GPT headers and entries */

  /* Logical Android boot-image hashes for boot and recovery:
   * SHA256(header page || kernel || ramdisk), page-aligned sections.
   * Zero when the partition does not hold an ANDROID! image. */
  uint8_t boot_logical_sha[32];
  uint8_t recovery_logical_sha[32];

  /* Whole-device fingerprint over the stored state only:
   * SHA256(domain || gpt || aboot || bootloader-chain || boot ||
   * recovery || unlocked).  Domain v2 (v1 covered aboot/boot/
   * recovery/lock without GPT and the bootloader chain). */
  uint8_t global_sha[32];

  /* Lock flag from the devinfo partition (plain eMMC on
   * hammerhead): 1 unlocked, 0 locked, -1 unknown.  Reported for
   * information only; the byte is writable by root code. */
  int unlocked;

  char uname_a[384];    /* "uname -a" line (Linux sysname/nodename/release/version/machine) */

  int ok; /* 1 when every read succeeded */
} device_verify_result_t;

/* Measure everything.  Returns 0 on success (result->ok set),
 * -1 on hard failure. */
int device_verify_measure(device_verify_result_t *out);

/* Host-test hook: override the whole-disk image path (default
 * /dev/mmcblk0).  Pass NULL to restore the default. */
void device_verify_set_disk_path(const char *path);

/* Light fingerprint for the power-off confirmation page: the same
 * whole-device fingerprint as the full measure (domain || gpt ||
 * aboot || bootloader-chain || boot || recovery || unlocked), plus
 * the recovery logical hash.  Blocking; call on a worker.  Returns
 * 0 on success. */
int device_verify_light_fingerprint(uint8_t global_sha[32],
                                    uint8_t recovery_sha[32]);

/* Four BIP39 words from independent 11-bit slices of the hash
 * (~44 bits) for the power-off dialog, where only words fit.
 * Word buffers must hold 32 bytes each. */
void device_verify_words4(const uint8_t sha[32], char w1[32], char w2[32],
                          char w3[32], char w4[32]);

#ifdef __cplusplus
}
#endif
