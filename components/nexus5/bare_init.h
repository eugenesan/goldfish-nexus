#pragma once

/* Bare-init support: the goldfish binary itself is PID 1 on a bare
 * kernel (no TWRP, no userspace).  Enabled with -DGOLDFISH_BARE_INIT=ON;
 * inert otherwise.
 *
 * bare_init_setup() runs at the very start of main() when getpid()==1:
 * it mounts proc/sysfs/devtmpfs (mount(2) syscalls from the goldfish
 * binary itself -- no userspace tools exist), prepares the
 * /dev/graphics/fb0 path the BSP expects, installs auto-reaping, and
 * forks the serial shell children *before* any threads exist (forking
 * later, from the multi-threaded app, would be unsafe).  The parent
 * then continues into the normal app.  Nothing mounts device storage:
 * goldfish keeps no persistent state (no /data mount/wipe/format/fsck).
 *
 * Per-transport shell children (bare_shell_one) are small native
 * command loops spawned/respawned by the PID 1 supervisor on
 * /dev/ttyMSM0 (uart) and /dev/ttyGS0 (acm).  Their `sh` command
 * fork+execs the static busybox ash from the initramfs on the same
 * line; the native loop remains as the supervised front door (see
 * shell_busybox in bare_init.c).  Two further dedicated ACM
 * endpoints keep bulk traffic off the shell tty: ttyGS1 (transfer:
 * fb grabs/files) and ttyGS2 (kmsg log mirror).
 */

#ifdef GOLDFISH_BARE_INIT

#ifdef __cplusplus
extern "C" {
#endif

/* PID 1 setup.  Returns 0 on (best-effort) success; failures are logged
 * to kmsg/serial and setup continues -- a missing mount must not stop
 * the boot from reaching the shell, which is the recovery path. */
int bare_init_setup(void);

/* Fork the goldfish app as a child of the PID 1 supervisor (called once
 * from main() right after bare_init_setup(), while still
 * single-threaded and before any secret is loaded).  The parent stays
 * PID 1 with only setup memory (no secrets), waits for the app,
 * kills/reaps remaining children, waits a short grace period for
 * deferred frees, then calls poweroff -> the kernel's wipe-reboot
 * path.  When the app child exits, its whole address space is released
 * through exit_mm() and INIT_ON_FREE zeroes its pages before the warm
 * reset, so no secret reaches flash through freed RAM.
 *
 * Child (app): returns 0 and continues normal startup.
 * Parent: never returns.
 * Fork failure: logs and returns -1; caller continues as before with
 * the app as PID 1 (bsp_pmic_power_off falls back to the direct
 * reboot). */
int bare_supervisor_start(void);

/* If running as the forked app child, exit(0) so the PID 1 supervisor
 * performs the poweroff/wipe reboot after the app's pages are freed.
 * Returns without exiting when no supervisor is active (fork failed
 * fallback, or non-bare builds); callers then use the direct reboot
 * path. */
void bare_supervisor_poweroff_if_child(void);

/* One-transport native shell loop ("uart" or "acm"); never returns. */
int bare_shell_one(const char *which);

/* ACM transfer endpoint servant (/dev/ttyGS1): line protocol
 * PING/FBINFO/FB/GET/PUT/PUTGZ with gzip streams (see bare_init.c).
 * Runs in its own forked child; never returns. */
int bare_xfer_main(void);

/* ACM log servant (/dev/ttyGS2): mirrors /dev/kmsg to the tty.
 * Runs in its own forked child; never returns. */
int bare_acmlog_main(void);

/* Firmware servant: answers the kernel's sysfs firmware requests
 * (/sys/class/firmware/<name>/{loading,data}) from /lib/firmware, the
 * job ueventd does under TWRP/Android.  Without it, request_firmware()
 * waits out the full 60 s uevent timeout in a bare boot -- long enough
 * to blow camd's stream-on ACK deadline and kill the camera child.
 * Runs in its own forked child; never returns. */
int bare_fw_main(void);

#ifdef __cplusplus
}
#endif

#endif /* GOLDFISH_BARE_INIT */
