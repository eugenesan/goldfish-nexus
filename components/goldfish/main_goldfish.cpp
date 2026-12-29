// goldfish-nexus: Linux/ARM entry point for the Nexus 5 port.
//
// `--camd` runs the in-process camera daemon child (same binary re-exec'd by
// kern_camera_launch()).  Otherwise: PID 1 bare init + supervisor (when PID 1),
// wipe arming, BSP display start, Goldfish ui_build(), and the LVGL timer loop
// with physical power-button polling:
//   short press <400 ms -> ui_power_button_short() (screensaver fast-forward)
//   long press >=400 ms -> ui_power_button_long() (PowerOff page)
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bsp/esp-bsp.h"
#include "crypto_utils.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "ui.h"

#ifdef KERN_CAMERA_IN_PROCESS
#include "kern_camera.h"
#endif
#ifdef GOLDFISH_BARE_INIT
#include "bare_init.h"
#endif

#ifdef GOLDFISH_BARE_SHELL
int goldfish_selftest(int argc, char **argv);
static int ui_cmd_fd = -1;
static char ui_cmd_line[256];
static size_t ui_cmd_len;

static void ui_result(const char *fmt, ...) {
  char buf[128];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  int fd = open("/tmp/goldfish/ui_out", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                0600);
  if (fd >= 0) {
    ssize_t unused = write(fd, buf, strlen(buf));
    (void)unused;
    close(fd);
  }
}

static void ui_cmd_run(char *line) {
  lv_display_trigger_activity(nullptr);   // scripted commands count as user activity
  char *save = nullptr;
  char *cmd = strtok_r(line, " \t\r\n", &save);
  if (!cmd)
    return;
  char *arg = strtok_r(nullptr, " \t\r\n", &save);
  int rc = 0;
  if (strcmp(cmd, "screen") == 0) {
    ui_result("screen=%d saver=%d\n", (int)ui_current(),
              ui_screensaver_active() ? 1 : 0);
    return;
  }
  if (strcmp(cmd, "goto") == 0 && arg) {
    ui_goto((UiScreen)atoi(arg));
  } else if (strcmp(cmd, "short") == 0) {
    ui_power_button_short();
  } else if (strcmp(cmd, "long") == 0) {
    ui_power_button_long();
  } else if (strcmp(cmd, "confirm") == 0) {
    ui_confirm(arg && atoi(arg) != 0);
  } else if (strcmp(cmd, "nextout") == 0) {
    ui_next_output();
  } else if (strcmp(cmd, "sign") == 0) {
    rc = ui_swipe_sign() ? 1 : 0;
  } else if (strcmp(cmd, "sk_hub_begin") == 0) {
    ui_sk_hub_begin();
  } else if (strcmp(cmd, "sk_hub_identify") == 0) {
    ui_sk_hub_identify();
  } else if (strcmp(cmd, "sk_hub_info") == 0) {
    ui_sk_hub_info();
  } else if (strcmp(cmd, "sk_hub_list") == 0) {
    ui_sk_hub_list();
  } else if (strcmp(cmd, "sk_hub_setup") == 0) {
    ui_sk_hub_setup();
  } else if (strcmp(cmd, "sk_hub_change_pin") == 0) {
    ui_sk_hub_change_pin();
  } else if (strcmp(cmd, "sk_hub_reset") == 0) {
    ui_sk_hub_reset();
  } else if (strcmp(cmd, "sk_begin_new") == 0) {
    ui_sk_begin_new();
  } else if (strcmp(cmd, "sk_begin_load") == 0) {
    ui_sk_begin_load();
  } else if (strcmp(cmd, "sk_begin_save") == 0) {
    ui_sk_begin_save();
  } else if (strcmp(cmd, "backup_options") == 0) {
    ui_backup_options();
  } else if (strcmp(cmd, "backup_loaded") == 0) {
    ui_backup_loaded();
  } else if (strcmp(cmd, "pin") == 0 && arg) {
    for (const char *p = arg; *p; p++)
      ui_sk_pin_key(*p - '0');
    ui_sk_pin_ok();
  } else if (strcmp(cmd, "sk_send_pin") == 0) {
    ui_sk_card_confirm();
  } else if (strcmp(cmd, "sk_cancel") == 0) {
    ui_sk_cancel();
  } else if (strcmp(cmd, "label") == 0 && arg) {
    ui_sk_label_ok(strcmp(arg, "default") == 0 ? nullptr : arg);
  } else if (strcmp(cmd, "screensaver") == 0) {
    ui_screensaver(arg && atoi(arg) != 0);
  } else if (strcmp(cmd, "scanstats") == 0) {
#ifdef GOLDFISH_NEXUS_TARGET
    char b[128];
    ui_dev_scan_stats(b, sizeof(b));
    ui_result("%s\n", b);
#endif
    return;
  } else if (strcmp(cmd, "preview") == 0 && arg) {
#ifdef GOLDFISH_NEXUS_TARGET
    ui_dev_set_preview_ms((unsigned)atoi(arg));
#endif
    return;
  } else if (strcmp(cmd, "scroll") == 0 && arg) {
    ui_dev_scroll(atoi(arg));
  } else if (strcmp(cmd, "seed_entry") == 0 && arg) {
    int method = atoi(arg);
    int words = save ? atoi(save) : 24;
    ui_seed_entry((UiScreen)method, words);
  } else {
    ui_result("err=unknown\n");
    return;
  }
  ui_result("ok=%d screen=%d saver=%d\n", rc, (int)ui_current(),
            ui_screensaver_active() ? 1 : 0);
}

static void ui_cmd_poll(void) {
  if (ui_cmd_fd < 0)
    return;
  char buf[128];
  for (;;) {
    ssize_t n = read(ui_cmd_fd, buf, sizeof(buf));
    if (n <= 0)
      break;
    for (ssize_t i = 0; i < n; i++) {
      char c = buf[i];
      if (c == '\n' || c == '\r') {
        if (ui_cmd_len) {
          ui_cmd_line[ui_cmd_len] = 0;
          ui_cmd_len = 0;
          if (bsp_display_lock(0)) {
            ui_cmd_run(ui_cmd_line);
            bsp_display_unlock();
          }
        }
      } else if (ui_cmd_len + 1 < sizeof(ui_cmd_line)) {
        ui_cmd_line[ui_cmd_len++] = c;
      }
    }
  }
}
#endif

static int open_input_by_name(const char *substr, const char *fallback) {
  for (int i = 0; i < 16; i++) {
    char namepath[96];
    snprintf(namepath, sizeof(namepath),
             "/sys/class/input/event%d/device/name", i);
    FILE *f = fopen(namepath, "r");
    if (!f)
      continue;
    char name[64] = {0};
    int hit = (fscanf(f, "%63s", name) == 1 && strstr(name, substr));
    fclose(f);
    if (!hit)
      continue;
    char path[64];
    snprintf(path, sizeof(path), "/dev/input/event%d", i);
    return open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  }
  return open(fallback, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

static int64_t monotonic_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Arm the kernel RAM-wipe dead man's switch.  Called only after the Vol+
 * gate succeeded (bare_init_setup returns only when the gate started the
 * app).  Best-effort: absent on no-wipe kernels. */
static bool g_wipe_arm_failed;
bool wipe_arm_failed(void) { return g_wipe_arm_failed; }

static void wipe_arm(void) {
  /* Release builds must have the wipe code armed; dev kernels
   * intentionally lack the poweroff-wipe sysfs node (no-wipe dev
   * kernel), so only release reports failure. */
  FILE *f = fopen("/sys/kernel/wipe/arm", "w");
  bool ok = false;
  if (f) {
    ok = fputc('1', f) == '1';
    if (fclose(f) != 0)
      ok = false;
  }
  if (!ok) {
#ifndef GOLDFISH_BARE_SHELL
    g_wipe_arm_failed = true;
#endif
    int k = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (k >= 0) {
      const char *m = "<3>goldfish: WARNING: RAM wipe arming failed\n";
      ssize_t noz = write(k, m, strlen(m));
      (void)noz;
      close(k);
    }
  }
}

static bool sha256_startup_selftest(void) {
  static const unsigned char want[32] = {
      0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
      0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
      0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
      0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
  unsigned char got[32];
  if (crypto_sha256((const uint8_t *)"abc", 3, got) != CRYPTO_OK)
    return false;
  return memcmp(got, want, sizeof(got)) == 0;
}

int main(int argc, char **argv) {
#ifdef KERN_CAMERA_IN_PROCESS
  if (argc > 1 && strcmp(argv[1], "--camd") == 0)
    return kern_camera_run_child();
#endif
#ifdef GOLDFISH_BARE_SHELL
  if (argc > 1 && strcmp(argv[1], "--selftest") == 0)
    return goldfish_selftest(argc - 2, argv + 2);
#endif

  umask(077);
  (void)mlockall(MCL_CURRENT | MCL_FUTURE);
  (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
  signal(SIGPIPE, SIG_IGN);

#ifdef GOLDFISH_BARE_INIT
  if (getpid() == 1) {
    bare_init_setup();
    (void)bare_supervisor_start();
  }
#endif
  if (!sha256_startup_selftest()) {
    int k = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (k >= 0) {
      const char *m = "<2>goldfish: SHA-256 self-test FAILED; refusing to start\n";
      ssize_t noz = write(k, m, strlen(m));
      (void)noz;
      close(k);
    }
    return 1;
  }
  wipe_arm();
  mkdir("/tmp/goldfish", 0700);
#ifdef GOLDFISH_BARE_SHELL
  unlink("/tmp/goldfish/ui_cmd");
  if (mkfifo("/tmp/goldfish/ui_cmd", 0600) == 0)
    ui_cmd_fd = open("/tmp/goldfish/ui_cmd", O_RDWR | O_NONBLOCK | O_CLOEXEC);
#endif

  (void)bsp_display_start();
  if (bsp_display_lock(0)) {
    ui_build();
    bsp_display_unlock();
  }

  int power_fd = open_input_by_name("pm8941_pwrkey", "/dev/input/event0");
  bool pwr_down = false;
  int64_t pwr_down_ms = 0;
  bool pwr_long_fired = false;

  for (;;) {
    if (power_fd >= 0) {
      struct input_event ev;
      while (read(power_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type != EV_KEY || ev.code != KEY_POWER)
          continue;
        if (ev.value == 1) {
          pwr_down = true;
          pwr_down_ms = monotonic_ms();
          pwr_long_fired = false;
        } else if (ev.value == 0 && pwr_down) {
          int64_t dur = monotonic_ms() - pwr_down_ms;
          pwr_down = false;
          if (!pwr_long_fired && dur < 400) {
            if (bsp_display_lock(0)) {
              ui_power_button_short();
              bsp_display_unlock();
            }
          }
        }
      }
    }

    uint32_t wait = 10;
    if (bsp_display_lock(0)) {
      wait = lv_timer_handler();
      bsp_display_unlock();
    }
    if (wait < 10)
      wait = 10;
    else if (wait > 33)
      wait = 33;

    if (pwr_down && !pwr_long_fired &&
        monotonic_ms() - pwr_down_ms >= 400) {
      pwr_long_fired = true;
      if (bsp_display_lock(0)) {
        ui_power_button_long();
        bsp_display_unlock();
      }
      wait = 10;
    }

    struct pollfd pfds[2];
    nfds_t npfd = 0;
    if (power_fd >= 0)
      pfds[npfd++] = (struct pollfd){.fd = power_fd, .events = POLLIN};
#ifdef GOLDFISH_BARE_SHELL
    if (ui_cmd_fd >= 0)
      pfds[npfd++] = (struct pollfd){.fd = ui_cmd_fd, .events = POLLIN};
#endif
    if (npfd) {
      poll(pfds, npfd, (int)wait);
#ifdef GOLDFISH_BARE_SHELL
      ui_cmd_poll();
#endif
    } else {
      usleep(wait * 1000);
    }
  }
}
