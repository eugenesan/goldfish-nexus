/*
 * Bare-init support: the goldfish binary itself is PID 1, no userspace.
 *
 * Everything here is plain syscalls from the goldfish binary itself (it
 * is root, PID 1): mount(2) for proc/sysfs/devtmpfs, mkdir/symlink for
 * the paths the BSP expects, fork(2) for the serial shell children.
 * There is no /bin/mount, no udev, no init scripts -- the kernel
 * cmdline already routes console to ttyMSM0, and this code logs every
 * step to kmsg so a hang is visible on serial and identifies its exact
 * stage.  Nothing is mounted on device storage: goldfish keeps no
 * persistent state, so there is no /data backing partition handling
 * (no mount, wipe, format or fsck) in the bare image.
 *
 * The serial front door is the small native command loop below
 * (bare-sh); its `sh` command fork+execs the static busybox ash from
 * the initramfs on the same line (see shell_busybox).  The native loop
 * stays because it owns transport setup/respawn and the commands that
 * need in-process state (verify, ymodem, reboot reasons, relaunch).
 *
 * Compiled only with GOLDFISH_BARE_INIT=ON.  The shipped TWRP-context
 * build never calls any of this (getpid() != 1 there, and the macro is
 * off).
 */
#ifdef GOLDFISH_BARE_INIT
#define _DEFAULT_SOURCE 1

#include "bare_init.h"
#include "device_verify.h"

#include <dirent.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <linux/reboot.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/fb.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* Set in the forked goldfish child when the PID 1 supervisor is active. */
static int supervisor_child;

/* Defined below (outside the GOLDFISH_BARE_SHELL block); used by setup. */
static pid_t bare_shell_spawn_one(int idx);

/* Per-transport shell children spawned by PID 1 (uart, acm). */
static pid_t supervisor_shell_pids[2] = {-1, -1};
static const char *supervisor_shell_kinds[2] = {"uart", "acm"};

static void bare_log(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);

  int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
  if (fd >= 0) {
    dprintf(fd, "goldfish-nexus bare: %s\n", buf);
    close(fd);
  } else {
    dprintf(STDERR_FILENO, "goldfish-nexus bare: %s\n", buf);
  }
}

static void bare_mount(const char *src, const char *target, const char *type) {
  if (mount(src, target, type, 0, NULL) == 0) {
    bare_log("mounted %s on %s", type, target);
  } else if (errno == EBUSY) {
    bare_log("%s already mounted on %s", type, target);
  } else {
    bare_log("MOUNT FAILED %s on %s: %s", type, target, strerror(errno));
  }
}

/* Zero the whole framebuffer (all pages).  The bootloader's continuous
 * splash keeps the previous run's last frame on the panel until the
 * first LVGL commit, so without this the stale frame — potentially
 * sensitive — is displayed on every bare boot and across reboots. */
static void bare_fb_clear(void) {
  int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
  if (fd < 0)
    return;
  struct fb_fix_screeninfo fix;
  if (ioctl(fd, FBIOGET_FSCREENINFO, &fix) == 0 && fix.smem_len > 0) {
    void *p = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p != MAP_FAILED) {
      memset(p, 0, fix.smem_len);
      msync(p, fix.smem_len, MS_SYNC);
      munmap(p, fix.smem_len);
      bare_log("framebuffer cleared (%u bytes)", (unsigned)fix.smem_len);
    }
  }
  close(fd);
}

static char g_cmdline[512];
static void bare_read_cmdline(void);
static int bare_cmdline_int(const char *key, int def);

/* Dev-shell-only BCB helpers (release builds ignore the BCB completely:
 * no flash writes).  The bootloader still consumes BCB commands left by
 * Android/TWRP/fastboot, so a stale "boot-recovery" can re-enter recovery
 * until the first BCB page is cleared once externally; provisioning note
 * in docs/security.md.  The dev shell keeps explicit reboot commands. */
#ifdef GOLDFISH_BARE_SHELL
static uint32_t bare_crc32(const uint8_t *p, size_t len) {
  uint32_t crc = 0xffffffffu;
  while (len--) {
    crc ^= *p++;
    for (int i = 0; i < 8; i++)
      crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1));
  }
  return ~crc;
}

/* Resolve the misc partition (BCB page) by GPT name, validating both
 * the primary header and entry-array CRC32; fall back to p15 only if the
 * table cannot be read.  Hardcoded partition numbers are avoided for
 * flash writes. */
static const char *bare_misc_dev(void) {
  static char path[32] = "/dev/mmcblk0p15";
  uint8_t hdr[512];
  int fd = open("/dev/mmcblk0", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return path;
  if (lseek(fd, 512, SEEK_SET) != 512 || read(fd, hdr, sizeof(hdr)) != 512 ||
      memcmp(hdr, "EFI PART", 8) != 0) {
    close(fd);
    return path;
  }
  uint32_t hsz, hcrc, num, esz;
  uint64_t elba;
  memcpy(&hsz, hdr + 12, 4);
  memcpy(&hcrc, hdr + 16, 4);
  memcpy(&elba, hdr + 72, 8);
  memcpy(&num, hdr + 80, 4);
  memcpy(&esz, hdr + 84, 4);
  if (hsz < 92 || hsz > 512 || elba < 2 || !num || num > 1024 ||
      esz < 128 || esz > 256) {
    close(fd);
    return path;
  }
  uint8_t tmp[512];
  memcpy(tmp, hdr, hsz);
  memset(tmp + 16, 0, 4);
  if (bare_crc32(tmp, hsz) != hcrc) {
    close(fd);
    return path;
  }
  for (uint32_t i = 0; i < num; i++) {
    uint8_t ent[256];
    if (lseek(fd, (off_t)(elba * 512 + (uint64_t)i * esz), SEEK_SET) < 0 ||
        read(fd, ent, esz) != (ssize_t)esz)
      break;
    int zero = 1;
    for (int b = 0; b < 16; b++)
      if (ent[b]) { zero = 0; break; }
    if (zero)
      continue;
    char name[37];
    size_t ni = 0;
    for (int u = 0; u < 36; u++) {
      uint16_t c = ent[56 + 2 * u] | (ent[56 + 2 * u + 1] << 8);
      if (!c)
        break;
      name[ni++] = c < 128 ? (char)c : '?';
    }
    name[ni] = '\0';
    if (strcmp(name, "misc") == 0) {
      /* Read the entry-array CRC over the whole table before trusting it. */
      uint64_t total = (uint64_t)num * esz;
      if (total <= 32 * 1024) {
        static uint8_t table[32 * 1024];
        if (lseek(fd, (off_t)(elba * 512), SEEK_SET) < 0 ||
            read(fd, table, (size_t)total) != (ssize_t)total) {
          close(fd);
          return path;
        }
        uint32_t ecrc;
        memcpy(&ecrc, hdr + 88, 4);
        if (bare_crc32(table, (size_t)total) != ecrc) {
          close(fd);
          return path;
        }
      }
      snprintf(path, sizeof(path), "/dev/mmcblk0p%u", (unsigned)(i + 1));
      close(fd);
      return path;
    }
  }
  close(fd);
  return path;
}

static void bare_bcb_set_command(const char *cmd) {
  int fd = open(bare_misc_dev(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    bare_log("bcb: cannot open misc partition: %s (continuing)", strerror(errno));
    return;
  }
  char page[2048] = {0};
  size_t len = strlen(cmd);
  if (len > 31)
    len = 31;
  memcpy(page, cmd, len);
  ssize_t w = pwrite(fd, page, sizeof(page), 0);
  if (w == (ssize_t)sizeof(page)) {
    fsync(fd);
    bare_log("bcb command '%s' written to misc partition", cmd);
  } else {
    bare_log("bcb command write: %s", strerror(errno));
  }
  close(fd);
}

static void bare_clear_bcb(void) {
  int fd = open(bare_misc_dev(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    bare_log("bcb: cannot open misc partition: %s (continuing)", strerror(errno));
    return;
  }
  char zeros[2048] = {0};
  ssize_t w = pwrite(fd, zeros, sizeof(zeros), 0);
  if (w == (ssize_t)sizeof(zeros)) {
    fsync(fd);
    bare_log("bcb cleared on misc partition");
  } else {
    bare_log("bcb clear write: %s", strerror(errno));
  }
  close(fd);
}

#endif /* GOLDFISH_BARE_SHELL */

static int bare_restart(const char *reason) {
  /* The reboot-mode syscon driver writes the IMEM restart reason from
   * the RESTART2 string, but the default REBOOT_COLD makes the PMIC
   * hard-reset and drops that reason (LK then boots the normal
   * partition regardless of "bootloader").  Warm preserves it.
   * Best-effort: pure proc/sys may not be up on the earliest paths. */
  {
    int rfd = open("/sys/kernel/reboot/mode", O_WRONLY | O_CLOEXEC);
    if (rfd >= 0) {
      ssize_t noz = write(rfd, "warm", 4);
      (void)noz;
      close(rfd);
    }
  }
  /* LINUX_REBOOT_CMD_RESTART2 carries the reason string the MSM restart
   * driver understands ("bootloader", "recovery", ...).  NULL = plain
   * restart, which boots the boot partition (Android when the bare
   * image lives in recovery). */
  /* RESTART2 copies the reason string from userspace — passing NULL
   * there is EFAULT (learned the hard way via the gate timeout path).
   * Plain restart (Android/boot partition) uses CMD_RESTART. */
  if (reason)
    return (int)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                        LINUX_REBOOT_CMD_RESTART2, reason);
  return (int)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                      LINUX_REBOOT_CMD_RESTART, NULL);
}

#ifdef GOLDFISH_BARE_SHELL
/* The whole serial shell (native CLI + busybox sub-shell).  Excluded
 * from release bare builds (GOLDFISH_BARE_SHELL=OFF): no shell process is
 * forked and no input is accepted on the serial line. */
static void shell_write_all(int fd, const char *s) {
  size_t len = strlen(s);
  while (len > 0) {
    ssize_t n = write(fd, s, len);
    if (n <= 0) {
      if (errno == EINTR)
        continue;
      return;
    }
    s += n;
    len -= (size_t)n;
  }
}

static void shell_print(int fd, const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  shell_write_all(fd, buf);
}

/* --- YMODEM-1K bulk transfer (dev shell only) ---------------------------
 * `rx <path>` receives a file from the host; `sx <path>` sends one.
 * 1 KiB blocks, CRC-16/CCITT, ACK/NAK per block.  The transfer runs on
 * the transport the command arrived on; the other transport pauses
 * (foreground transfer).  No shell output is printed during the
 * protocol exchange (it would corrupt the stream); a one-line summary
 * is printed afterwards.  See docs/archive/dev-parity.md. */
#define YM_SOH 0x01
#define YM_STX 0x02
#define YM_EOT 0x04
#define YM_ACK 0x06
#define YM_NAK 0x15
#define YM_CAN 0x18
#define YM_CRC 'C'

static unsigned int ym_crc16(const unsigned char *p, size_t n) {
  unsigned int crc = 0;
  while (n--) {
    crc ^= (unsigned int)*p++ << 8;
    for (int i = 0; i < 8; i++)
      crc = (crc & 0x8000) ? ((crc << 1) ^ 0x1021) : (crc << 1);
  }
  return crc & 0xffff;
}

static int ym_write_all(int fd, const unsigned char *p, size_t n) {
  while (n > 0) {
    struct pollfd pfd = {.fd = fd, .events = POLLOUT};
    if (poll(&pfd, 1, 10000) <= 0)
      return -1;
    ssize_t w = write(fd, p, n);
    if (w < 0) {
      if (errno == EINTR || errno == EAGAIN)
        continue;
      return -1;
    }
    p += (size_t)w;
    n -= (size_t)w;
  }
  return 0;
}

static int ym_read_exact(int fd, unsigned char *p, size_t n) {
  size_t got = 0;
  int stalls = 0;
  while (got < n) {
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    int pr = poll(&pfd, 1, 10000);
    if (pr == 0) {
      if (++stalls > 3)
        return -1;
      continue;
    }
    if (pr < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    ssize_t r = read(fd, p + got, n - got);
    if (r < 0) {
      if (errno == EINTR || errno == EAGAIN)
        continue;
      return -1;
    }
    if (r == 0)
      return -1;
    got += (size_t)r;
  }
  return 0;
}

static int ym_read_byte(int fd, unsigned char *c) {
  return ym_read_exact(fd, c, 1);
}

/* Put the transport into raw binary mode for a transfer; restore after. */
static int ym_set_raw(int fd, struct termios *saved) {
  if (tcgetattr(fd, saved) != 0)
    return -1;
  struct termios tio = *saved;
  cfmakeraw(&tio);
  tio.c_cflag |= (CLOCAL | CREAD | CS8);
  tio.c_cflag &= ~(PARENB | CSTOPB);
  tio.c_cc[VMIN] = 1;
  tio.c_cc[VTIME] = 0;
  return tcsetattr(fd, TCSANOW, &tio);
}

static int ym_receive(int fd, const char *path) {
  unsigned char blk[1024 + 5];
  char name[128];
  char dst[256];
  long long fsize = -1;
  int out = -1;
  struct termios saved;
  int raw = ym_set_raw(fd, &saved) == 0;
  int rc = -1;

  /* Request CRC mode until the header block arrives.  Re-send 'C'
   * every second while waiting so a slow host start still syncs. */
  for (int tries = 0; tries < 10 && fsize < 0; tries++) {
    unsigned char c = YM_CRC;
    int readable = 0;
    for (int i = 0; i < 10 && !readable; i++) {
      if (ym_write_all(fd, &c, 1) < 0)
        goto done;
      struct pollfd pfd = {.fd = fd, .events = POLLIN};
      int pr = poll(&pfd, 1, 1000);
      if (pr > 0)
        readable = 1;
      else if (pr < 0 && errno != EINTR)
        goto done;
    }
    if (!readable)
      continue;
    if (ym_read_exact(fd, blk, 3) < 0)
      continue;
    if (blk[0] != YM_SOH || blk[1] != 0 || blk[2] != 0xff) {
      unsigned char junk;
      (void)junk;
      continue;
    }
    if (ym_read_exact(fd, blk + 3, 128 + 2) < 0)
      goto done;
    unsigned int crc = ym_crc16(blk + 3, 128);
    if ((blk[131] << 8 | blk[132]) != (int)crc) {
      c = YM_NAK;
      (void)ym_write_all(fd, &c, 1);
      continue;
    }
    memcpy(name, blk + 3, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    if (name[0] == '\0')
      goto done; /* empty header: sender aborting */
    const char *sz = strchr(name, '\0') + 1;
    fsize = atoll(sz);
    c = YM_ACK;
    (void)ym_write_all(fd, &c, 1);
    c = YM_CRC;
    (void)ym_write_all(fd, &c, 1);
  }
  if (fsize < 0)
    goto done;

  if (path && path[strlen(path) - 1] == '/')
    snprintf(dst, sizeof(dst), "%s%s", path, name);
  else if (path && path[0])
    snprintf(dst, sizeof(dst), "%s", path);
  else
    snprintf(dst, sizeof(dst), "/tmp/goldfish/%s", name);
  out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (out < 0)
    goto done;

  {
    unsigned char expect = 1;
    long long remaining = fsize;
    int eot_seen = 0;
    int retries = 0;
    for (;;) {
      unsigned char t;
      if (ym_read_byte(fd, &t) < 0) {
        if (++retries > 10)
          goto done;
        unsigned char c = YM_NAK;
        (void)ym_write_all(fd, &c, 1);
        continue;
      }
      if (t == YM_EOT) {
        unsigned char c = eot_seen ? YM_ACK : YM_NAK;
        (void)ym_write_all(fd, &c, 1);
        if (eot_seen)
          break;
        eot_seen = 1;
        continue;
      }
      if (t == YM_CAN)
        goto done;
      int dlen = (t == YM_SOH) ? 128 : (t == YM_STX) ? 1024 : -1;
      if (dlen < 0) {
        unsigned char c = YM_NAK;
        (void)ym_write_all(fd, &c, 1);
        continue;
      }
      if (ym_read_exact(fd, blk + 1, (size_t)dlen + 4) < 0)
        goto done;
      unsigned int crc = ym_crc16(blk + 3, (size_t)dlen);
      if (blk[1] != expect || blk[2] != (unsigned char)~expect ||
          (blk[3 + dlen] << 8 | blk[4 + dlen]) != (int)crc) {
        if (blk[1] == (unsigned char)(expect - 1) && blk[2] == (unsigned char)~(expect - 1)) {
          unsigned char c = YM_ACK; /* duplicate: re-ACK, don't rewrite */
          (void)ym_write_all(fd, &c, 1);
        } else {
          unsigned char c = YM_NAK;
          (void)ym_write_all(fd, &c, 1);
        }
        continue;
      }
      size_t wlen = remaining > 0 && remaining < dlen ? (size_t)remaining : (size_t)dlen;
      size_t off = 0;
      while (off < wlen) {
        ssize_t w = write(out, blk + 3 + off, wlen - off);
        if (w <= 0)
          goto done;
        off += (size_t)w;
      }
      if (remaining > 0)
        remaining -= (long long)wlen;
      expect++;
      retries = 0;
      unsigned char c = YM_ACK;
      (void)ym_write_all(fd, &c, 1);
    }
  }
  if (fsync(out) < 0)
    goto done;
  rc = 0;

done:
  if (out >= 0)
    close(out);
  if (raw)
    tcsetattr(fd, TCSANOW, &saved);
  if (rc == 0)
    shell_print(fd, "\r\nymodem-rx: %lld bytes -> %s\r\n", fsize, dst);
  else {
    unsigned char c = YM_CAN;
    (void)ym_write_all(fd, &c, 1);
    (void)ym_write_all(fd, &c, 1);
    shell_print(fd, "\r\nymodem-rx: FAILED -> %s\r\n", dst[0] ? dst : path ? path : "?");
  }
  return rc;
}

static int ym_send(int fd, const char *path) {
  unsigned char blk[1024 + 5];
  struct stat st;
  struct termios saved;
  int in = -1;
  int raw = 0;
  int rc = -1;
  long long fsize = 0;

  if (!path || !path[0])
    return -1;
  in = open(path, O_RDONLY | O_CLOEXEC);
  if (in < 0)
    return -1;
  if (fstat(in, &st) < 0) {
    close(in);
    return -1;
  }
  fsize = (long long)st.st_size;
  raw = ym_set_raw(fd, &saved) == 0;

  /* Wait for the receiver's CRC request. */
  for (int tries = 0; tries < 20; tries++) {
    unsigned char c;
    int pr;
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    pr = poll(&pfd, 1, 10000);
    if (pr <= 0)
      continue;
    if (ym_read_byte(fd, &c) < 0)
      continue;
    if (c == YM_CRC || c == YM_NAK)
      break;
    if (tries == 19)
      goto done;
  }

  /* Header block 0: filename NUL size NUL, NUL padding. */
  memset(blk, 0, sizeof(blk));
  blk[0] = YM_SOH; blk[1] = 0; blk[2] = 0xff;
  const char *base = strrchr(path, '/');
  base = base ? base + 1 : path;
  snprintf((char *)blk + 3, 128, "%s", base);
  snprintf((char *)blk + 3 + strlen(base) + 1, 64, "%lld", fsize);
  {
    unsigned int crc = ym_crc16(blk + 3, 128);
    blk[131] = (unsigned char)(crc >> 8);
    blk[132] = (unsigned char)crc;
  }
  for (int tries = 0;; tries++) {
    unsigned char ack;
    if (ym_write_all(fd, blk, 133) < 0 || tries > 10)
      goto done;
    if (ym_read_byte(fd, &ack) < 0)
      continue;
    if (ack == YM_ACK)
      break;
    if (ack != YM_NAK)
      goto done;
  }
  /* Receiver then sends 'C' for data blocks (or ACK is enough for some
   * senders); accept either a 'C' byte or proceed on a short wait. */
  {
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    if (poll(&pfd, 1, 3000) > 0) {
      unsigned char c;
      if (ym_read_byte(fd, &c) < 0)
        goto done;
      (void)c;
    }
  }

  unsigned char expect = 1;
  long long remaining = fsize;
  while (remaining > 0) {
    int chunk = remaining > 1024 ? 1024 : (int)remaining;
    /* Final partial block: SOH/128 when it fits, else a full STX/1024
     * padded block; CRC always covers the full block length. */
    int dlen = chunk <= 128 ? 128 : 1024;
    memset(blk, 0x1a, sizeof(blk));
    blk[0] = dlen == 128 ? YM_SOH : YM_STX;
    blk[1] = expect;
    blk[2] = (unsigned char)~expect;
    ssize_t got = 0;
    while (got < chunk) {
      ssize_t r = read(in, blk + 3 + got, (size_t)(chunk - got));
      if (r <= 0)
        goto done;
      got += r;
    }
    unsigned int crc = ym_crc16(blk + 3, (size_t)dlen);
    blk[3 + dlen] = (unsigned char)(crc >> 8);
    blk[4 + dlen] = (unsigned char)crc;
    int ok = 0;
    for (int tries = 0; tries <= 10 && !ok; tries++) {
      unsigned char ack;
      if (ym_write_all(fd, blk, (size_t)dlen + 5) < 0)
        goto done;
      if (ym_read_byte(fd, &ack) < 0)
        continue;
      if (ack == YM_ACK)
        ok = 1;
      else if (ack != YM_NAK)
        goto done;
    }
    if (!ok)
      goto done;
    remaining -= chunk;
    expect++;
  }

  for (int round = 0; round < 2; round++) {
    unsigned char eot = YM_EOT;
    if (ym_write_all(fd, &eot, 1) < 0)
      goto done;
    unsigned char ack;
    if (ym_read_byte(fd, &ack) < 0)
      goto done;
    if (ack == YM_ACK)
      break;
    if (ack != YM_NAK)
      goto done;
  }
  rc = 0;

done:
  if (in >= 0)
    close(in);
  if (raw)
    tcsetattr(fd, TCSANOW, &saved);
  if (rc == 0)
    shell_print(fd, "\r\nymodem-sx: %lld bytes <- %s\r\n", fsize, path);
  else
    shell_print(fd, "\r\nymodem-sx: FAILED <- %s\r\n", path ? path : "?");
  return rc;
}

static void shell_help(int fd) {
  shell_write_all(fd,
                  "commands:\r\n"
                  "  help                 this list\r\n"
                  "  version              goldfish version / build mode\r\n"
                  "  status               uptime, load, key device nodes\r\n"
                  "  verify               run device measurement, print result\r\n"
                  "  ls [path]            list a directory (default /dev)\r\n"
                  "  cat <path>           print a file (last 16 KiB if larger)\r\n"
                  "  shm                  dump camd frame header (/tmp/goldfish/frame)\r\n"
                  "  sh                   busybox shell on this serial line\r\n"
                  "  rx <path>            receive a file (YMODEM-1K) to path\r\n"
                  "  sx <path>            send a file (YMODEM-1K) from path\r\n"
                  "  ps                   list processes (pid, state, cmdline)\r\n"
                  "  stack                kernel stacks of all threads\r\n"
                  "  touch <path>         create an empty file\r\n"
                  "  relaunch [path]      exec the pushed goldfish binary in place\r\n"
                  "                       (default /tmp/goldfish/goldfish-nexus.new)\r\n"
                  "  reboot [-f|bootloader|recovery|android]\r\n"
                  "                       restart (default: bootloader)\r\n"
                  "  poweroff             power off\r\n"
                  "  exit                 refused: this shell must not die\r\n");
}

static void shell_status(int fd) {
  char buf[128];
  int f = open("/proc/uptime", O_RDONLY | O_CLOEXEC);
  if (f >= 0) {
    ssize_t n = read(f, buf, sizeof(buf) - 1);
    close(f);
    if (n > 0) {
      buf[n] = '\0';
      shell_print(fd, "uptime: %s", buf);
      if (buf[n - 1] != '\n')
        shell_write_all(fd, "\r\n");
    }
  }
  const char *nodes[] = {"/dev/fb0",        "/dev/graphics/fb0",
                         "/dev/input/event1", "/dev/input/event2",
                         "/dev/ttyHSL0",    "/dev/ttyMSM0",
                         "/dev/bcm2079x",   "/dev/video0",
                         "/dev/kmsg",       "/dev/urandom",
                         "/dev/hwrng",      "/dev/hw_random", NULL};
  for (int i = 0; nodes[i]; i++) {
    struct stat st;
    shell_print(fd, "  %-22s %s\r\n", nodes[i],
                stat(nodes[i], &st) == 0 ? "present" : "MISSING");
  }
}

/* Run the Analyze Device measurement on demand (dev diagnostics): prints the
 * same inputs the page shows (goldfish keeps no file state). */
static void shell_verify(int fd) {
  device_verify_result_t r;
  int rc = device_verify_measure(&r);
  shell_print(fd, "verify rc=%d ok=%d unlocked=%d\r\n", rc, r.ok, r.unlocked);
  shell_print(fd, "  uname       %s\r\n", r.uname_a[0] ? r.uname_a : "unavailable");
  shell_print(fd, "  global   %02x%02x%02x%02x\r\n", r.global_sha[0], r.global_sha[1],
              r.global_sha[2], r.global_sha[3]);
  shell_print(fd, "  recovery %02x%02x%02x%02x\r\n", r.recovery_logical_sha[0],
              r.recovery_logical_sha[1], r.recovery_logical_sha[2], r.recovery_logical_sha[3]);
  shell_print(fd, "  boot     %02x%02x%02x%02x\r\n", r.boot_logical_sha[0],
              r.boot_logical_sha[1], r.boot_logical_sha[2], r.boot_logical_sha[3]);
}

static void shell_ls(int fd, const char *path) {
  DIR *d = opendir(path);
  if (!d) {
    shell_print(fd, "ls: %s: %s\r\n", path, strerror(errno));
    return;
  }
  struct dirent *e;
  int count = 0;
  shell_print(fd, "%s:\r\n", path);
  while ((e = readdir(d)) != NULL && count < 64) {
    shell_print(fd, "  %s\r\n", e->d_name);
    count++;
  }
  closedir(d);
}

static void shell_cat(int fd, const char *path) {
  int f = open(path, O_RDONLY | O_CLOEXEC);
  if (f < 0) {
    shell_print(fd, "cat: %s: %s\r\n", path, strerror(errno));
    return;
  }
  off_t size = lseek(f, 0, SEEK_END);
  if (size > 16384)
    lseek(f, size - 16384, SEEK_SET);
  else
    lseek(f, 0, SEEK_SET);
  char buf[512];
  ssize_t n;
  size_t total = 0;
  while ((n = read(f, buf, sizeof(buf))) > 0 && total <= 16384) {
    /* Serial logging is \n-terminated; emit CRLF for the terminal. */
    for (ssize_t i = 0; i < n; i++) {
      char out[2];
      size_t olen = 0;
      if (buf[i] == '\n')
        out[olen++] = '\r';
      out[olen++] = buf[i];
      if (write(fd, out, olen) < 0)
        break;
    }
    total += (size_t)n;
  }
  close(f);
  shell_write_all(fd, "\r\n");
}

/* Mirror of struct shm_frame_hdr in camd.c / app_video_camera.c. */
struct bare_shm_hdr {
  volatile unsigned int seq;
  unsigned int magic;
  unsigned int w, h;
  unsigned int y_size;
  unsigned int frame_seq;
  unsigned int sweeping;
  unsigned int src_w, src_h;
  unsigned long long pub_ns;
};

static void shell_shm(int fd) {
  int f = open("/tmp/goldfish/frame", O_RDONLY | O_CLOEXEC);
  if (f < 0) {
    shell_print(fd, "shm: open: %s\r\n", strerror(errno));
    return;
  }
  struct bare_shm_hdr hdr;
  ssize_t n = read(f, &hdr, sizeof(hdr));
  close(f);
  if (n != (ssize_t)sizeof(hdr)) {
    shell_print(fd, "shm: short read (%d)\r\n", (int)n);
    return;
  }
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  unsigned long long now_ns =
      (unsigned long long)ts.tv_sec * 1000000000ULL + (unsigned long long)ts.tv_nsec;
  long long age_ms = hdr.pub_ns ? (long long)((now_ns - hdr.pub_ns) / 1000000ULL) : -1;
  shell_print(fd,
              "shm: seq=%u magic=0x%08x %ux%u y=%u frame_seq=%u sweeping=%u "
              "src=%ux%u pub_age_ms=%lld\r\n",
              hdr.seq, hdr.magic, hdr.w, hdr.h, hdr.y_size, hdr.frame_seq,
              hdr.sweeping, hdr.src_w, hdr.src_h, age_ms);
}

static void shell_ps(int fd, int with_stacks) {
  DIR *d = opendir("/proc");
  if (!d) {
    shell_print(fd, "ps: %s\r\n", strerror(errno));
    return;
  }
  struct dirent *e;
  int budget = with_stacks ? 400 : 0;
  while ((e = readdir(d)) != NULL) {
    if (e->d_name[0] < '0' || e->d_name[0] > '9')
      continue;
    char path[300];
    char cmd[160];
    cmd[0] = '\0';
    snprintf(path, sizeof(path), "/proc/%s/cmdline", e->d_name);
    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f >= 0) {
      ssize_t n = read(f, cmd, sizeof(cmd) - 1);
      close(f);
      if (n > 0) {
        cmd[n] = '\0';
        for (ssize_t i = 0; i < n; i++)
          if (cmd[i] == '\0')
            cmd[i] = ' ';
      } else {
        cmd[0] = '\0';
      }
    }
    char statbuf[256];
    char state = '?';
    statbuf[0] = '\0';
    snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
    f = open(path, O_RDONLY | O_CLOEXEC);
    if (f >= 0) {
      ssize_t n = read(f, statbuf, sizeof(statbuf) - 1);
      close(f);
      if (n > 0) {
        statbuf[n] = '\0';
        const char *rp = strrchr(statbuf, ')');
        if (rp && rp[1] == ' ' && rp[2])
          state = rp[2];
      }
    }
    shell_print(fd, "  %-6s %c %s\r\n", e->d_name, state, cmd[0] ? cmd : "(kernel?)");

    if (with_stacks && budget > 0) {
      char tpath[300];
      snprintf(tpath, sizeof(tpath), "/proc/%s/task", e->d_name);
      DIR *td = opendir(tpath);
      if (!td)
        continue;
      struct dirent *te;
      while ((te = readdir(td)) != NULL && budget > 0) {
        if (te->d_name[0] < '0' || te->d_name[0] > '9')
          continue;
        char spath[560];
        snprintf(spath, sizeof(spath), "/proc/%s/task/%s/stack", e->d_name, te->d_name);
        int sf = open(spath, O_RDONLY | O_CLOEXEC);
        if (sf < 0)
          continue;
        char sbuf[1024];
        ssize_t sn = read(sf, sbuf, sizeof(sbuf) - 1);
        close(sf);
        if (sn <= 0)
          continue;
        sbuf[sn] = '\0';
        shell_print(fd, "  [%s/%s]\r\n", e->d_name, te->d_name);
        char *save = NULL;
        for (char *ln = strtok_r(sbuf, "\n", &save); ln && budget > 0;
             ln = strtok_r(NULL, "\n", &save)) {
          shell_print(fd, "    %s\r\n", ln);
          budget--;
        }
      }
      closedir(td);
    }
  }
  closedir(d);
}

/* Fork+exec the static busybox shell embedded in the initramfs
 * (/bin/sh) on this serial line, returning to the native CLI when it
 * exits.  The native shell ignores SIGINT while busybox runs (both
 * share the tty foreground): Ctrl-C must hit busybox's jobs, not us. */
static void shell_busybox(int fd) {
  /* The transport fd is O_NONBLOCK for the poll loop; busybox sh
   * (and children like base64 -d during a push) must see blocking
   * stdin or reads return EAGAIN/EOF mid-stream and the shell
   * dies.  Clear it for the child; the parent poll loop is
   * unaffected (poll still gates reads). */
  int fl = fcntl(fd, F_GETFL);
  if (fl >= 0)
    fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
  /* Save the transport termios: the poll loop owns the line
   * modes (raw on ACM, kernel defaults on UART) and busybox
   * retunes them for interactive editing.  Restore afterwards
   * so the native shell keeps working byte-wise. */
  struct termios saved_tio;
  int have_tio = (tcgetattr(fd, &saved_tio) == 0);
  pid_t pid = fork();
  if (pid < 0) {
    shell_print(fd, "sh: fork: %s\r\n", strerror(errno));
    return;
  }
  if (pid == 0) {
    /* Give busybox a controlling terminal on this transport.
     * Without one it prints "can't access tty", then dies on
     * stdin EOF (UART) or stdout EBADF (ACM) — seen on 6.16/7.3
     * boots; the 3.4 transport happened to already be PID1's
     * ctty.  New session + TIOCSCTTY on the transport fd. */
    setsid();
    ioctl(fd, TIOCSCTTY, 1); /* force: transport is PID1's ctty */
    dup2(fd, STDIN_FILENO);
    dup2(fd, STDOUT_FILENO);
    dup2(fd, STDERR_FILENO);
    /* dup2(x, x) is a no-op and does NOT clear FD_CLOEXEC: when
     * the transport fd happens to be 0 (opened O_CLOEXEC into
     * PID1's free stdin slot), exec then closes stdin and
     * busybox exits instantly on EOF (proven by probe: fd0
     * closed at /bin/sh entry, fd1/fd2 fine).  Clear CLOEXEC
     * on the std fds explicitly. */
    {
      int stdfd;
      for (stdfd = 0; stdfd <= 2; stdfd++) {
        int fl2 = fcntl(stdfd, F_GETFD);
        if (fl2 >= 0)
          fcntl(stdfd, F_SETFD, fl2 & ~FD_CLOEXEC);
      }
    }
    /* Sane interactive termios as a starting point for
     * busybox's line editor (it retunes from here); CLOCAL
     * kept set since the MSM UART has no carrier wired.
     * VMIN=1/VTIME=0 so reads block for a keypress instead
     * of returning 0.  (The actual spawn-death root cause
     * was the FD_CLOEXEC issue cleared just above.) */
    {
      struct termios tio;
      if (tcgetattr(STDIN_FILENO, &tio) == 0) {
        tio.c_cflag |= (CLOCAL | CREAD | CS8);
        tio.c_cflag &= ~(PARENB | CSTOPB);
        tio.c_iflag |= ICRNL;
        tio.c_lflag |= (ICANON | ECHO | ISIG | IEXTEN);
        tio.c_cc[VMIN] = 1;
        tio.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &tio);
      }
    }
    setenv("PATH", "/bin:/sbin", 1);
    setenv("HOME", "/root", 1);
    execl("/bin/sh", "sh", "-i", (char *)NULL);
    _exit(127);
  }
  signal(SIGINT, SIG_IGN);
  int st;
  while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
    ;
  signal(SIGINT, SIG_DFL);
  if (have_tio)
    tcsetattr(fd, TCSANOW, &saved_tio);
  shell_print(fd, "[busybox sh exited]\r\n");
}

static void shell_dispatch(int fd, char *line) {
  /* Tokenise a copy: first word is the command, rest is its argument. */
  char *save = NULL;
  char *cmd = strtok_r(line, " \t", &save);
  if (!cmd)
    return;
  char *arg = strtok_r(NULL, "\r\n", &save);
  while (arg && (*arg == ' ' || *arg == '\t'))
    arg++;

  if (strcmp(cmd, "help") == 0) {
    shell_help(fd);
  } else if (strcmp(cmd, "version") == 0) {
    shell_write_all(fd, "goldfish-nexus bare-init (goldfish as PID 1, native shell)\r\n");
#ifdef KERN_CAMERA_IN_PROCESS
    shell_write_all(fd, "  camera: in-process camd linked in\r\n");
#else
    shell_write_all(fd, "  camera: external /opt/goldfish/camd (bare build needs in-process)\r\n");
#endif
  } else if (strcmp(cmd, "status") == 0) {
    shell_status(fd);
  } else if (strcmp(cmd, "verify") == 0) {
    shell_verify(fd);
  } else if (strcmp(cmd, "ls") == 0) {
  } else if (strcmp(cmd, "ls") == 0) {
    shell_ls(fd, (arg && *arg) ? arg : "/dev");
  } else if (strcmp(cmd, "ps") == 0) {
    shell_ps(fd, 0);
  } else if (strcmp(cmd, "stack") == 0) {
    shell_ps(fd, 1);
  } else if (strcmp(cmd, "rx") == 0) {
    ym_receive(fd, (arg && *arg) ? arg : "/tmp/goldfish/");
  } else if (strcmp(cmd, "sx") == 0) {
    if (arg && *arg)
      ym_send(fd, arg);
    else
      shell_print(fd, "sx: path required\r\n");
  } else if (strcmp(cmd, "sh") == 0) {
    shell_busybox(fd);
  } else if (strcmp(cmd, "shm") == 0) {
    shell_shm(fd);
  } else if (strcmp(cmd, "cat") == 0) {
    if (arg && *arg)
      shell_cat(fd, arg);
    else
      shell_write_all(fd, "cat: path required\r\n");
  } else if (strcmp(cmd, "touch") == 0) {
    if (arg && *arg) {
      int f = open(arg, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
      if (f >= 0) {
        close(f);
        shell_print(fd, "touch: %s\r\n", arg);
      } else {
        shell_print(fd, "touch: %s: %s\r\n", arg, strerror(errno));
      }
    } else {
      shell_write_all(fd, "touch: path required\r\n");
    }
  } else if (strcmp(cmd, "reboot") == 0) {
    const char *reason = "bootloader";
    if (arg && *arg) {
      if (strcmp(arg, "android") == 0 || strcmp(arg, "boot") == 0)
        reason = NULL;
      else if (strcmp(arg, "recovery") == 0)
        reason = "recovery";
      else if (strcmp(arg, "bootloader") == 0 || strcmp(arg, "-f") == 0)
        reason = "bootloader";
      else {
        shell_print(fd, "reboot: unknown target '%s' (bootloader|recovery|android|-f)\r\n", arg);
        return;
      }
    }
    if (!reason) {
      bare_clear_bcb();
    } else if (strcmp(reason, "bootloader") == 0) {
      bare_bcb_set_command("bootloader");
    } else if (strcmp(reason, "recovery") == 0) {
      bare_bcb_set_command("boot-recovery");
    }
    bare_fb_clear();
    shell_print(fd, "rebooting (%s)...\r\n", reason ? reason : "android (boot partition)");
    sync();
    if (bare_restart(reason) != 0)
      shell_print(fd, "reboot failed: %s (goldfish continues)\r\n", strerror(errno));
  } else if (strcmp(cmd, "poweroff") == 0) {
    bare_fb_clear();
    shell_write_all(fd, "powering off...\r\n");
    sync();
    if (syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                LINUX_REBOOT_CMD_POWER_OFF, NULL) != 0)
      shell_print(fd, "poweroff failed: %s (goldfish continues)\r\n", strerror(errno));
  } else if (strcmp(cmd, "relaunch") == 0) {
    const char *path = (arg && *arg) ? arg : "/tmp/goldfish/goldfish-nexus.new";
    struct stat st;
    unsigned char magic[4] = {0};
    int f = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = f >= 0 ? read(f, magic, sizeof(magic)) : -1;
    int is_x = f >= 0 && fstat(f, &st) == 0 && (st.st_mode & 0111);

    if (f >= 0)
      close(f);
    if (n != (ssize_t)sizeof(magic) || magic[0] != 0x7f || magic[1] != 'E' ||
        magic[2] != 'L' || magic[3] != 'F' || !is_x) {
      shell_print(fd, "relaunch: %s is not an executable ELF (goldfish continues)\r\n",
                  path);
      return;
    }
    /* Reap this image's children (camd, orphaned shells) so the
     * new image does not run alongside leftovers from the old one
     * (two camd instances fighting over the camera, a stale busybox
     * sh holding the tty).  SIGTERM sweep, brief grace, SIGKILL
     * sweep; exec discards the rest either way. */
    {
      for (int pass = 0; pass < 2; pass++) {
        DIR *proc = opendir("/proc");
        pid_t self_pid = getpid();
        int sig = pass == 0 ? SIGTERM : SIGKILL;

        if (!proc)
          break;
        struct dirent *de;
        while ((de = readdir(proc)) != NULL) {
          if (!isdigit((unsigned char)de->d_name[0]))
            continue;
          char spath[300];
          char sbuf[256];
          snprintf(spath, sizeof(spath), "/proc/%s/stat", de->d_name);
          int pf = open(spath, O_RDONLY | O_CLOEXEC);
          if (pf < 0)
            continue;
          ssize_t rn = read(pf, sbuf, sizeof(sbuf) - 1);
          close(pf);
          if (rn <= 0)
            continue;
          sbuf[rn] = '\0';
          char *rp = strrchr(sbuf, ')');
          char state = 0;
          int ppid = 0;
          pid_t pid = (pid_t)atoi(de->d_name);

          if (!rp || sscanf(rp + 2, "%c %d", &state, &ppid) != 2)
            continue;
          if (ppid == self_pid && pid != self_pid)
            kill(pid, sig);
        }
        closedir(proc);
        usleep(300000);
      }
    }
    shell_print(fd, "relaunching goldfish from %s...\r\n", path);
    /* Diagnostic probes (path contains "probe") must see the
     * steady-state framebuffer: don't blank it first. */
    if (!strstr(path, "probe"))
      bare_fb_clear();
    sync();
    {
      char *const argv[] = {"/init", NULL};
      char *const envp[] = {"PATH=/bin:/sbin", "HOME=/root", NULL};
      execve(path, argv, envp);
    }
    shell_print(fd, "relaunch: execve failed: %s (goldfish continues)\r\n",
                strerror(errno));
  } else if (strcmp(cmd, "exit") == 0 || strcmp(cmd, "quit") == 0) {
    shell_write_all(fd, "exit refused: the bare shell must stay alive; use reboot/poweroff\r\n");
  } else {
    shell_print(fd, "%s: unknown command (try help)\r\n", cmd);
  }
}

/* Open the serial device without ever blocking on carrier: a blocking
 * tty open waits for DCD unless CLOCAL is set, and nothing in a bare
 * boot sets it (TWRP/Android init does that for its console; we have no
 * init).  Open O_NONBLOCK, then set CLOCAL|CREAD|CS8 at 115200 ourselves
 * and clear O_NONBLOCK.  Canonical mode + echo stay as the tty defaults,
 * so typed lines arrive line-buffered with local echo. */
static int open_serial(void) {
  /* 3.4 names the UART ttyHSL0, 6.16/7.3 ttyMSM0. On a fast 6.16/7.3
   * boot the serial driver probe is deferred and may not have
   * registered when PID1 gets here (observed: "unable to open an
   * initial console" panic when PID1 relied on kernel stdio), so
   * retry the candidates for up to ~10 s. */
  static const char *candidates[] = {"/dev/ttyHSL0", "/dev/ttyMSM0",
                                     "/dev/console", NULL};
  int fd = -1;
  const char *name = NULL;
  for (int attempt = 0; attempt < 100 && fd < 0; attempt++) {
    for (int i = 0; candidates[i]; i++) {
      fd = open(candidates[i], O_RDWR | O_NONBLOCK | O_CLOEXEC);
      if (fd >= 0) {
        name = candidates[i];
        break;
      }
    }
    if (fd < 0)
      usleep(100000);
  }
  if (fd < 0)
    return -1;

  struct termios tio;
  if (tcgetattr(fd, &tio) == 0) {
    tio.c_cflag |= (CLOCAL | CREAD | CS8);
    tio.c_cflag &= ~(PARENB | CSTOPB);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tcsetattr(fd, TCSANOW, &tio);
  }
  int flags = fcntl(fd, F_GETFL);
  if (flags >= 0)
    fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  bare_log("serial shell opened %s (fd %d)", name, fd);
  return fd;
}

/* Dev option: USB ACM serial console (/dev/ttyGS0) via the android
 * gadget, as an alternative CLI transport when no UART is available.
 * Dev shell builds only (this whole shell is GOLDFISH_BARE_SHELL-gated);
 * release builds have no shell at all.  Enable with the cmdline knob
 * goldfish_bare.acm=0 to opt out.  The gadget comes up lazily on first
 * shell start so a missing UDC never blocks boot. */
static int g_acm_tried = 0;

/* Configfs ACM gadget (6.16/7.3 fallback when the 3.4 android_usb
 * sysfs is absent).  Idempotent: safe to retry until the UDC binds
 * and /dev/ttyGS0 appears.  Mirrors the rescue-shell gadget setup. */
static int acm_wr(const char *path, const char *val) {
  int fd = open(path, O_WRONLY);
  ssize_t w;
  if (fd < 0)
    return -1;
  w = write(fd, val, strlen(val));
  close(fd);
  return w < 0 ? -1 : 0;
}

static int bare_acm_configfs(void) {
  char p[256];
  char udc[300] = "";
  DIR *d;
  struct dirent *e;

  bare_mount("configfs", "/sys/kernel/config", "configfs");
  mkdir("/sys/kernel/config/usb_gadget", 0755);
  mkdir("/sys/kernel/config/usb_gadget/g1", 0755);
  acm_wr("/sys/kernel/config/usb_gadget/g1/idVendor", "0x1d6b");
  acm_wr("/sys/kernel/config/usb_gadget/g1/idProduct", "0x0104");
  acm_wr("/sys/kernel/config/usb_gadget/g1/bcdDevice", "0x0100");
  mkdir("/sys/kernel/config/usb_gadget/g1/strings", 0755);
  mkdir("/sys/kernel/config/usb_gadget/g1/strings/0x409", 0755);
  acm_wr("/sys/kernel/config/usb_gadget/g1/strings/0x409/serialnumber",
         "0643efdc");
  acm_wr("/sys/kernel/config/usb_gadget/g1/strings/0x409/manufacturer",
         "goldfish-nexus");
  acm_wr("/sys/kernel/config/usb_gadget/g1/strings/0x409/product",
         "ACM-Serial");
  mkdir("/sys/kernel/config/usb_gadget/g1/configs", 0755);
  mkdir("/sys/kernel/config/usb_gadget/g1/configs/c.1", 0755);
  acm_wr("/sys/kernel/config/usb_gadget/g1/configs/c.1/MaxPower", "250");
  mkdir("/sys/kernel/config/usb_gadget/g1/configs/c.1/strings", 0755);
  mkdir("/sys/kernel/config/usb_gadget/g1/configs/c.1/strings/0x409", 0755);
  acm_wr("/sys/kernel/config/usb_gadget/g1/configs/c.1/strings/0x409/"
         "configuration",
         "acm");
  mkdir("/sys/kernel/config/usb_gadget/g1/functions", 0755);
  mkdir("/sys/kernel/config/usb_gadget/g1/functions/acm.usb0", 0755);
  if (symlink("/sys/kernel/config/usb_gadget/g1/functions/acm.usb0",
              "/sys/kernel/config/usb_gadget/g1/configs/c.1/acm.usb0") != 0 &&
      errno != EEXIST)
    bare_log("acm link usb0: %s", strerror(errno));
  /* Dedicated transfer + log endpoints (ttyGS1/Goldfish-xfer, ttyGS2/kmsg):
   * multiplexing transfers over the shell tty wedged grabs reliably. */
  mkdir("/sys/kernel/config/usb_gadget/g1/functions/acm.usb1", 0755);
  if (symlink("/sys/kernel/config/usb_gadget/g1/functions/acm.usb1",
              "/sys/kernel/config/usb_gadget/g1/configs/c.1/acm.usb1") != 0 &&
      errno != EEXIST)
    bare_log("acm link usb1: %s", strerror(errno));
  mkdir("/sys/kernel/config/usb_gadget/g1/functions/acm.usb2", 0755);
  if (symlink("/sys/kernel/config/usb_gadget/g1/functions/acm.usb2",
              "/sys/kernel/config/usb_gadget/g1/configs/c.1/acm.usb2") != 0 &&
      errno != EEXIST)
    bare_log("acm link usb2: %s", strerror(errno));

  d = opendir("/sys/class/udc");
  if (d) {
    while ((e = readdir(d)) != NULL) {
      if (e->d_name[0] != '.') {
        snprintf(udc, sizeof(udc), "%s", e->d_name);
        break;
      }
    }
    closedir(d);
  }
  if (!udc[0]) {
    bare_log("acm console: no UDC in /sys/class/udc (retrying later)");
    return -1;
  }
  snprintf(p, sizeof(p), "/sys/kernel/config/usb_gadget/g1/UDC");
  if (acm_wr(p, udc) < 0) {
    bare_log("acm console: configfs UDC bind to %s failed: %s", udc,
             strerror(errno));
    return -1;
  }
  bare_log("acm console: configfs gadget bound to %s", udc);
  return 0;
}

static int bare_acm_console_init(void) {
  static const char *const paths[] = {
      "/sys/class/android_usb/android0/acm_transports",
      "/sys/class/android_usb/android0/functions",
      "/sys/class/android_usb/android0/enable",
      NULL,
  };
  char buf[64];
  int fd;

  if (g_acm_tried && access("/dev/ttyGS0", F_OK) == 0)
    return 0;
  g_acm_tried = 1;

  if (bare_cmdline_int("goldfish_bare.acm", 1) == 0) {
    bare_log("acm console disabled (goldfish_bare.acm=0)");
    return -1;
  }

  bare_log("acm console: bringing up gadget");
  /* acm_transports lives on the acm function device, created as
   * f_acm under android0 (android.c: dev_name = "f_" + name). */
  fd = open("/sys/class/android_usb/android0/acm_transports", O_WRONLY);
  if (fd < 0)
    fd = open("/sys/class/android_usb/android0/f_acm/acm_transports",
              O_WRONLY);
  if (fd < 0) {
    /* Fall back: some builds expose it under the function dir. */
    fd = open("/sys/class/android_usb/android0/acm/acm_transports",
              O_WRONLY);
  }
  if (fd >= 0) {
    ssize_t w = write(fd, "tty", 3);
    (void)w;
    close(fd);
    bare_log("acm console: acm_transports=tty");
  } else {
    bare_log("acm console: acm_transports sysfs absent");
  }

  bare_log("acm console: writing functions=acm");
  fd = open(paths[1], O_WRONLY);
  if (fd < 0) {
    bare_log("acm console: android gadget sysfs absent, configfs");
    return bare_acm_configfs();
  }
  ssize_t w = write(fd, "acm", 3);
  close(fd);
  if (w < 0) {
    bare_log("acm console: functions write failed: %s", strerror(errno));
    return -1;
  }

  bare_log("acm console: writing enable=1");
  fd = open(paths[2], O_WRONLY);
  if (fd < 0) {
    bare_log("acm console: enable sysfs absent");
    return -1;
  }
  w = write(fd, "1", 1);
  close(fd);
  if (w < 0) {
    bare_log("acm console: enable failed: %s", strerror(errno));
    return -1;
  }
  (void)buf;
  bare_log("acm console: gadget enabled (acm)");
  return 0;
}

/* Line state per transport.  Command output goes to the fd the
 * line arrived on. */
typedef struct {
  int fd;
  char line[160];
  size_t len;
  int announced;
  int prev_cr;
} shell_transport_t;

static void shell_transport_feed(shell_transport_t *t, char c) {
  /* CRLF pairs dispatch once, not twice (second empty dispatch
   * only re-prompts). */
  if (c == '\n' && t->prev_cr) {
    t->prev_cr = 0;
    return;
  }
  t->prev_cr = (c == '\r');
  if (c == '\n' || c == '\r') {
    t->line[t->len] = '\0';
    shell_dispatch(t->fd, t->line);
    t->len = 0;
    shell_write_all(t->fd, "bare-sh> ");
  } else if (c == 0x7f || c == '\b') {
    if (t->len > 0)
      t->len--;
  } else if (t->len + 1 < sizeof(t->line)) {
    t->line[t->len++] = c;
  }
}

static void shell_transport_open(shell_transport_t *t, int fd,
                                 const char *name) {
  t->fd = fd;
  t->len = 0;
  t->prev_cr = 0;
  t->announced = 1;
  bare_log("serial shell starting on %s (pid %d)", name, (int)getpid());
  shell_write_all(fd, "\r\ngoldfish-nexus bare shell — type 'help'\r\n");
  shell_write_all(fd, "bare-sh> ");
}

int bare_shell_one(const char *which) {
  /* PID 1 installed SIGCHLD=SIG_IGN (auto-reap) before forking us;
   * restore the default so our own forks (busybox sh) can be waited on. */
  signal(SIGCHLD, SIG_DFL);
  bare_read_cmdline();
  int is_acm = strcmp(which, "acm") == 0;
  if (is_acm)
    bare_acm_console_init();

  shell_transport_t t;
  memset(&t, 0, sizeof(t));
  t.fd = -1;
  for (;;) {
    if (t.fd < 0) {
      int fd = -1;
      const char *name = "ttyHSL0";
      if (is_acm) {
        fd = open("/dev/ttyGS0", O_RDWR | O_CLOEXEC | O_NONBLOCK);
        name = "ttyGS0";
        if (fd >= 0) {
          /* Raw mode for the gadget tty: it otherwise stays in
           * canonical+echo (9600 sane defaults), which echoes input,
           * delivers spurious empty-line dispatches on line-coding
           * changes, and turns Ctrl-C into SIGINT for the shell
           * process.  The shell does its own line editing in
           * shell_transport_feed.  Baud is ignored by f_acm. */
          struct termios tio;
          if (tcgetattr(fd, &tio) == 0) {
            cfmakeraw(&tio);
            tio.c_cflag |= (CLOCAL | CREAD | CS8);
            tcsetattr(fd, TCSANOW, &tio);
          }
          (void)bare_acm_console_init();
        }
      } else {
        fd = open_serial();
      }
      if (fd < 0) {
        sleep(1);
        continue;
      }
      shell_transport_open(&t, fd, name);
    }

    struct pollfd pfd = {.fd = t.fd, .events = POLLIN};
    int pr = poll(&pfd, 1, 2000);
    if (pr < 0 && errno != EINTR) {
      bare_log("serial shell (%s) poll failed: %s", which, strerror(errno));
      sleep(1);
      continue;
    }
    if (pr <= 0)
      continue;
    if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
      char buf[64];
      ssize_t n = read(t.fd, buf, sizeof(buf));
      if (n > 0) {
        for (ssize_t k = 0; k < n; k++)
          shell_transport_feed(&t, buf[k]);
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        continue; /* non-blocking ACM with no data: not a disconnect */
      } else if (n == 0 || (n < 0 && errno != EINTR)) {
        bare_log("serial shell (%s) transport ended", which);
        close(t.fd);
        t.fd = -1;
        t.announced = 0;
      }
    } else {
      close(t.fd);
      t.fd = -1;
      t.announced = 0;
    }
  }
  return 0;
}


/* --- ACM transfer endpoint (/dev/ttyGS1) ----------------------------------
 *
 * Dedicated file-transfer tty, deliberately separate from the shell
 * ttyGS0: no prompts, no echo, no kernel console spam interleaved in
 * the byte stream.  Line protocol (host -> device):
 *   PING                -> "PONG goldfish-xfer-1\n"
 *   FBINFO              -> "OK <xres> <yres> <stride> <pages> <bpp>\n"
 *   FB <page>           -> "OKGZ <n>\n" + gzip(framebuffer page) bytes
 *   GET <path>          -> "OKGZ <n>\n" + gzip(file) bytes
 *   PUT <path> <n>      -> <n> raw bytes, then "OK\n"
 *   PUTGZ <path> <n>    -> <n> gzip bytes, then "OK\n"
 * Errors reply "ERR <detail>\n".  GET/FB compress device-side with
 * busybox gzip into a tmpfile first so the byte count is known up
 * front.  Dev builds only (this whole block is GOLDFISH_BARE_SHELL). */
static int xfer_write_all(int fd, const char *buf, size_t len) {
  while (len > 0) {
    ssize_t n = write(fd, buf, len);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    buf += n;
    len -= (size_t)n;
  }
  return 0;
}

static int xfer_read_line(int fd, char *buf, size_t cap) {
  size_t len = 0;
  while (len + 1 < cap) {
    char c;
    ssize_t n = read(fd, &c, 1);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    if (n == 0)
      return -1; /* EOF: host went away */
    if (c == '\n')
      break;
    if (c != '\r')
      buf[len++] = c;
  }
  buf[len] = '\0';
  return (int)len;
}

static int xfer_open_tty(const char *path) {
  int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0)
    return -1;
  struct termios tio;
  if (tcgetattr(fd, &tio) == 0) {
    cfmakeraw(&tio);
    tio.c_cflag |= (CLOCAL | CREAD | CS8);
    tio.c_cc[VMIN] = 1;
    tio.c_cc[VTIME] = 0;
    tcsetattr(fd, TCSANOW, &tio);
  }
  int fl = fcntl(fd, F_GETFL);
  if (fl >= 0)
    fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
  return fd;
}

static int xfer_wait_ok(pid_t pid) {
  int st = 0;
  pid_t w;
  do {
    w = waitpid(pid, &st, 0);
  } while (w < 0 && errno == EINTR);
  return (w == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : -1;
}

static int xfer_path_ok(const char *path) {
  return path && path[0] == '/' && strlen(path) < 200 && !strstr(path, "..");
}

/* gzip a regular file into tmp; returns compressed size or -1. */
static int xfer_gzip_path(const char *path, const char *tmp, long long *size_out) {
  pid_t pid = fork();
  if (pid == 0) {
    int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out < 0)
      _exit(127);
    dup2(out, STDOUT_FILENO);
    execl("/bin/busybox", "gzip", "-c", path, (char *)NULL);
    _exit(127);
  }
  if (pid < 0 || xfer_wait_ok(pid) != 0)
    return -1;
  struct stat st;
  if (stat(tmp, &st) != 0)
    return -1;
  *size_out = (long long)st.st_size;
  return 0;
}

/* gzip one framebuffer page (dd | gzip) into tmp. */
static int xfer_gzip_fb(unsigned long long page_off, unsigned long long page_size,
                        const char *tmp, long long *size_out) {
  char skip[48], count[48], bsarg[32];
  const char *bs = "1";
  unsigned long long skipn = page_off, countn = page_size;
  if (page_size % 4096 == 0 && page_off % 4096 == 0) {
    bs = "4096";
    skipn = page_off / 4096;
    countn = page_size / 4096;
  }
  snprintf(bsarg, sizeof(bsarg), "bs=%s", bs);
  snprintf(skip, sizeof(skip), "skip=%llu", skipn);
  snprintf(count, sizeof(count), "count=%llu", countn);
  int pfd[2];
  if (pipe(pfd) != 0)
    return -1;
  pid_t dd = fork();
  if (dd == 0) {
    dup2(pfd[1], STDOUT_FILENO);
    close(pfd[0]);
    close(pfd[1]);
    execl("/bin/busybox", "dd", "if=/dev/fb0", bsarg, skip, count, (char *)NULL);
    _exit(127);
  }
  pid_t gz = fork();
  if (gz == 0) {
    int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out < 0)
      _exit(127);
    dup2(pfd[0], STDIN_FILENO);
    dup2(out, STDOUT_FILENO);
    close(pfd[0]);
    close(pfd[1]);
    execl("/bin/busybox", "gzip", "-c", "-9", (char *)NULL);
    _exit(127);
  }
  close(pfd[0]);
  close(pfd[1]);
  if (dd < 0 || gz < 0)
    return -1;
  int rc1 = xfer_wait_ok(dd);
  int rc2 = xfer_wait_ok(gz);
  if (rc1 != 0 || rc2 != 0)
    return -1;
  struct stat st;
  if (stat(tmp, &st) != 0)
    return -1;
  *size_out = (long long)st.st_size;
  return 0;
}

static int xfer_fb_info(unsigned *xres, unsigned *yres, unsigned *stride,
                        unsigned *pages, unsigned *bpp,
                        unsigned long long *page_size) {
  int fd = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  struct fb_fix_screeninfo fix;
  struct fb_var_screeninfo var;
  int ok = ioctl(fd, FBIOGET_FSCREENINFO, &fix) == 0 &&
           ioctl(fd, FBIOGET_VSCREENINFO, &var) == 0;
  close(fd);
  if (!ok || !var.yres || !fix.line_length)
    return -1;
  unsigned pg = 1;
  if (var.yres_virtual > var.yres && var.yres_virtual % var.yres == 0)
    pg = var.yres_virtual / var.yres;
  /* Some fbdev bindings leave yres_virtual == yres while smem_len
   * covers all flips (observed: 5760 virtual via sysfs, smem 3x). */
  unsigned long long page_bytes = (unsigned long long)fix.line_length * var.yres;
  if (page_bytes && fix.smem_len % page_bytes == 0 &&
      fix.smem_len / page_bytes > pg)
    pg = (unsigned)(fix.smem_len / page_bytes);
  *xres = var.xres;
  *yres = var.yres;
  *stride = fix.line_length;
  *pages = pg;
  *bpp = var.bits_per_pixel;
  *page_size = (unsigned long long)fix.line_length * var.yres;
  return 0;
}

static int xfer_stream_file(int fd, const char *path) {
  int in = open(path, O_RDONLY | O_CLOEXEC);
  if (in < 0)
    return -1;
  char buf[65536];
  int rc = 0;
  for (;;) {
    ssize_t n = read(in, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR)
        continue;
      rc = -1;
      break;
    }
    if (n == 0)
      break;
    if (xfer_write_all(fd, buf, (size_t)n) != 0) {
      rc = -1;
      break;
    }
  }
  close(in);
  return rc;
}

/* Read exactly n bytes from fd into the open out fd. 0 ok, -1 error. */
static int xfer_read_exact_to(int fd, int out, unsigned long long n) {
  char buf[65536];
  while (n > 0) {
    size_t want = n > sizeof(buf) ? sizeof(buf) : (size_t)n;
    ssize_t r = read(fd, buf, want);
    if (r < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    if (r == 0)
      return -1;
    if (xfer_write_all(out, buf, (size_t)r) != 0)
      return -1;
    n -= (unsigned long long)r;
  }
  return 0;
}

static void xfer_err(int fd, const char *msg) {
  char buf[128];
  snprintf(buf, sizeof(buf), "ERR %s\n", msg);
  (void)xfer_write_all(fd, buf, strlen(buf));
}

int bare_xfer_main(void) {
  signal(SIGCHLD, SIG_DFL);
  bare_read_cmdline();
  if (bare_cmdline_int("goldfish_bare.acm", 1) == 0)
    return 0;
  (void)bare_acm_console_init();
  const char *tmp = "/tmp/goldfish/.xfer.gz";
  const char *tmpput = "/tmp/goldfish/.xfer-put.gz";
  for (;;) {
    int fd = xfer_open_tty("/dev/ttyGS1");
    if (fd < 0) {
      sleep(1);
      continue;
    }
    bare_log("xfer: ttyGS1 open");
    int dead = 0;
    while (!dead) {
      char line[256];
      if (xfer_read_line(fd, line, sizeof(line)) < 0)
        break;
      if (line[0] == '\0')
        continue;
      if (strcmp(line, "PING") == 0) {
        dead = xfer_write_all(fd, "PONG goldfish-xfer-1\n", 21) != 0;
      } else if (strcmp(line, "FBINFO") == 0) {
        unsigned x, y, stride, pages, bpp;
        unsigned long long psize;
        char reply[96];
        if (xfer_fb_info(&x, &y, &stride, &pages, &bpp, &psize) == 0)
          snprintf(reply, sizeof(reply), "OK %u %u %u %u %u\n", x, y, stride, pages, bpp);
        else
          snprintf(reply, sizeof(reply), "ERR fbinfo failed\n");
        dead = xfer_write_all(fd, reply, strlen(reply)) != 0;
      } else if (strncmp(line, "FB ", 3) == 0) {
        unsigned x, y, stride, pages, bpp;
        unsigned long long psize;
        long page = strtol(line + 3, NULL, 10);
        if (xfer_fb_info(&x, &y, &stride, &pages, &bpp, &psize) != 0 || page < 0 ||
            (unsigned)page >= pages) {
          xfer_err(fd, "bad fb page");
        } else {
          long long gzsize = 0;
          char hdr[64];
          if (xfer_gzip_fb((unsigned long long)page * psize, psize, tmp, &gzsize) != 0) {
            xfer_err(fd, "fb capture failed");
          } else {
            snprintf(hdr, sizeof(hdr), "OKGZ %lld\n", gzsize);
            if (xfer_write_all(fd, hdr, strlen(hdr)) != 0 ||
                xfer_stream_file(fd, tmp) != 0)
              dead = 1;
          }
          unlink(tmp);
        }
      } else if (strncmp(line, "GET ", 4) == 0) {
        const char *path = line + 4;
        struct stat st;
        if (!xfer_path_ok(path) || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
          xfer_err(fd, "bad path");
        } else {
          long long gzsize = 0;
          char hdr[64];
          if (xfer_gzip_path(path, tmp, &gzsize) != 0) {
            xfer_err(fd, "gzip failed");
          } else {
            snprintf(hdr, sizeof(hdr), "OKGZ %lld\n", gzsize);
            if (xfer_write_all(fd, hdr, strlen(hdr)) != 0 ||
                xfer_stream_file(fd, tmp) != 0)
              dead = 1;
          }
          unlink(tmp);
        }
      } else if (strncmp(line, "PUT ", 4) == 0 || strncmp(line, "PUTGZ ", 6) == 0) {
        int gz = line[3] == 'G';
        char *save = NULL;
        char *cmd = strtok_r(line, " ", &save);
        char *path = strtok_r(NULL, " ", &save);
        char *nstr = strtok_r(NULL, " ", &save);
        unsigned long long n = nstr ? strtoull(nstr, NULL, 10) : 0;
        (void)cmd;
        if (!xfer_path_ok(path) || !nstr || n > (128ull << 20)) {
          xfer_err(fd, "bad put args");
          continue;
        }
        const char *dest = gz ? tmpput : path;
        int out = open(dest, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (out < 0 || xfer_read_exact_to(fd, out, n) != 0) {
          if (out >= 0)
            close(out);
          xfer_err(fd, "put write failed");
          unlink(dest);
          continue;
        }
        close(out);
        if (!gz) {
          dead = xfer_write_all(fd, "OK\n", 3) != 0;
        } else {
          int dfd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
          int ok = 0;
          if (dfd >= 0) {
            pid_t pid = fork();
            if (pid == 0) {
              dup2(dfd, STDOUT_FILENO);
              execl("/bin/busybox", "gunzip", "-c", tmpput, (char *)NULL);
              _exit(127);
            }
            ok = pid > 0 && xfer_wait_ok(pid) == 0;
            close(dfd);
          }
          unlink(tmpput);
          if (!ok)
            xfer_err(fd, "putgz gunzip failed");
          else
            dead = xfer_write_all(fd, "OK\n", 3) != 0;
        }
      } else {
        xfer_err(fd, "unknown command");
      }
    }
    bare_log("xfer: ttyGS1 closed");
    close(fd);
  }
  return 0;
}

/* --- ACM log endpoint (/dev/ttyGS2) ---------------------------------------
 * Mirrors /dev/kmsg to a dedicated ACM tty so kernel logs are available
 * even without the UART adapter.  Writes drop bytes when the host is
 * not reading (non-blocking tty); the endpoint reopens on errors. */
int bare_acmlog_main(void) {
  signal(SIGCHLD, SIG_DFL);
  bare_read_cmdline();
  if (bare_cmdline_int("goldfish_bare.acm", 1) == 0)
    return 0;
  (void)bare_acm_console_init();
  for (;;) {
    int tfd = open("/dev/ttyGS2", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (tfd < 0) {
      sleep(1);
      continue;
    }
    struct termios tio;
    if (tcgetattr(tfd, &tio) == 0) {
      cfmakeraw(&tio);
      tio.c_cflag |= (CLOCAL | CREAD | CS8);
      tcsetattr(tfd, TCSANOW, &tio);
    }
    int kfd = open("/dev/kmsg", O_RDONLY | O_CLOEXEC);
    if (kfd < 0) {
      close(tfd);
      sleep(1);
      continue;
    }
    bare_log("acmlog: ttyGS2 open, mirroring kmsg");
    int dead = 0;
    while (!dead) {
      struct pollfd pfd = {.fd = kfd, .events = POLLIN};
      int pr = poll(&pfd, 1, 1000);
      if (pr < 0) {
        if (errno == EINTR)
          continue;
        dead = 1;
        break;
      }
      if (pr == 0)
        continue;
      if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        dead = 1;
        break;
      }
      char buf[8192];
      ssize_t n = read(kfd, buf, sizeof(buf));
      if (n < 0) {
        if (errno == EINTR || errno == EAGAIN)
          continue;
        dead = 1;
        break;
      }
      if (n == 0)
        continue;
      size_t off = 0;
      while (!dead && off < (size_t)n) {
        ssize_t w = write(tfd, buf + off, (size_t)n - off);
        if (w < 0) {
          if (errno == EINTR)
            continue;
          if (errno == EAGAIN || errno == EWOULDBLOCK)
            break; /* host not reading: drop the rest */
          dead = 1;
          break;
        }
        off += (size_t)w;
      }
    }
    close(kfd);
    close(tfd);
  }
  return 0;
}

#endif /* GOLDFISH_BARE_SHELL */

/* Serve one firmware request: entry is the sysfs directory name (the
 * device, e.g. fda04000.qcom,cpp), fwname is the firmware file name from
 * the uevent (FIRMWARE=).  Returns 0 when the request was completed
 * (served or aborted), -1 to retry later (files not ready yet). */
static int fw_serve(const char *entry, const char *fwname) {
  char dirpath[128], path[176], srcpath[128];
  snprintf(dirpath, sizeof(dirpath), "/sys/class/firmware/%s", entry);
  snprintf(srcpath, sizeof(srcpath), "/lib/firmware/%s", fwname);

  int src = open(srcpath, O_RDONLY | O_CLOEXEC);
  snprintf(path, sizeof(path), "%s/loading", dirpath);
  if (src < 0) {
    /* No such blob: abort fast instead of letting the kernel wait out
     * its 60 s uevent timeout (callers with a direct-filesystem
     * fallback, like the CPP loader, then proceed immediately). */
    int lf = open(path, O_WRONLY | O_CLOEXEC);
    if (lf < 0)
      return -1;
    if (write(lf, "-1", 2) < 0) {
      close(lf);
      return -1;
    }
    close(lf);
    bare_log("fw: %s not in /lib/firmware, aborted %s request", fwname, entry);
    return 0;
  }

  int lf = open(path, O_WRONLY | O_CLOEXEC);
  if (lf < 0) {
    close(src);
    return -1;
  }
  if (write(lf, "1", 1) != 1) {
    bare_log("fw: loading=1 %s: %s", entry, strerror(errno));
    close(lf);
    close(src);
    return -1;
  }
  close(lf);

  snprintf(path, sizeof(path), "%s/data", dirpath);
  int dst = open(path, O_WRONLY | O_CLOEXEC);
  if (dst < 0) {
    bare_log("fw: open data %s: %s", entry, strerror(errno));
    close(src);
    return -1;
  }
  char buf[4096];
  ssize_t n;
  size_t total = 0;
  int bad = 0;
  while ((n = read(src, buf, sizeof(buf))) > 0) {
    ssize_t off = 0;
    while (off < n) {
      ssize_t w = write(dst, buf + off, (size_t)(n - off));
      if (w <= 0) {
        bad = 1;
        break;
      }
      off += w;
    }
    total += (size_t)n;
    if (bad)
      break;
  }
  close(src);
  close(dst);

  snprintf(path, sizeof(path), "%s/loading", dirpath);
  lf = open(path, O_WRONLY | O_CLOEXEC);
  if (lf >= 0) {
    const char *end = bad ? "-1" : "0";
    if (write(lf, end, strlen(end)) < 0)
      bare_log("fw: loading=%s %s: %s", end, entry, strerror(errno));
    close(lf);
  }
  bare_log("fw: served %s -> %s (%zu bytes)%s", fwname, entry, total,
           bad ? " (WRITE FAILED)" : "");
  return bad ? -1 : 0;
}

struct fw_seen {
  char entry[256];
  ino_t ino;
  time_t ctime;
  time_t first_seen;
  int served; /* uevent-served (or aborted by us): never touch again */
};

int bare_fw_main(void) {
  /* Listen for kernel uevents: a firmware request arrives as
   * "add@.../firmware/<device>" with FIRMWARE=<file> in the env, which
   * is the only place the file name is exposed in 3.4 (the sysfs entry
   * is named after the device).  A sysfs poll runs alongside as a
   * safety net: any entry unserved after 2 s is aborted, so a missed
   * uevent degrades to the fast-fail path instead of a 60 s stall. */
  int nl = socket(AF_NETLINK, SOCK_RAW, 15 /* NETLINK_KOBJECT_UEVENT */);
  if (nl >= 0) {
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    sa.nl_groups = 1;
    if (bind(nl, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
      bare_log("fw: netlink bind: %s", strerror(errno));
      close(nl);
      nl = -1;
    }
  } else {
    bare_log("fw: netlink socket: %s (poll-only mode)", strerror(errno));
  }

  struct fw_seen seen[16];
  int nseen = 0;
  bare_log("firmware servant starting (netlink uevents + sysfs scan)");

  for (;;) {
    struct pollfd pfd = {.fd = nl, .events = POLLIN};
    int pr = (nl >= 0) ? poll(&pfd, 1, 100) : 0;
    if (pr > 0 && (pfd.revents & POLLIN)) {
      char buf[2048];
      ssize_t n = recv(nl, buf, sizeof(buf), 0);
      if (n > 0) {
        /* Datagram: "add@<path>\0KEY=VAL\0..." — find FIRMWARE= and
         * the entry name (last component of the devpath). */
        char fwname[96] = "";
        char entry[256] = "";
        const char *devpath = strchr(buf, '@');
        if (devpath && devpath < buf + n) {
          devpath++;
          const char *slash = strrchr(devpath, '/');
          /* devpath is NUL-terminated within the datagram. */
          const char *end = memchr(devpath, '\0', (size_t)(buf + n - devpath));
          if (slash && end && slash < end) {
            size_t ln = (size_t)(end - slash - 1);
            if (ln < sizeof(entry)) {
              memcpy(entry, slash + 1, ln);
              entry[ln] = '\0';
            }
          }
          for (ssize_t off = (ssize_t)(end - buf) + 1; off < n;) {
            const char *kv = buf + off;
            const char *ke = memchr(kv, '\0', (size_t)(n - off));
            if (!ke)
              break;
            if (strncmp(kv, "FIRMWARE=", 9) == 0) {
              size_t ln = (size_t)(ke - (kv + 9));
              if (ln < sizeof(fwname)) {
                memcpy(fwname, kv + 9, ln);
                fwname[ln] = '\0';
              }
            }
            off = (ssize_t)(ke - buf) + 1;
          }
        }
        if (fwname[0] && entry[0]) {
          struct stat st;
          char dp[512];
          snprintf(dp, sizeof(dp), "/sys/class/firmware/%s", entry);
          if (stat(dp, &st) == 0) {
            for (int i = 0; i < nseen; i++) {
              if (strcmp(seen[i].entry, entry) == 0 && seen[i].ino == st.st_ino &&
                  seen[i].ctime == st.st_ctime)
                goto already;
            }
            if (fw_serve(entry, fwname) == 0 && nseen < 16) {
              snprintf(seen[nseen].entry, sizeof(seen[nseen].entry), "%s", entry);
              seen[nseen].ino = st.st_ino;
              seen[nseen].ctime = st.st_ctime;
              seen[nseen].first_seen = time(NULL);
              seen[nseen].served = 1;
              nseen++;
            }
          }
        }
      }
    already:
      ;
    }

    /* Safety-net scan: abort entries nobody served within 2 s. */
    DIR *d = opendir("/sys/class/firmware");
    if (d) {
      struct dirent *e;
      while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
          continue;
        char dirpath[512];
        snprintf(dirpath, sizeof(dirpath), "/sys/class/firmware/%s", e->d_name);
        struct stat st;
        if (stat(dirpath, &st) != 0)
          continue;
        int seenit = -1;
        for (int i = 0; i < nseen; i++) {
          if (strcmp(seen[i].entry, e->d_name) == 0 && seen[i].ino == st.st_ino &&
              seen[i].ctime == st.st_ctime)
            seenit = i;
        }
        if (seenit >= 0) {
          /* Known entry: abort only if still unserved after 2 s. */
          if (!seen[seenit].served && time(NULL) - seen[seenit].first_seen > 2) {
            char path[560];
            snprintf(path, sizeof(path), "%s/loading", dirpath);
            int lf = open(path, O_WRONLY | O_CLOEXEC);
            if (lf >= 0) {
              if (write(lf, "-1", 2) >= 0)
                bare_log("fw: aborting unserved request %s (no uevent seen)", e->d_name);
              close(lf);
              seen[seenit].served = 1;
              seen[seenit].first_seen = time(NULL);
            }
          }
          continue;
        }
        /* First sighting: remember it; the abort above handles ageing. */
        if (nseen < 16) {
          snprintf(seen[nseen].entry, sizeof(seen[nseen].entry), "%s", e->d_name);
          seen[nseen].ino = st.st_ino;
          seen[nseen].ctime = st.st_ctime;
          seen[nseen].first_seen = time(NULL);
          seen[nseen].served = 0;
          nseen++;
        }
      }
      closedir(d);
      int w = 0;
      for (int i = 0; i < nseen; i++) {
        char dirpath[512];
        snprintf(dirpath, sizeof(dirpath), "/sys/class/firmware/%.255s", seen[i].entry);
        struct stat st;
        if (stat(dirpath, &st) == 0 && st.st_ino == seen[i].ino &&
            st.st_ctime == seen[i].ctime) {
          seen[w++] = seen[i];
        }
      }
      nseen = w;
    }
    if (nl < 0)
      usleep(50000);
  }
  return 0;
}

/* ---- kernel cmdline knobs (goldfish_bare.*) ------------------------------
 * goldfish_bare.autostart=1    skip the Vol+ gate (dev/fastboot cycles)
 * goldfish_bare.gate_ms=<n>    Vol+ window in ms (default 3000)
 * goldfish_bare.acm=0          do not bring up the USB ACM serial console
 *                              (dev builds only; see bare_acm_console_init)
 */
static char g_cmdline[512];

static void bare_read_cmdline(void) {
  int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    g_cmdline[0] = '\0';
    return;
  }
  ssize_t n = read(fd, g_cmdline, sizeof(g_cmdline) - 1);
  close(fd);
  g_cmdline[n > 0 ? n : 0] = '\0';
}

static int bare_cmdline_has(const char *key) {
  size_t len = strlen(key);
  const char *p = g_cmdline;
  while ((p = strstr(p, key)) != NULL) {
    int before_ok = (p == g_cmdline || p[-1] == ' ');
    char after = p[len];
    if (before_ok && (after == '\0' || after == ' ' || after == '='))
      return 1;
    p += len;
  }
  return 0;
}

static int bare_cmdline_int(const char *key, int def) {
  char pat[48];
  snprintf(pat, sizeof(pat), "%s=", key);
  const char *p = strstr(g_cmdline, pat);
  if (!p)
    return def;
  return atoi(p + strlen(pat));
}

static int vol_key_down(int fd) {
  unsigned char state[16];
  memset(state, 0, sizeof(state));
  if (ioctl(fd, EVIOCGKEY(sizeof(state)), state) < 0)
    return 0;
  if (KEY_VOLUMEUP / 8 >= (int)sizeof(state))
    return 0;
  return (state[KEY_VOLUMEUP / 8] >> (KEY_VOLUMEUP % 8)) & 1;
}

static int64_t bare_monotonic_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Find the gpio-keys evdev node by name, retrying while inputs are
 * still probing.  The historic hardcoded event2 is only a fallback:
 * mainline enumeration order depends on deferred-probe order, so
 * event2 is not reliably gpio-keys there (the bug behind release
 * boots that ignored a held Vol+ for the whole gate window). */
static int open_gpio_keys(void) {
  for (int i = 0; i < 16; i++) {
    char namepath[96];
    snprintf(namepath, sizeof(namepath),
             "/sys/class/input/event%d/device/name", i);
    FILE *f = fopen(namepath, "r");
    if (!f)
      continue;
    char name[64] = {0};
    int hit = (fscanf(f, "%63s", name) == 1 && strstr(name, "gpio-keys"));
    fclose(f);
    if (!hit)
      continue;
    char path[64];
    snprintf(path, sizeof(path), "/dev/input/event%d", i);
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
      bare_log("gate: gpio-keys at %s", path);
      return fd;
    }
  }
  return open("/dev/input/event2", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

/* Vol+ start gate (init-stub semantics): hold Vol+ during the 3 s window
 * to start goldfish; otherwise request POWER_OFF (never reboot into the
 * boot partition).  Counting starts here, at PID 1 setup just after
 * proc/sysfs/devtmpfs mounts and the cmdline read (before the fb0 wait and
 * app startup); on Nexus 5 7.3 that is ~3.5 s after kernel start and ~0.9 s
 * after the lm3630 backlight-probe intensity change, which is the visible
 * boot cue.  Counting ends immediately when Vol+ is seen held/pressed or at
 * the 3 s deadline; the by-name lookup and periodic EVIOCGKEY re-check catch
 * a key held before the fd is open.  On timeout the release wipe kernel
 * intercepts POWER_OFF, writes the RAM wipe marker, warm-reboots into the
 * recovery wipe image, wipes/verifies, blinks the LED and powers off; it
 * does not restart the boot partition, so a missed gate cannot boot-loop
 * when the signer is installed to both boot and recovery (an uninitiated
 * plain boot looks like a clean power-off, not the signer).  Dev autostart
 * skips this gate; goldfish_bare.gate_ms overrides the default 3000 ms for
 * diagnostics.  Fail-open if no key device appears within the window so the
 * phone never wedges. */
static void bare_gate_power_off(void) {
  bare_log("gate: requesting poweroff (boot-loop safe)");
  bare_fb_clear();
  sync();
  for (;;) {
    if (syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                LINUX_REBOOT_CMD_POWER_OFF, NULL) == 0)
      break;
    bare_log("gate: poweroff failed: %s; retrying", strerror(errno));
    sleep(1);
  }
  for (;;)
    pause();
}

static void bare_vol_gate(void) {
  if (bare_cmdline_has("goldfish_bare.autostart")) {
    bare_log("gate skipped (goldfish_bare.autostart); starting goldfish");
    return;
  }
  int window_ms = bare_cmdline_int("goldfish_bare.gate_ms", 3000);
  bare_log("gate: hold Vol+ within %d ms to start goldfish (else power off)", window_ms);
  int fd = -1;
  int saw_device = 0;
  int started = 0;
  int64_t deadline = bare_monotonic_ms() + window_ms;
  while (!started && bare_monotonic_ms() < deadline) {
    if (fd < 0) {
      fd = open_gpio_keys();
      if (fd >= 0)
        saw_device = 1;
      else {
        usleep(100 * 1000);
        continue;
      }
    }
    /* Held-key state catches presses that happened before this fd
     * was opened; re-checked every iteration, not just once. */
    if (vol_key_down(fd)) {
      started = 1;
      break;
    }
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    if (poll(&pfd, 1, 100) > 0 && (pfd.revents & (POLLIN | POLLERR | POLLHUP))) {
      struct input_event ev;
      ssize_t n;
      while ((n = read(fd, &ev, sizeof(ev))) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_KEY && ev.code == KEY_VOLUMEUP && ev.value != 0)
          started = 1;
      }
      if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        close(fd);
        fd = -1;
      }
    }
  }
  if (fd >= 0)
    close(fd);
  if (started) {
    bare_log("gate: Vol+ detected; starting goldfish");
    return;
  }
  if (!saw_device) {
    bare_log("gate: no gpio-keys device within %d ms; starting goldfish anyway", window_ms);
    return;
  }
  bare_log("gate: no Vol+ within %d ms; powering off", window_ms);
  bare_gate_power_off();
  bare_log("gate: poweroff returned unexpectedly; starting goldfish anyway");
}

int bare_init_setup(void) {
  if (getpid() != 1)
    return 0;

  bare_log("PID 1 setup starting (no userspace; goldfish mounts everything itself)");

  /* Auto-reap children: as PID 1 we inherit every orphan (camd child,
   * shell).  SIG_IGN for SIGCHLD makes the kernel reap them for us;
   * kern_camera_launch()'s waitpid() tolerates the resulting ECHILD. */
  signal(SIGCHLD, SIG_IGN);

  mkdir("/proc", 0755);
  mkdir("/sys", 0755);
  mkdir("/dev", 0755);
  bare_mount("proc", "/proc", "proc");
  bare_mount("sysfs", "/sys", "sysfs");
  bare_mount("devtmpfs", "/dev", "devtmpfs");

  /* Entropy source: the stub prefers /dev/hw_random (3.4 msm_rng),
   * then /dev/hwrng (6.16/7.3 qcom,prng), then /dev/urandom.
   * The Dec-2026 bring-up unlink of /dev/hwrng (dead misc node,
   * ENODEV reads, hard abort) is gone: the 6.16/7.3 kernel now
   * registers a working hwrng (hwrng_support=true, block enabled
   * at probe, clock on reads; CRNG seeds in ~3 s). Verified under
   * PID1 on 6.16/7.3: node present after devtmpfs mount and
   * readable (bare shell `status`/`sh` dd test). */

  mkdir("/tmp", 0755);
  mkdir("/tmp/goldfish", 0700);
  /* Vol+ gate early: serial is not up yet, but input is (devtmpfs just
   * mounted; the gate retries the by-name lookup while keys probe).
   * Running it here, before the fb0 wait (up to 30 s when display
   * registration lags), keeps the 3 s window anchored to PID 1 boot setup
   * and catches a Vol+ held from power-on instead of losing time during
   * setup work. */
  bare_read_cmdline();
  bare_vol_gate();
#ifdef GOLDFISH_BARE_SHELL
  /* debugfs: clock/regulator state for the serial shell (e.g. proving
   * the modem Q6 clocks stay gated in bare boots).  Dev/shell builds
   * only; release builds never mount it (the kernel keeps
   * CONFIG_DEBUG_FS either way). */
  mkdir("/sys/kernel/debug", 0755);
  bare_mount("debugfs", "/sys/kernel/debug", "debugfs");
#endif

  /* The BSP opens /dev/graphics/fb0 (a ueventd symlink under TWRP);
   * devtmpfs provides /dev/fb0.  Bridge the path here.  On 6.16/7.3
   * the DRM/fbdev probe is deferred and /dev/fb0 can appear ~0.5 s
   * after PID1 setup starts (observed on 6.16: check at 2.47 s,
   * fb0 registered ~2.9 s), so wait briefly for the node.  On 3.4
   * it already exists and the loop exits immediately. */
  mkdir("/dev/graphics", 0755);
  struct stat st;
  /* fbdev registration is deferred-probe work: observed >10 s on 7.3
   * (node MISSING, LVGL then never opens fb0 and the bootloader logo
   * stays forever).  Wait up to 30 s; the BSP also retries lazily. */
  for (int i = 0; i < 300 && stat("/dev/fb0", &st) != 0; i++)
    usleep(100000);
  if (stat("/dev/fb0", &st) == 0) {
    if (symlink("/dev/fb0", "/dev/graphics/fb0") != 0 && errno != EEXIST)
      bare_log("fb0 symlink: %s", strerror(errno));
    else
      bare_log("fb0: /dev/graphics/fb0 -> /dev/fb0 ready");
  } else {
    bare_log("fb0 node MISSING after devtmpfs mount");
  }

  /* Clear the stale splash frame before anything draws: the panel
   * shows the previous run's last frame until LVGL's first commit.
   * The BCB is intentionally left untouched (release performs no flash
   * writes; stale BCB state is bootloader/provisioning concern). */
  bare_fb_clear();

  /* camd (in-process child) publishes frames through /tmp/goldfish/frame and
   * keeps state files and its log ring in /tmp/goldfish (ramdisk: no ongoing
   * flash writes); it only ever mkdir()s that one level, so /tmp itself
   * must exist. */
  mkdir("/tmp", 0755);
  mkdir("/tmp/goldfish", 0700);

  /* Fork the firmware servant NOW too (must be running before camd
   * requests the CPP blob, ~1 s after the camera child execs). */
  pid_t fw = fork();
  if (fw == 0) {
    bare_fw_main();
    _exit(127);
  } else if (fw < 0) {
    bare_log("fw servant fork failed: %s", strerror(errno));
  } else {
    bare_log("firmware servant forked (pid %d)", (int)fw);
  }

#ifdef GOLDFISH_BARE_SHELL
  /* Fork per-transport serial shells NOW, while goldfish is still
   * single-threaded (forking the multi-threaded LVGL process later
   * would be unsafe).  SIGCHLD is reset to default around the forks
   * so the supervisor can waitpid()/respawn them; restored below. */
  signal(SIGCHLD, SIG_DFL);
  bare_shell_spawn_one(0); /* uart */
  bare_shell_spawn_one(1); /* acm (ttyGS0) */
  pid_t xf = fork();
  if (xf == 0) {
    bare_xfer_main();
    _exit(127);
  } else if (xf < 0) {
    bare_log("xfer fork failed: %s", strerror(errno));
  } else {
    bare_log("xfer servant forked (pid %d)", (int)xf);
  }
  pid_t lg = fork();
  if (lg == 0) {
    bare_acmlog_main();
    _exit(127);
  } else if (lg < 0) {
    bare_log("acmlog fork failed: %s", strerror(errno));
  } else {
    bare_log("acmlog servant forked (pid %d)", (int)lg);
  }
  signal(SIGCHLD, SIG_IGN);
#else
  bare_log("serial shell disabled (release build)");
#endif

  bare_log("PID 1 setup done; starting goldfish");
  return 0;
}

/* Fork one per-transport shell child from PID 1 (setup or supervisor
 * respawn).  Stores the pid in supervisor_shell_pids[idx].  Defined
 * outside the GOLDFISH_BARE_SHELL block (supervisor references it in all
 * bare builds); without a shell it is a no-op returning -1. */
static pid_t bare_shell_spawn_one(int idx) {
#ifdef GOLDFISH_BARE_SHELL
  pid_t pid = fork();
  if (pid == 0) {
    bare_shell_one(supervisor_shell_kinds[idx]);
    _exit(127);
  }
  if (pid < 0)
    bare_log("shell (%s) fork failed: %s", supervisor_shell_kinds[idx],
             strerror(errno));
  else
    bare_log("serial shell (%s) forked (pid %d)",
             supervisor_shell_kinds[idx], (int)pid);
  supervisor_shell_pids[idx] = pid;
  return pid;
#else
  (void)idx;
  return -1;
#endif
}

/* Fast notification-LED blink for the wipe power-off, started by the
 * PID 1 supervisor only (never by the app): the supervisor calls this
 * after the app child's death is confirmed (reaped, grace expired),
 * right before POWER_OFF.  On wipe kernels the LPG pattern is
 * autonomous in the PMIC, so it keeps blinking through the warm
 * reboot into the wipe boot until the LPG driver reprobes there.
 * 200/200 ms so the power-off rarely lands in the LED-off phase.
 * Wipe-enabled (release) builds only; dev images power off silently.
 * Self-contained sysfs writes -- portable to kern's supervisor as-is.
 * Best-effort: silent if the LED node is absent. */
#ifndef GOLDFISH_BARE_SHELL
static void bare_led_wipe_pattern(void) {
  static const struct {
    const char *name;
    const char *val;
  } steps[] = {
      {"multi_intensity", "255 255 255\n"},
      {"brightness", "255\n"},
      {"trigger", "timer\n"},
      {"delay_on", "200\n"},
      {"delay_off", "200\n"},
  };
  int ok = 0;
  for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/leds/rgb:status/%s", steps[i].name);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
      continue;
    ssize_t noz = write(fd, steps[i].val, strlen(steps[i].val));
    (void)noz;
    close(fd);
    ok = 1;
  }
  bare_log("wipe led pattern %s", ok ? "set (rgb:status timer 200/200)" : "unavailable");
}
#endif /* !GOLDFISH_BARE_SHELL */

int bare_supervisor_start(void) {
  if (getpid() != 1)
    return -1;

  pid_t pid = fork();
  if (pid < 0) {
    bare_log("supervisor fork failed: %s; goldfish stays PID 1", strerror(errno));
    return -1;
  }
  if (pid == 0) {
    /* App child: separate address space (COW from here on), no secrets
     * exist yet.  Returning continues normal goldfish startup. */
    supervisor_child = 1;
    return 0;
  }

  /* PID 1 supervisor: never returns.  Reap the goldfish child ourselves. */
  bare_log("supervisor: goldfish forked (pid %d)", (int)pid);
  signal(SIGCHLD, SIG_DFL);

  int status = -1;
  for (;;) {
    int st;
    pid_t w = waitpid(-1, &st, WNOHANG);
    if (w == pid) {
      status = st;
      break;
    }
    if (w > 0) {
      /* A shell child exited: respawn it while goldfish is alive. */
      for (int i = 0; i < 2; i++) {
        if (w == supervisor_shell_pids[i]) {
          bare_log("supervisor: shell (%s pid %d) exited; respawning",
                   supervisor_shell_kinds[i], (int)w);
          usleep(200 * 1000);
          bare_shell_spawn_one(i);
        }
      }
      continue;
    }
    if (w < 0 && errno == EINTR)
      continue;
    if (w < 0 && errno == ECHILD) {
      /* The app may have been reaped in the tiny window before SIGCHLD was
       * reset from SIG_IGN; treat a no-children state as goldfish gone. */
      bare_log("supervisor: no children left; goldfish gone");
      break;
    }
    usleep(100 * 1000);
  }
  if (status >= 0 && WIFSIGNALED(status))
    bare_log("supervisor: goldfish died on signal %d; shutting down",
             WTERMSIG(status));
  else if (status >= 0 && WIFEXITED(status))
    bare_log("supervisor: goldfish exited (status %d); shutting down",
             WEXITSTATUS(status));
  else
    bare_log("supervisor: goldfish gone; shutting down");

  /* Stop and reap every remaining process of ours (in-process camd
   * child, dev shell, firmware servant, orphaned sub-shells) so their
   * pages are freed through INIT_ON_FREE too. */
  kill(-1, SIGTERM);
  usleep(150 * 1000);
  kill(-1, SIGKILL);
  for (int i = 0; i < 50; i++) {
    while (waitpid(-1, NULL, WNOHANG) > 0)
      ;
    usleep(10 * 1000);
  }

  /* User pages/slab objects were zeroed synchronously during the exit
   * paths; this grace window lets RCU/workqueue-deferred frees (task
   * structs, files, page-table pages, kernel stacks) complete and be
   * zeroed before the warm reset. */
  usleep(500 * 1000);
  sync();

  bare_log("supervisor: requesting poweroff (wipe reboot)");
#ifndef GOLDFISH_BARE_SHELL
  /* Wipe enabled (release): app death is confirmed above (child
   * reaped, remaining children killed, grace expired) -- start the
   * LED pattern that carries through the wipe boot. */
  bare_led_wipe_pattern();
#endif
  for (;;) {
    if (syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                LINUX_REBOOT_CMD_POWER_OFF, NULL) == 0)
      break;
    bare_log("supervisor: poweroff failed: %s; retrying", strerror(errno));
    sleep(1);
  }
  for (;;)
    pause();
}

void bare_supervisor_poweroff_if_child(void) {
  if (!supervisor_child)
    return;
  bare_log("poweroff: exiting goldfish child for PID 1 supervisor");
  _exit(0);
}

#endif /* GOLDFISH_BARE_INIT */
