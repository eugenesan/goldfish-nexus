# goldfish-nexus: follow-up security review

**Date:** 2026-12-25

| Repository | Previous review | This review |
|---|---|---|
| `eugenesan/goldfish-nexus` | `e40bedf` | `a809eef` |
| `eugenesan/goldfish` | `ac29842` | `6ab7dd7` |
| `eugenesan/linux-msm8974`, `qcom-msm8974-7.3.y-wipe` | `b1e397c` | `e769008` |

I also downloaded and unpacked the published release `v0.6.0-rc0` (built from `2bf9a34`).

- **Reproduced:** shown by running the project's code on a PC.
- **Confirmed in the release:** read from the published image itself.
- **By reading:** concluded from source only.

Nothing was run on a phone, and I had no ARM compiler, so no image was built.

## Summary

Most of the first review is properly fixed. My earlier attacks (replayed card, swapped card, cancelled save, cancelled load, corrupted partition table) all fail now.

**Don't use `v0.6.0-rc0` with real cards or funds.** Three serious problems remain, and all three are in that release:

1. A card the user rejects still gets the PIN on the next attempt.
2. The release kernel lacks the sockets the camera needs, so scanning should not work at all.
3. The recovery check can still be fooled, using a partition name the bootloader reads differently.

Patches for all three are attached. The fourth item to settle is the crash path, which needs a test on the phone.

## New and remaining findings

### F1. A rejected card still receives the PIN (High, reproduced)

The "Check card" screen is the user's only defence against a fake card, because cards aren't pinned. `card_identify()` in `seedkeeper_card.cpp` records the card as expected as soon as it has been *read*, before the user decides.

1. Tap a fake card and enter the PIN. The check screen appears and no PIN has been sent.
2. The words don't match, so press **Cancel**.
3. Try again with the same card. The check screen is skipped and the PIN is sent to the fake card.

SeedKeeper → **Identify** has the same effect: looking at a card counts as accepting it.

There is a usability side too. Once any card is recorded, a different genuine card is refused with "Different card" until the user runs Identify again.

**Fix (patch 0001):** only **Send PIN** accepts a card. **Cancel** forgets it. A different card is refused once at PIN entry and then shown for checking. The patch adds three e2e tests, which fail on the current code. It also changes one existing test, because Identify no longer counts as acceptance.

### F2. The release camera can't work (High, confirmed in the release; not tried on a phone)

The app and the camera process talk over two `AF_UNIX` sockets (`platform_goldfish.cpp:169`, `camd.c:4353` and `4703`). The configuration embedded in the published kernel says `# CONFIG_UNIX is not set`. Every connection attempt should therefore fail with "No camera: check it", which rules out scanning transactions.

It was missed because the dev kernel has `CONFIG_UNIX=y`, and `status.md` says the release image has not been flashed yet.

**Fix (patch 0003):** enable `CONFIG_UNIX` in release, and make the kernel build fail if it is missing. These sockets are local only, so this adds no network access. The patch also corrects the README and `security.md`. I couldn't build this one, so please run the camera on a release image.

### F3. The recovery check can still show the wrong image (High, reproduced)

Qualcomm's bootloader code keeps only the low byte of each character in a partition name and boots the first match. The new check compares full characters. An attacker who can write the partition table can add an earlier entry whose first letter is `U+0172`: the bootloader reads "recovery", while the check sees another name.

In my test, `ok=1` and the genuine recovery hash were shown, while the bootloader's rule selected the malicious image.

- `Recovery (logical)` still matches the manifest, so baseline step (e) passes.
- `Device fingerprint` does change, but that only helps if the baseline was recorded before the tampering.

**Limit:** this relies on the public LK source. LG's own bootloader is closed, but it is LK-based.

**Confirmed against your `hammerhead-hhz20h` bootloader.** I unpacked the `BOOTLDR!` package, took out the signed `aboot` (LK, loads at `0xf900000`), and disassembled it. It is stock Qualcomm `partition_parser.c` (the source path and the GPT error strings are present verbatim). The partition-name decode is there twice, byte-for-byte the low-byte-only form the PoC assumes:

```
mov   r3, #0                  ; n = 0
ldrb  r2, [base, r3, lsl #1]  ; r2 = UTF16_name[n*2]  -> keeps the low byte only
strb  r2, [dst, r3]           ; name[n] = r2
add   r3, r3, #1
cmp   r3, #0x24               ; 36 = MAX_GPT_NAME_SIZE/2
bne   loop
```

The high byte of each UTF-16 unit is read past and discarded, so a name differing only in high bytes is "recovery" to this bootloader. Name comparison then goes through `strncmp` (confirmed by disassembly), i.e. a length-bounded prefix match, as in stock LK. So F3 is real on the actual device, not just inferred.

I did not fully trace `partition_get_index`'s first-match loop in the binary (the lookup site is in a Thumb region that was awkward to pin down); the decode and the `strncmp` comparator are what the attack and the fix depend on, and both are confirmed.

**`boot` discovery uses the same path.** There is one generic entry-parse routine and one `strncmp`-based name match; `recovery` and `boot` are both resolved through it. Patch 0002 validates the whole table in `gpt_load_info()` before any name is resolved, so it protects `boot` discovery exactly as it protects `recovery` — no separate change is needed. Because you flash both `boot` and `recovery`, note the limit again: the patch makes tampering *evident* (the measurement refuses and the fingerprint won't validate); it does not stop the unlocked bootloader from booting a rogue image.

**Fix (patch 0002):** reject names with a high byte, and compare duplicates up to the terminator as LK does. It adds two host tests that fail on the current code.

### F4. The crash restart may hang or lose the wipe (Medium, by reading)

On a kernel crash, `wipe.c:138` calls `kernel_restart("recovery")` from inside the panic handler. By then interrupts are off and the other CPUs are stopped. A normal restart waits for device probing, takes device locks, and sleeps (`usleep_range` in `pm8941-pwrkey.c`).

- If it hangs, `PANIC_TIMEOUT=1` doesn't help, because that timer only starts after the handler returns.
- If the fallback restart does run, it doesn't ask for recovery, so with a stock `boot` partition the phone could start Android with the seed still in RAM.

It may work in practice. Please force a crash on a release-configured kernel and confirm that the wipe runs. A safer design would write the reset reason and trigger the warm reset directly, using registers mapped at boot. Your documented manual recovery is a sensible backstop.

### F5. The release process is weaker than the docs say (Medium, by reading)

The published files do match `SHA256SUMS`, and I recomputed the manifest's logical hash with your fingerprint script. I couldn't check the GitHub attestations from here. In `ci.yml`:

- **The kernel isn't pinned.** CI clones whatever is at the tip of the branch. The manifest records the commit afterwards, but nothing in the tagged source says which commit was meant. Store the expected commit in the repo and check it.
- **The two builds aren't independent.** Both use the same `ccache`, machine and path, so the second can reuse compiled files from the first. The cache is also restored from earlier runs. Set `CCACHE_DISABLE=1` for release builds, and ideally compare two separate jobs.
- **Actions are pinned by tag** (`@v4`) in a job that can publish releases and sign attestations. Pin them by commit hash.
- **The toolchain isn't fixed.** The release used Ubuntu 24.04 with GCC 13.3; the workflow now uses 26.04. A user needs the same compiler to reproduce a build, so document a container pinned by digest.
- **Version tags:** the build only recognises tags starting with `v`, while the docs also allow numeric ones. Rebuilding without tags changes the version string, and so the hash.

### F6. The secure-use guide still over-promises in places (Medium)

- **Step (g), and the README**, call comparing the displayed fingerprint "sufficient" in normal use. Replaced firmware can display any fingerprint, as step (d) and §3.1 already say. Suggested wording: *"A changed fingerprint means stop. A matching one is not proof; to verify the phone, RAM-boot the verified image from a trusted computer."*
- **Step (d)** offers a "manifest-matched dev image", but CI doesn't publish one. Recommend only the release image.
- **`security.md:56`** says the build isn't reproducible; §3.8 and the end of the document say it is.
- **`security.md:372` and `:397`** say About shows only Device and Recovery. It also shows Boot.
- **Several section references** are off, for example §4 and §5 around lines 41, 56 and 171.
- **README install commands** use `goldfish-nexus-release.img`, while the published file is `goldfish-nexus-bare-release.img`. A new release fixes this.
- **`status.md`** says G1–G16 are closed. G1 and G4 should be reopened until F1 and F3 are merged.

### F7. Smaller items (Low, by reading)

- **Leftover card secret.** If the link drops or the user cancels while a new seed is being created, a `goldfish-temp` secret can stay on the card. Tell the user, so they can delete it.
- **Very early Cancel.** The card worker clears the cancel flag when it starts, so a Cancel in that instant can be lost at the NFC level. Results are still discarded. Clear the flag only before starting the worker.

## Status of the first review

| Finding | Status | How checked |
|---|---|---|
| G1 Card replay | Replay fixed; see F1 | e2e replay test, my UI test |
| G2 Swapped card on reconnect | Fixed | e2e swap tests |
| G3 Cancel doesn't cancel | Fixed | My UI attacks, e2e tests |
| G4 Partition table trust | Earlier attack fixed; see F3 | Disk-image attacks |
| G5 Wipe silently missing | Fixed: build check and red warning | By reading |
| G6 Kernel attack surface | Much smaller; cut too far for the camera (F2) | Published kernel config |
| G7 Crash leaves seed in RAM | Changed; needs a phone test (F4) | By reading |
| G8 Power off waits | Fixed | By reading |
| G9 Failed measurement looks normal | Fixed | By reading, host tests |
| G10 Phone-only code untested | Largely fixed: threaded simulator | Ran the tests |
| G11 Leftover secrets in RAM | Fixed | By reading |
| G12 Unified sighash 0x21 | Accepted by you, with clear warnings | By reading |
| G13–G16 Card bugs, provenance, SHA-256, edge cases | Fixed; provenance notes in F5 | By reading; SHA-256 host test for G15 |

## Tests run

| Test | Result |
|---|---|
| Unit tests | 183 of 183 passed |
| End-to-end tests, current code | 133 of 133 passed |
| End-to-end tests with patch 0001 | 136 of 136 passed |
| Partition and SHA-256 host tests | Passed, with and without patch 0002 |
| New tests against current code | Fail, as intended (3 e2e, 2 host) |

PlatformIO's package server was blocked here, so I compiled the test programs and simulator by hand from your sources. Compiler flags may differ slightly from yours.

**Not covered:** anything on a phone, a real SeedKeeper card, ARM builds, attestation checks, the screenshot comparison, camera drivers, and fuzzing of upstream or third-party parsers.

## Suggested order

1. Merge the three patches.
2. Pin the kernel commit and turn off `ccache` for releases.
3. Correct the wording in F6.
4. Flash a release build and test the camera, the wipe on power-off, and a forced crash.
5. Publish a new release and mark `v0.6.0-rc0` as not for use.
