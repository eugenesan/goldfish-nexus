# goldfish-nexus: security and bug review

**Date:** 2026-12-25

| Repository | Commit reviewed |
|---|---|
| `eugenesan/goldfish-nexus` | `e40bedf` |
| `eugenesan/goldfish` (fork; upstream base `ea64363`) | `ac29842` |
| `eugenesan/linux-msm8974`, branch `qcom-msm8974-7.3.y-wipe` | `b1e397c` |

**Method.** Source review of the project's own code, plus host tests that compile the project's unmodified sources against simulated cards and disk images. Nothing was run on a phone and no ARM image was built. Each finding says how it was established:

- **Reproduced:** shown by running the project's code on a PC.
- **By reading:** concluded from the source only.

Statements about LG's closed bootloader are inferred from Qualcomm LK (lk2nd). SeedKeeper card behaviour was checked against the public `Toporin/Seedkeeper-Applet` source.

## Summary

The stateless design removes a large part of what was wrong in kern-nexus, and most of the earlier findings are closed. I found no way to make the signer sign something other than what it shows.

The remaining serious problems are in the SeedKeeper flow and in the device check:

1. A fake card can pass "Identify card" and then collect the PIN.
2. After a lost NFC link, the signer sends the PIN, and during a save the seed, to whatever card is present.
3. Cancel does not stop card work. It can still save the seed, or replace the loaded wallet, after the user has cancelled.
4. The documented recovery check can pass while the phone boots a different recovery image.

I recommend fixing these four before using the signer with real cards or funds.

| # | Finding | Severity | Basis |
|---|---|---|---|
| G1 | Card identification can be replayed, and login isn't tied to it | High | Reproduced |
| G2 | Reconnect accepts any card: PIN, seed and delete go to the wrong one | High | Reproduced |
| G3 | Cancel doesn't cancel card work | High | Reproduced |
| G4 | The recovery check trusts a partition table the bootloader may not use | High | Reproduced (bootloader part inferred) |
| G5 | The RAM wipe can be missing without anyone noticing | Medium | By reading |
| G6 | Release kernel has USB host, USB input and serial SysRq; the UI says there is no USB | Medium | By reading |
| G7 | A kernel crash leaves the seed in RAM indefinitely | Medium | By reading |
| G8 | Power off waits for the flash measurement before wiping | Medium | By reading |
| G9 | Failed measurements still produce a normal-looking fingerprint | Medium | By reading |
| G10 | None of the phone-only code is covered by tests | Medium | By reading |
| G11 | PIN, secret and camera copies stay in RAM | Low | By reading |
| G12 | Unified sighash is chosen by the transaction, not the user | Low / design | By reading |
| G13 | SeedKeeper functional bugs | Low | By reading |
| G14 | Release provenance gaps | Low | By reading |
| G15 | Unexplained wrong SHA-256 results on ARM | Low, needs an answer | By reading |
| G16 | Wipe marker and partition-number edge cases | Low | By reading |

---

## High

### G1. Card identification can be replayed, and login isn't tied to it

**Where:** `seedkeeper.c:285` (`sk_recover_authentikey`), `seedkeeper_card.cpp` (`card_identify`, `sk_card_login`)

**Problem, part 1: Identify has no proof that the card is present.**

- The card's handshake reply is signed, but the signature covers only the card's own data. Nothing from the phone is included. The applet source confirms this (`InitiateSecureChannel`).
- `sk_card_identify` stops after that reply. It never checks that the card can use the resulting encrypted channel.
- Anyone who has held an NFC reader to the genuine card once, with no PIN, can record a reply and replay it for good.

**Problem, part 2: login ignores what Identify saw.**

- `sk_card_login` sets the expected identity from the same card it is about to send the PIN to, so the check always passes.
- The login flow never shows the card's words, and doesn't warn when the card is new.

**Test result:** a fake card replaying one recorded reply showed the same four words, the same ID and the same full SHA-256 as the genuine card. The NEW CARD marker didn't appear either, because the genuine card had already been seen in that session. At login it used its own key and received the PIN in clear. No warning was shown.

**Impact:** the procedure in `security.md` §4 (Identify, compare the full hash, then enter the PIN) doesn't protect the PIN.

**Fix:**

1. After the handshake, send `EXPORT_AUTHENTIKEY` (`0xAD`) through the secure channel. It needs no PIN and its reply is encrypted. Require a valid reply carrying the same key before showing any identity.
2. Keep the identified fingerprint in RAM and require it at login. If no card has been identified in this session, show the words and ask before sending the PIN. Nothing needs to be stored, so this fits the no-pairing decision.

### G2. Reconnect accepts any card

**Where:** `seedkeeper_card.cpp:198` (`sk_card_relogin`), used by info, list, export, delete and save

**Problem:** when the NFC link drops, the operation reconnects and repeats itself. The reconnect clears the known fingerprint and accepts whatever card answers, then sends the stored PIN and repeats the command.

**Test results:**

- **Save:** the link dropped after login to card A, and card B was then in the field. Card B received the PIN and the seed. The save returned success, so the user would see "Saved on the card".
- **Delete:** two honest cards with the same PIN. The delete was repeated on card B, and secret `0001` was destroyed on the wrong card. Secret IDs are small counters, so they collide between cards.

**Fix:** remember the fingerprint from login and require it on every reconnect. On mismatch, stop with "Different card". Don't repeat a delete or save automatically unless the same card is confirmed.

### G3. Cancel doesn't cancel card work

**Where:** `ui.cpp` (`sk_busy_cancel_cb`, `sk_work_fn:5867`, `sk_start_work:6061`), `seedkeeper_card.cpp:41`

**Problem:**

- `kern_nfc_cancel()` exists, but nothing in goldfish calls it. The worker keeps waiting for a card for up to 30 seconds after Cancel.
- `sk_work_fn` checks for cancellation in only two places. Save, new and delete have no check after login.
- The worker changes wallet state directly (`wallet_load`, `psbt_clear`, `pending = e`) from its own thread, while the user is already doing something else.

**Test results,** with the phone's worker threads enabled:

| Scenario | Result |
|---|---|
| Save, Cancel, back to Wallet, then a card comes near | The PIN was sent and the seed was saved to the card |
| Cancel while a secret was being read, then load seed B | The Wallet screen stayed up while the wallet underneath became the card's seed (`2320951e` changed to `73c5da0a`) |
| Next card operation after a Cancel, correct PIN | Fails once: `sk_start_work` cleans up the old worker and wipes the PIN just typed |

The second case has a narrow window (the last few card commands), but the signer then shows one wallet and signs with another. By reading, "SeedKeeper new" has the same problem and a longer window: it overwrites `pending`, which may by then hold a different new seed being backed up.

**Fix:**

1. Cancel should call `kern_nfc_cancel()`, and each new operation `kern_nfc_reset_cancel()`. Also connect the transport's `cancelled` hook.
2. The worker should only return a result. The UI thread should apply it, and only if the operation is still current.
3. Check for cancellation immediately before sending the PIN and before every write or delete.
4. Join the old worker before the PIN screen opens, not after the PIN is entered.

### G4. The recovery check trusts a partition table the bootloader may not use

**Where:** `device_verify.c:250` (`gpt_find`), `measure_gpt`; `security.md` §4, step 3

**Problem:**

- The check finds `recovery` through the primary partition table without verifying its checksum.
- Qualcomm LK does verify it, and falls back to the backup table if it is wrong.
- An attacker can damage the primary checksum and point `recovery` in the backup table at a malicious image stored elsewhere.

**Test result:** on such a disk image, "Recovery (logical)" was identical to the clean one and the measurement reported success, while the LK rule selected the other image. Only the "GPT" row and the device words changed, and the guide calls comparing those optional.

I couldn't confirm that LG's build of LK behaves the same way. The fix is cheap enough not to depend on that.

**Fix:**

1. Verify both header and entry checksums. Require the primary and backup entries to match, and partition names to be unique.
2. On any failure, show a red "Partition table inconsistent" message and no recovery hash.
3. Make the bootloader-chain and GPT rows a required part of the check.
4. Compare the full SHA-256, never only the words. Four words are 44 bits. An attacker can search for a matching image offline, and I estimate hours on a single GPU.

---

## Medium

### G5. The RAM wipe can be missing without anyone noticing

The wipe depends on several things that all fail silently:

- **Arming:** `wipe_arm()` (`main_goldfish.cpp:191`) ignores errors. If the kernel lacks the wipe code, nothing is logged or shown.
- **Build:** `build-kernel.sh` checks that forbidden options are off, but not that required ones are on. An unknown option is dropped by `olddefconfig` without an error. The plain `7.3.y` branch has no wipe code, and `env.sh` checks only the name of the local branch.
- **Install:** the wipe runs in whatever is on `recovery`. If a release image is started with `fastboot boot`, which `build-image.sh` suggests for testing, and `recovery` holds something else, there is no wipe.
- **Dev kernel:** it ignores a marker left by a crashed release session.

**Fix:** add a list of required options (`QCOM_RAM_WIPE_ON_POWEROFF`, `INIT_ON_FREE_DEFAULT_ON`, `INIT_ON_ALLOC_DEFAULT_ON`) checked after `olddefconfig`. In release builds, show a permanent warning if arming fails.

### G6. Release kernel attack surface

**Where:** `7.3.config`, hammerhead device tree, `ui.cpp:597`

- **USB:** the release kernel includes USB host mode, and the device tree enables OTG. USB keyboard/HID support is on by default. An OTG device can therefore reach the kernel's USB drivers. The home screen shows a "USB off" icon, inherited from hardware where that was true.
- **SysRq over serial:** `MAGIC_SYSRQ=y`, and its serial option and full command set are on by default. The Nexus 5 serial console is on the headphone jack. Someone with physical access can force an immediate reboot that skips the wipe.
- **Unneeded features:** TCP/IP with DHCP, network block device, Binder, BPF, kprobes, user namespaces, SATA and PCI. The README's "no network stack" is not accurate for the kernel.
- **Stack memory:** `INIT_STACK_NONE=y`.

**Fix:** disable USB host, HID, gadget and `MAGIC_SYSRQ` in release, and add them to a release-only ban list. Set `INIT_STACK_ALL_ZERO`. Remove the unneeded features over time. Until USB is off, remove the icon.

### G7. A kernel crash leaves the seed in RAM

`PANIC_TIMEOUT` is 0, so a panic hangs forever with the seed in memory. `PANIC_ON_OOPS` is off, so the kernel also continues after an internal error. An app crash is handled well: the supervisor powers off and wipes.

**Fix:** set `PANIC_ON_OOPS=y` and an immediate restart. A panic restart must also request `recovery` with a warm reset. Otherwise the phone boots Android with RAM intact.

### G8. Power off waits for the flash measurement

**Where:** `ui.cpp:5385` and `:5443`

Pressing "Power off" first waits for the fingerprint worker to finish, and only then wipes. The screen is frozen meanwhile and the session timeout can't fire. If the flash stalls, the seed is never wiped.

**Fix:** call `ui_wipe_and_power_off()` first. The process exits anyway, so there is no need to join the worker.

### G9. Failed measurements look normal

**Where:** `device_verify.c:523`, `:584`

- `measure_inner` always returns 0, so the power-off page shows fingerprint words even when parts couldn't be read.
- `ok` isn't cleared when `boot` or `recovery` can't be measured.
- Errors from the hash functions are ignored.

**Fix:** report every failure, and show "Measurement incomplete" instead of words.

### G10. The phone-only code is untested

The simulator, unit and end-to-end builds never define `GOLDFISH_NEXUS_TARGET`. The card worker, scan worker, power-off worker and native preview are therefore not exercised by any of the 182 unit or 123 end-to-end tests. The simulated card also never disappears, changes or responds slowly. G2 and G3 went unnoticed for this reason.

**Fix:** add a simulator build with the worker threads on, and a mock card that supports delay, link loss, card swap and handshake replay. The G1 to G3 tests in this review were built this way on a PC.

---

## Low and design

**G11. Leftover secrets in RAM.** The power-off wipe covers these, but they outlive their use:

- `sk_pin_copy` in `ui.cpp` is never cleared, so the card PIN stays in memory for the whole session. `security.md` says PIN buffers are scrubbed.
- `seedkeeper_export_secret` and `seedkeeper_import_secret` leave the last chunk of the secret on the stack.
- `sk_sc_init` and `sk_sc_unwrap` clear keys and plaintext with plain `memset`, which the compiler may remove. The error paths don't clear them at all.
- If power-off happens while the camera is running, the last picture stays in `/tmp/goldfish/frame`. Killing the process doesn't free that file, so only the wipe boot clears it.

**G12. Unified sighash is chosen by the transaction.** Any scanned transaction can request `0x21`. The signer accepts it with an informational label. Since the digest has no chain identifier, add a setting that is off by default, and show a warning rather than a label when it is on.

**G13. SeedKeeper functional bugs:**

- The transport has no `reactivate` hook, so the five handshake retries fail immediately after a lost link.
- A card with more than 32 secrets can't be listed or loaded from. Cleanup of leftover temporary seeds also silently stops working on such cards.
- "BIP39 mnemonic" secrets are offered for loading, but the loader only understands the Masterseed format.
- `cleanup_temp_secrets` deletes any secret labelled `goldfish-temp`, including one the user named that way.

**G14. Release provenance:**

- With `SKIP_GOLDFISH=1` or `SKIP_KERNEL=1`, the manifest records the current commits even though older binaries were packed.
- Manifests aren't signed, and the whole verification procedure rests on them.
- Fixing the kernel build timestamp, user and host, the initramfs file times and `gzip -n` would remove the known causes of non-reproducible builds.

**G15. Unexplained wrong SHA-256.** Comments in `device_verify.c:28` and `crypto_utils.c` say the older mbedTLS SHA-256 calls give wrong results on ARM while PSA is correct. In the pinned mbedTLS, PSA calls those same functions, so that explanation can't be complete. The stack overflow and missing seek described in the same file are likelier causes. `seedkeeper.c` still uses the older interface. Find the real cause, and add a SHA-256 self-test at startup.

**G16. Edge cases:**

- `krux_marker_write` can be moved to another CPU core between writing the marker and flushing the cache. Disable preemption, or flush by address.
- Both `bare_init.c:147` and `wipe.c` write to partition 15 by number. Look up `misc` by name.
- The completion blink shows that the wipe code ran, not that the memory was checked.

---

## Status of the kern-nexus findings

| kern | Topic | Status in goldfish-nexus |
|---|---|---|
| A1 | Runtime check shown as verification | **Mostly fixed.** The UI and guide say it is reference only. The header comment in `device_verify.h` still claims a swapped firmware "must still produce the expected hashes" |
| A2 | Words too short | **Improved** to 44 bits, with full hashes available. See G4 |
| A3 | Fingerprint changes every boot | **Fixed** (no stored state) |
| A4 | Depends on the measuring image | **Fixed** |
| A5 | Coverage gaps | **Fixed**, but the table's validity isn't checked (G4) |
| A6 | NFC parameters garbled | **Fixed.** The array matches the one I gave |
| A7 | Tapscript signing | **Not applicable** |
| A8 | HMAC key file | **Not applicable** |
| A9 | Card entropy | **Accepted by the project** and documented. Mixing in user dice rolls would remove the trust without adding a device RNG |
| A10 | RAM dump through fastboot | **Accepted** and documented |
| A11 | No chain separation | **Open**, documented. See G12 |
| A12 | Partition and boot-control edge cases | **Mostly removed.** Fixed partition number remains (G16) |
| B4 | Cards not authenticated | **Regressed.** The secure channel and export signatures are kept, but identification can be bypassed (G1, G2) |

## What looked sound

- **Signing:** `0x21` is accepted only for native segwit inputs. Script code comes from the verified key or descriptor, not from the transaction. Every signature is checked again before it is shown.
- **Dev/release separation:** the serial shell, file transfer, self-tests and command hooks are compiled out of release.
- **Kernel wipe:** it runs before normal memory use and covers free, high and CMA memory. The marker is cleared only afterwards, so an interrupted wipe starts again at the next signer boot.
- **NFC driver:** packet lengths are bounded, and I found no memory error.
- **Downloads:** all third-party archives are pinned by hash.

## Tests run

| Test | Result |
|---|---|
| Project SeedKeeper host tests (2 programs) | Pass |
| `test_psbt`, `test_unified_sighash`, `test_seedkeeper`, `test_qrscan`, built by hand | Pass (54, 1, 3 and 8 tests) |
| Remaining unit tests and the 123 end-to-end tests | Not run: PlatformIO's servers weren't reachable |
| Fake-card, card-swap, cancel and partition-table tests written for this review | Reproduced G1 to G4 |

## Not reviewed

- upstream Goldfish's own code, beyond the transaction review rules and the wallet
- upstream's 9 newer commits, including v0.6.0
- `camd.c`, except how it handles picture memory
- the camera, IOMMU and display kernel patches
- behaviour on a real phone or a real card
- the fully resolved kernel configuration (option defaults were read from the source)

## Suggested order

1. **G2 and G1:** both are small changes in `seedkeeper_card.cpp`.
2. **G3:** move result handling to the UI thread and connect the NFC cancel.
3. **G4 and G9:** make the device check strict.
4. **G5, G7, G8:** make the wipe reliable.
5. **G6:** reduce the release kernel.
6. **G10:** add the regression tests alongside items 1 and 2.
