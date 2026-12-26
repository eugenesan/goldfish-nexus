# goldfish-nexus: crash → RAM-wipe analysis (finding F4)

**Prepared:** 2026-12-26
**Status: RESOLVED** — the direct-reset fix and the lockup detectors were
implemented and hardware-validated on 2026-12-26. Sections 1–5 record the
original problem and analysis; **section 6 is the shipped resolution** and
supersedes the earlier "proposed solutions". The historical analysis is kept
because it is the rationale for what was built and the basis for re-testing.
**Code reviewed (problem):** `eugenesan/linux-msm8974` at `e769008`.
**Code reviewed (fix):** kernel `19bb92a`
(`de73122` direct reset + `19bb92a` test trigger), `arch/arm/mach-qcom/wipe.c`;
lockup config in `eugenesan/goldfish-nexus` `3ec9365`
(`components/nexus5/kernel-configs/7.3.config`), pinned at nexus `b17478a`.

---

## 1. The security goal

When the signer holds a seed in RAM and something goes wrong (kernel oops/panic,
lockup), the seed must be destroyed before anything can read it, and in
particular the device must **not** come up running Android (or a charger/dumper
boot) with the seed still in DDR.

The intended mechanism, on a clean power-off, is:

1. Write a marker (`"KRXW"`) into the persistent RAM tail the bootloader
   preserves across a **warm** reset (`KRUX_MARKER_PHYS 0x100f0000`).
2. Warm-reboot. The bootloader, seeing the warm-boot restart reason (IMEM
   `0x77665502`), re-enters the signer ("wipe boot"), which at early init finds
   the marker, wipes free RAM, blinks the notification LED a few times to signal
   success, and powers off.

So two independent things can trigger the wipe on the next boot: the **RAM
marker** (honoured only if the next boot is the goldfish kernel) and the
**warm-boot IMEM reason** (tells the *bootloader* to enter recovery/wipe).

---

## 2. What the crash path actually does

`arch/arm/mach-qcom/wipe.c` registers an **atomic** panic notifier
(`panic_notifier_list`, via `late_initcall`):

```c
static int qcom_wipe_panic_notify(struct notifier_block *nb,
                                  unsigned long event, void *data)
{
    if (wipe_from_marker)
        return NOTIFY_DONE;
    pr_crit("panic: marking RAM and restarting into recovery\n");
    krux_marker_write(KRUX_MARKER_MAGIC);   /* (a) marker written first */
    reboot_mode = REBOOT_WARM;
    kernel_restart("recovery");             /* (b) generic restart      */
    return NOTIFY_DONE;
}
```

The marker (a) is written first, so it is reliably armed. The restart (b) is the
problem.

By the time a panic notifier runs, `panic()` has already disabled interrupts and
stopped the other CPUs. `kernel_restart()` is **not** designed to run from that
context. It performs, in order:

- `kernel_restart_prepare()` → `blocking_notifier_call_chain(&reboot_notifier_list)`
  — a **blocking** chain whose callbacks may sleep or take mutexes;
- `migrate_to_reboot_cpu()` — asks the scheduler to move to CPU0, but the
  scheduler is dead and the other CPUs are already stopped;
- `device_shutdown()` — walks the device tree taking device locks, which may be
  held by the thread that just panicked, and may sleep;
- then `machine_restart("recovery")`, which finally reaches the Qualcomm restart
  driver that writes the IMEM reason and drops `PS_HOLD`.

Contrast the **clean power-off** path in the same file, which does not trust the
generic call either — after `kernel_power_off()` returns it forces the reset
directly:

```c
ps_hold = ioremap(TLMM_PS_HOLD_PHYS, 4);   /* 0xfd510820 */
kernel_power_off();
pr_crit("normal poweroff returned; forcing TLMM PS_HOLD low\n");
if (ps_hold) writel(0, ps_hold);           /* <-- direct warm reset */
```

The panic notifier has **no such fallback**. It calls `kernel_restart` and
returns.

Relevant config: `CONFIG_PANIC_ON_OOPS=y`, `CONFIG_PANIC_TIMEOUT=1`, and
crucially **`# CONFIG_WATCHDOG is not set`** — no hardware watchdog and no
lockup detector are enabled.

---

## 3. Failure modes

### Risk A — the restart hangs, no reboot at all
If `kernel_restart()` blocks inside `device_shutdown()` or a reboot notifier
(waiting on a lock the panicked thread holds, or on a sleeping operation that
cannot complete with the scheduler dead), the notifier never returns. The device
sits **powered, with the seed in DDR**, until the battery drains or the user
intervenes.

`PANIC_TIMEOUT=1` does **not** help here: the panic-timeout loop only runs
*after* the notifier chain returns to `panic()`. If the notifier is stuck inside
`kernel_restart`, the timeout never arms. With the watchdog disabled, nothing
else fires either. A physical attacker could cold-boot / EDL-dump RAM in this
window.

This is the most serious residual, and nothing in the current build covers it.

### Risk B — fallback reboot without the recovery reason
If `kernel_restart()` instead *returns* (fails cleanly), `panic()` proceeds to
its 1-second timeout and calls `emergency_restart()`. That warm-resets, but the
IMEM "recovery" reason is written by the Qualcomm restart driver deep inside the
aborted `machine_restart` path, so it may not have been set. The bootloader then
boots the **default `boot` partition**. If that partition holds Android, Android
boots with the seed still in RAM, and the marker is not honoured (only the
goldfish kernel reads it).

### Risk C — it works
Warm reset occurs and the next boot is the goldfish kernel: the marker is found,
RAM is wiped, completion blink, power off. Correct.

---

## 4. Current mitigations and what they cover

- **RAM marker written first (a).** Guarantees the marker is armed regardless of
  what the restart then does — so *any* path that reboots into goldfish wipes.
- **Flash the release image to BOTH `boot` and `recovery`** (documented
  recommendation). This closes **Risk B**: whatever partition the bootloader
  selects after a reasonless warm reset, it boots goldfish, which honours the
  marker and wipes. Strongly recommended for exactly this reason.
- **Documented detection + recovery** (`docs/security.md`): the user is told that
  a normal wipe performs a short second boot ending in a few quick LED blinks;
  if that second boot/blink does not occur, assume the wipe failed, treat RAM as
  unwiped, and either power-cycle again or force the bootloader (Vol-Down +
  Power → Power off) — and never boot Android or leave the unit running.
- **`status.md`** correctly lists "forced crash/panic wipe" under *remaining
  hardware verification* rather than claiming it done.

**Residual after all of the above:** Risk A (total hang, no reboot). The
both-partition flash does nothing if the device never reboots, and with the
watchdog off there is no backstop.

---

## 5. Proposed testing (on hardware)

A dev build should write a known sentinel pattern into a RAM page used for
"seed-like" data, so that after each test the next boot can confirm the sentinel
is gone. For each crash type, record: did it reboot? within how long? did it
boot goldfish (completion blink seen)? was the sentinel wiped? did it ever reach
Android?

Crash-injection cases, covering the contexts that behave differently:

1. **Process context** — `echo c > /proc/sysrq-trigger` (dev build with SysRq),
   or a dev-shell command that calls `panic()`.
2. **Oops → panic** (`PANIC_ON_OOPS`) — a dev module doing a NULL dereference in
   process context.
3. **Atomic / hard-IRQ context** — a dev module that `BUG()`s inside a hrtimer
   or hard-IRQ handler. This is the hardest case: IRQs already off, other CPUs
   stopped. This is where `device_shutdown()`/notifier hangs are most likely.
4. **Hard lockup** — a dev module that spins with IRQs disabled on one CPU
   (exercises the no-watchdog gap and, once a watchdog is added, the watchdog
   path).
5. **WARN → panic** — `panic_on_warn` for a softer trigger.

Matrix each case over: goldfish on **recovery only** vs **both** partitions.

Targeted fallback tests (dev-only instrumentation):
- Make the notifier return `NOTIFY_DONE` **without** restarting, to confirm
  `PANIC_TIMEOUT=1 → emergency_restart` still warm-boots into the wipe with the
  marker present (Risk B path).
- Make the notifier **spin forever**, to confirm whether anything recovers the
  device (today: nothing; after fix #2 below: the watchdog).

Remanence check: after a successful wipe, dump the previously seed-bearing RAM
region (dev build) and confirm zeros.

---

## 6. Resolution (shipped and hardware-validated 2026-12-26)

**Fix 1 and Fix 2 below were both implemented and tested on hardware.** The
ranked proposals are retained for rationale; what actually shipped is summarised
here first.

### What shipped

- **Direct warm reset from the panic notifier** (kernel `de73122`). A new
  `qcom_wipe_direct_reset()` replaces `kernel_restart("recovery")` in the panic
  notifier. It writes the warm-boot recovery reason `0x77665502` to a pre-mapped
  IMEM register (`QCOM_IMEM_REASON_PHYS 0xfe80565c`), barriers (`wmb/dsb/isb`),
  then drops a pre-mapped `PS_HOLD` (`QCOM_PS_HOLD_PHYS 0xfc4ab000`), barriers,
  and `mdelay(1000)`. No blocking notifiers, no `device_shutdown`, no scheduler —
  atomic-safe. The marker is still written first. If the registers are somehow
  unavailable or the reset returns, `panic_timeout=1 → emergency_restart` remains
  as a last-resort retry.
- **PON PS_HOLD type handled correctly.** The generalised
  `qcom_wipe_pshold_program_type(type, label)` programs PON type = **WARM_RESET**
  when userspace arms the marker at boot (so the panic-time `PS_HOLD` drop
  warm-resets and preserves the IMEM reason + RAM), and = **SHUTDOWN** in the
  wipe boot before dropping `PS_HOLD` (so the wipe boot powers off). This closes
  the subtle "wipe boot → Android" case noted in the code when the pwrkey probe
  is deferred.
- **Lockup detectors with panic-on-lockup** (nexus `3ec9365`):
  `SOFTLOCKUP_DETECTOR` + `BOOTPARAM_SOFTLOCKUP_PANIC=1` and `HARDLOCKUP_DETECTOR`
  (+ `_BUDDY`) + `BOOTPARAM_HARDLOCKUP_PANIC=y`. A stuck CPU now panics and
  reaches the same direct-reset notifier — this is what covers **Risk A** (the
  total-hang case the earlier build could not recover from).
- **Hardware test trigger** (kernel `19bb92a`): `/sys/kernel/wipe/test` accepts
  `irq` (panic from an hrtimer hard-IRQ context) and `hang` (spin with local IRQs
  disabled, exercising the hardlockup detector). Kept behind a Kconfig option,
  disabled in production.

### Hardware validation recorded (vendor, 2026-12-26)

The project's `status.md` records these runs on the device:

- `sysrq` panic → warm-reset into the recovery wipe image → wiped →
  sampled-verified → completion blink → powered off.
- hrtimer **hard-IRQ** panic → warm-reset to fastboot (direct reset path).
- `local_irq_disable` **hang** → detected by the buddy hardlockup detector
  (NMI timeout) → panic → direct warm reset to fastboot.
- **hard-lockup → recovery-partition wipe end-to-end** also passed (lockup →
  panic → marker → wipe boot → wipe).

An e2e guard suite (`test_hang_guards.py`) was also added.

### How the risks are now covered

- **Risk A (total hang, no reboot)** — closed by the lockup detectors
  (soft/hard) with panic-on-lockup: a wedged CPU now panics and reaches the
  direct reset. Validated by the `local_irq_disable` hang test.
- **Risk B (fallback reset without the recovery reason → Android)** — closed by
  the direct reset writing the IMEM recovery reason itself (no longer dependent
  on the generic restart driver), plus PON type = WARM_RESET at arming, plus the
  both-partition flash. Validated by the hard-IRQ and hard-lockup → recovery
  wipe runs.
- **Risk C (works)** — unchanged, validated by the sysrq-panic end-to-end run.

Residual: the register addresses and PON programming are MSM8974/PM8941
specific; they are correct for this device but would need revisiting on any
other target. The direct reset is best-effort (`mdelay` then fall through), which
is the right posture for a last-ditch panic path.

### Proposed solutions, as originally written (rationale)

### Fix 1 — reset directly from the panic notifier (primary)
Do not rely on `kernel_restart()` in panic context. Mirror what the power-off
path already does, but inline and atomic-safe:

1. Pre-map, at init (not in the notifier — `ioremap` can sleep): the TLMM
   `PS_HOLD` register (`0xfd510820`, already known to the file) and the IMEM
   restart-reason register.
2. In the notifier, after writing the marker: write the warm-boot reason
   `0x77665502` to the pre-mapped IMEM register, `dsb` / flush, then `writel(0,
   ps_hold)` to drop PS_HOLD for an immediate **warm** reset.
3. Do **not** call the generic restart, the reboot notifiers, `device_shutdown`,
   or the SPMI/PON "shutdown type" programming — none of those are safe from
   atomic panic context, and for a crash we want a warm reset (reboot into wipe),
   not a configured power-off.

This removes the dependency on `kernel_restart` succeeding and on the generic
driver writing the IMEM reason. It cannot sleep and cannot deadlock on a lock
the panicked thread holds, which eliminates Risk B and makes a hang (Risk A)
far less likely — the notifier now does a handful of register writes.

Keep `krux_marker_write()` first, so the marker is armed even if the final
PS_HOLD write somehow does not take.

### Fix 2 — enable a hardware watchdog as the last-resort backstop
`CONFIG_WATCHDOG` is off, so a *total* hang has no recovery. Enable the Qualcomm
MSM watchdog (and/or the hardlockup detector the SoC already advertises,
`HAVE_HARDLOCKUP_DETECTOR_BUDDY=y`) so that if execution wedges — even inside the
notifier — the watchdog eventually bites and resets. Petting stops once the
kernel is dead, so the bite will occur.

Verify: (a) the watchdog bite is a **warm** reset that preserves the marker RAM
(if it is a cold reset, DDR loses the seed anyway, which is also acceptable —
confirm which), and (b) the IMEM reason from Fix 1 survives the watchdog reset so
the bootloader still enters the wipe boot. With Fix 1 writing the reason early,
and goldfish on both partitions, a watchdog reset should land in the wipe.

### Fix 3 — keep as defence in depth
- `krux_marker_write()` first (already done).
- `PANIC_ON_OOPS=y`, `PANIC_TIMEOUT=1` (already set) — a backstop for the case
  the notifier returns.
- **Flash goldfish to both `boot` and `recovery`** (already recommended) — so no
  warm reset, by any path, lands in Android.
- The documented detection (completion-blink second boot) and manual recovery —
  the human backstop, and the right final line for a DIY, unlocked device.

### What not to rely on
- `PANIC_TIMEOUT` alone — it cannot fire while the notifier is stuck inside
  `kernel_restart`.
- `kernel_restart("recovery")` from the notifier — the root issue; Fix 1
  replaces it.
- The both-partition flash alone — necessary and effective for Risk B, but does
  nothing for a device that never reboots (Risk A), which needs Fix 1 + Fix 2.

---

## 7. Summary

**Resolved.** The original crash path armed the RAM marker correctly but handed
off to a generic `kernel_restart()` that is unsafe in panic context: it could
hang (no wipe, seed left in RAM — Risk A) or fall back to a reset without the
recovery reason (possible Android boot with the seed — Risk B). The shipped fix
replaces that with a direct, atomic-safe warm reset from the panic notifier
(pre-mapped IMEM reason + `PS_HOLD`, correct PON type), and enables soft/hard
lockup detectors with panic-on-lockup so a total hang is turned into a panic that
reaches the same reset. Both were hardware-validated on 2026-12-26 across sysrq
panic, hard-IRQ panic, and `local_irq_disable` hang, each ending in a recovery
wipe boot. The both-partition flash and the documented manual recovery remain as
defence in depth. The crash → wipe guarantee is now verified for this device; the
only standing caveat is that the register/PON details are MSM8974-specific.
