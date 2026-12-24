/*
 * BSP for the LG Nexus 5 (hammerhead).
 *
 * Display: /dev/graphics/fb0, 1080x1920, 32 bpp, stride 4352.  The
 * goldfish-nexus Phase 1 fast path renders Goldfish's 240x320 logical UI
 * into an offscreen 240x320 XRGB8888 buffer and scales it into fb0; the
 * MSM panel additionally needs MSMFB_DISPLAY_COMMIT (and FBIOPAN_DISPLAY
 * when the buffer changes).
 *
 * Touch/keys: custom pointer mapping on event1 (Synaptics, mapped to the
 * centred 3x canvas -> 240x320 logical screen) and LVGL evdev keypad on
 * event2 (gpio-keys).
 * Power: sysfs battery/charger, lm3630 backlight, reboot(2) for poweroff.
 * Borrowed from kern-nexus components/nexus5/bsp_nexus5.c (see
 * docs/provenance.md); display creation/flush adapted for Goldfish.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#include "bsp/esp-bsp.h"
#include "bsp/pmic.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#ifdef GOLDFISH_BARE_INIT
#include "bare_init.h"
#endif

#if LV_USE_EVDEV
#include "src/drivers/evdev/lv_evdev.h"
#endif

#define FB_NODE "/dev/graphics/fb0"
#define TOUCH_NODE "/dev/input/event1"
#define KEY_NODE "/dev/input/event2"
#define BACKLIGHT "/sys/class/backlight/lm3630/brightness"
#define BACKLIGHT_MAX "/sys/class/backlight/lm3630/max_brightness"

#ifndef MSMFB_IOCTL_MAGIC
#define MSMFB_IOCTL_MAGIC 'm'
#endif
struct mdp_display_commit {
  uint32_t flags;
  uint32_t wait_for_finish;
  struct fb_var_screeninfo var;
};
#define MSMFB_DISPLAY_COMMIT \
  _IOW(MSMFB_IOCTL_MAGIC, 164, struct mdp_display_commit)

static pthread_mutex_t s_lvgl_mutex;
static pthread_once_t s_lvgl_once = PTHREAD_ONCE_INIT;
static lv_display_t *s_display;
static int s_fb_fd = -1;
static void *s_fb_map;
static size_t s_fb_size;
static uint32_t s_fb_stride;
static uint32_t s_fb_w, s_fb_h;
/* Set when MSMFB_DISPLAY_COMMIT proves unsupported (6.16/7.3 fbdev
 * emulation): no mdss pipe-format quirk, so flush needs no R/B swap. */
static int s_msmfb_gone;

static void init_mutex(void) {
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&s_lvgl_mutex, &attr);
  pthread_mutexattr_destroy(&attr);
}

static int read_int_file(const char *path, int fallback) {
  FILE *f = fopen(path, "r");
  int value = fallback;
  if (f) {
    if (fscanf(f, "%d", &value) != 1)
      value = fallback;
    fclose(f);
  }
  return value;
}

static void write_int_file(const char *path, int value) {
  FILE *f = fopen(path, "w");
  if (f) {
    fprintf(f, "%d", value);
    fclose(f);
  }
}

/* Mainline-kernel fallbacks (no-ops on the 3.4 kernel, where the
 * historic paths/names win because they are tried first): device
 * nodes and sysfs names differ between 3.4 and 6.16/7.3. */
static const char *find_input_node(const char *name_substr,
                                   const char *fallback) {
  static char pathbuf[64];
  for (int i = 0; i < 16; i++) {
    char namepath[96];
    snprintf(namepath, sizeof(namepath),
             "/sys/class/input/event%d/device/name", i);
    FILE *f = fopen(namepath, "r");
    if (!f)
      continue;
    char name[64] = {0};
    if (fscanf(f, "%63s", name) == 1 && strstr(name, name_substr)) {
      fclose(f);
      snprintf(pathbuf, sizeof(pathbuf), "/dev/input/event%d", i);
      return pathbuf;
    }
    fclose(f);
  }
  return fallback;
}

static const char *backlight_file(const char *leaf, char *buf, size_t len) {
  static const char *dirs[] = {"/sys/class/backlight/lm3630",
                               "/sys/class/backlight/lcd-backlight",
                               "/sys/class/leds/lcd-backlight", NULL};
  for (int i = 0; dirs[i]; i++) {
    snprintf(buf, len, "%s/%s", dirs[i], leaf);
    if (access(buf, F_OK) == 0)
      return buf;
  }
  return NULL;
}

static int open_fb(void) {
  if (s_fb_fd >= 0)
    return 0;
  s_fb_fd = open(FB_NODE, O_RDWR);
  if (s_fb_fd < 0)
    return -1;
  struct fb_fix_screeninfo fix;
  struct fb_var_screeninfo var;
  if (ioctl(s_fb_fd, FBIOGET_VSCREENINFO, &var) == 0) {
    s_fb_w = var.xres;
    s_fb_h = var.yres;
  }
  if (ioctl(s_fb_fd, FBIOGET_FSCREENINFO, &fix) == 0) {
    s_fb_stride = fix.line_length;
    s_fb_size = fix.smem_len ? fix.smem_len : (size_t)fix.line_length * 1920;
    /* Keep the fd even if our private mapping fails: the panel commit
     * only needs the fd, and LVGL maps the framebuffer itself. */
    s_fb_map = mmap(NULL, s_fb_size, PROT_READ | PROT_WRITE, MAP_SHARED,
                    s_fb_fd, 0);
    if (s_fb_map == MAP_FAILED)
      s_fb_map = NULL;
  }
  return 0;
}

static void panel_commit(void);

/* LVGL renders inside lv_timer_handler(), which does not call the BSP's
 * lock/unlock pair.  Commit once after each completed render, not on a
 * timer: MSMFB_DISPLAY_COMMIT waits for pending commits, so a 16 ms timer
 * can block the LVGL thread behind the display driver.  The commit is
 * also what latches the newly rendered frame: this fb driver does not
 * scan out direct-mode writes until a commit lands (removing it leaves
 * the panel showing the init-cleared page forever). */
static void display_render_ready_cb(lv_event_t *event) {
  (void)event;
  panel_commit();
}

static void panel_commit(void) {
  if (s_fb_fd < 0 && open_fb() != 0)
    return; /* fb0 not registered yet (deferred probe); retry next frame */
  struct mdp_display_commit dc;
  struct fb_var_screeninfo var;
  if (ioctl(s_fb_fd, FBIOGET_VSCREENINFO, &var) < 0)
    return;
  /* The panel has 1920 rows of visible area and two virtual pages.  LVGL
   * draws at memory offset 0, so always commit page 0; trusting the live
   * yoffset lets the driver/pager leave it at 1920, which shows the empty
   * second page and a backlit black screen. */
  var.yoffset = 0;
  memset(&dc, 0, sizeof(dc));
  dc.var = var;
  dc.var.xoffset = 0;
  dc.var.yoffset = 0;
  dc.var.xres = var.xres;
  dc.var.yres = var.yres;
  /* Mainline fbdev emulation has no MSMFB ioctls: once the commit
   * ioctl proves unsupported, skip it and rely on FBIOPAN_DISPLAY
   * below (already issued unconditionally). */
  int crc = 0;
  if (!s_msmfb_gone) {
    crc = ioctl(s_fb_fd, MSMFB_DISPLAY_COMMIT, &dc);
  }
  if (crc < 0 && !s_msmfb_gone) {
    /* Transient failure (e.g. pp_done timeout while the DSI panel is
     * still coming up on 7.3: first commit can race panel readiness,
     * and early failures can even surface as ENOTTY/EINVAL before the
     * panel/host is ready).  Restore blank/LED once (Krux fbcommit
     * sequence), then retry: up to ~10 s for transient errors (the
     * login screen is static, so without this the bootloader splash
     * would stay forever), but only ~1 s for ENOTTY/EOPNOTSUPP/
     * ENOSYS, which on the mainline fbdev emulation are permanent
     * "unsupported" answers — retrying those for 10 s on the first
     * commit delayed the first frame by that long on every
     * 6.16/7.3 boot.  Only latch MSMFB gone if the final error is
     * still ENOTTY/EOPNOTSUPP after all retries. */
    static int recovering;
    int first_errno = errno;
    int max_retries = (first_errno == ENOTTY || first_errno == EOPNOTSUPP ||
                       first_errno == ENOSYS)
                          ? 10
                          : 100;
    if (!recovering) {
      recovering = 1;
      write_int_file("/sys/class/graphics/fb0/blank", 0);
      write_int_file("/sys/class/leds/lcd-backlight/brightness", 255);
    }
    for (int i = 0; i < max_retries && crc < 0; i++) {
      usleep(100 * 1000);
      crc = ioctl(s_fb_fd, MSMFB_DISPLAY_COMMIT, &dc);
    }
    if (crc < 0 && (errno == ENOTTY || errno == EOPNOTSUPP))
      s_msmfb_gone = 1;
    if (crc == 0)
      recovering = 0;
  }
  int prc = ioctl(s_fb_fd, FBIOPAN_DISPLAY, &var);
  static int logged;
  if (!logged || crc < 0 || prc < 0) {
    int k = open("/dev/kmsg", O_WRONLY);
    if (k >= 0) {
      dprintf(k, "goldfish-nexus: commit rc=%d/%d errno=%d yoff=%u xres=%u yres=%u\n",
              crc, prc, crc < 0 ? errno : 0, var.yoffset, var.xres, var.yres);
      close(k);
    }
    logged = 1;
  }
}

/* ---------- lvgl_port API ---------- */

esp_err_t lvgl_port_init(const lvgl_port_cfg_t *cfg) {
  (void)cfg;
  pthread_once(&s_lvgl_once, init_mutex);
  return ESP_OK;
}

esp_err_t lvgl_port_deinit(void) { return ESP_OK; }

bool lvgl_port_lock(uint32_t timeout_ms) {
  pthread_once(&s_lvgl_once, init_mutex);
  if (timeout_ms == 0)
    return pthread_mutex_lock(&s_lvgl_mutex) == 0;
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_sec += (long)(timeout_ms / 1000);
  ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
  if (ts.tv_nsec >= 1000000000L) {
    ts.tv_sec++;
    ts.tv_nsec -= 1000000000L;
  }
  return pthread_mutex_timedlock(&s_lvgl_mutex, &ts) == 0;
}

void lvgl_port_unlock(void) { pthread_mutex_unlock(&s_lvgl_mutex); }

void lvgl_port_flush_ready(lv_display_t *disp) { (void)disp; }

/* ---------- display ---------- */

/* The MDP pipe reads framebuffer memory as RGBA8888 (first byte =
 * red), while LVGL renders XRGB8888 (first byte = blue): without
 * conversion every R!=B color swaps on the panel.  Mainline fbdev
 * presents XRGB8888 matching LVGL (s_msmfb_gone), so copy verbatim there.
 *
 * Goldfish Phase 1 fast path: LVGL renders the 240x320 logical screen into
 * logical_buf; scale it uniformly to fit the panel width (4.5x on the
 * 1080x1920 panel -> 1080x1440, 240 px bars top and bottom) with cached
 * source-index maps, avoiding per-pixel 64-bit divisions.  The custom touch
 * mapping below maps the same canvas back to 240x320. */
#define GF_UI_W 240
#ifdef GOLDFISH_NEXUS_TARGET
#define GF_UI_H 426
#else
#define GF_UI_H 320
#endif
static uint32_t logical_buf[GF_UI_W * GF_UI_H];

/* Fit the 3:4 logical screen to the full panel width (1080x1440 on the
 * 1080x1920 Nexus panel), centred vertically.  No 9:16 vertical stretch;
 * the resulting scale is 4.5x, between the too-large old 6x-Y and the
 * too-small 3x trial. */
static void ui_canvas_rect(uint32_t fw, uint32_t fh, uint32_t *x0, uint32_t *y0,
                           uint32_t *cw, uint32_t *ch) {
#ifdef GOLDFISH_NEXUS_TARGET
  /* Target logical resolution is 240x426: use the whole panel (4.5x wide,
   * 4.507x tall, indistinguishable from uniform), so no letterbox bars. */
  *x0 = 0;
  *y0 = 0;
  *cw = fw;
  *ch = fh;
  return;
#endif
  uint32_t w = fw;
  uint32_t h = (uint32_t)(((uint64_t)fw * GF_UI_H) / GF_UI_W);
  if (h == 0)
    h = 1;
  if (h > fh) {
    h = fh;
    w = (uint32_t)(((uint64_t)fh * GF_UI_W) / GF_UI_H);
    if (w == 0)
      w = 1;
  }
  *x0 = (fw - w) / 2;
  *y0 = (fh - h) / 2;
  *cw = w;
  *ch = h;
}

static uint16_t s_xmap[1920], s_ymap[1920];
static uint32_t s_map_fw, s_map_fh, s_map_cw, s_map_ch;
static uint32_t s_line[1920];

/* Native camera preview state (see esp-bsp.h).  The pending frame points
 * at the platform's raw camera buffer; it is only read during a flush on
 * the LVGL thread, before the next frame acquisition overwrites it. */
static bool s_np_active;
static bool s_np_valid;
static const unsigned char *s_np_src;
static int s_np_sw, s_np_sh;
static int s_np_cx, s_np_cy, s_np_cw, s_np_ch;
static int s_np_dx, s_np_dy, s_np_dw, s_np_dh;
static bool s_np_flip;
static int s_np_overlays[16][4];
static int s_np_noverlays;
static uint16_t s_np_xmap[1920], s_np_ymap[1920];
static int s_np_map_cw, s_np_map_ch, s_np_map_pw, s_np_map_ph;
static bool s_np_map_flip;

void bsp_display_native_preview_set(bool active) {
  s_np_active = active;
  if (!active) {
    s_np_valid = false;
    s_np_src = NULL;
    s_np_noverlays = 0;
  }
}

void bsp_display_native_preview_overlays(const int *rects, int nrects) {
  if (!rects || nrects <= 0) {
    s_np_noverlays = 0;
    return;
  }
  if (nrects > 16)
    nrects = 16;
  s_np_noverlays = nrects;
  for (int i = 0; i < nrects; i++) {
    s_np_overlays[i][0] = rects[i * 4 + 0];
    s_np_overlays[i][1] = rects[i * 4 + 1];
    s_np_overlays[i][2] = rects[i * 4 + 2];
    s_np_overlays[i][3] = rects[i * 4 + 3];
  }
}

void bsp_display_native_preview_frame(const unsigned char *src, int src_w,
                                      int src_h, int crop_x, int crop_y,
                                      int crop_w, int crop_h, int dst_x,
                                      int dst_y, int dst_w, int dst_h,
                                      bool flip180) {
  s_np_src = src;
  s_np_sw = src_w;
  s_np_sh = src_h;
  s_np_cx = crop_x;
  s_np_cy = crop_y;
  s_np_cw = crop_w;
  s_np_ch = crop_h;
  s_np_dx = dst_x;
  s_np_dy = dst_y;
  s_np_dw = dst_w;
  s_np_dh = dst_h;
  s_np_flip = flip180;
  s_np_valid = src != NULL && src_w > 0 && src_h > 0 && crop_w > 0 &&
             crop_h > 0 && dst_w > 0 && dst_h > 0;
}

static void np_logical_rect_to_phys(int lx, int ly, int lw, int lh,
                                    uint32_t x0, uint32_t y0, uint32_t cw,
                                    uint32_t ch, uint32_t *px, uint32_t *py,
                                    uint32_t *pw, uint32_t *ph) {
  *px = x0 + (uint32_t)(((uint64_t)(lx > 0 ? lx : 0) * cw) / GF_UI_W);
  *py = y0 + (uint32_t)(((uint64_t)(ly > 0 ? ly : 0) * ch) / GF_UI_H);
  *pw = (uint32_t)(((uint64_t)(lw > 0 ? lw : 0) * cw) / GF_UI_W);
  *ph = (uint32_t)(((uint64_t)(lh > 0 ? lh : 0) * ch) / GF_UI_H);
  if (!*pw)
    *pw = 1;
  if (!*ph)
    *ph = 1;
}

/* Blit the pending native camera frame into fb0 (called from the LVGL
 * flush, after the logical screen has been scaled).  Registered overlay
 * rects are skipped so the LVGL corner brackets / zoom chip already
 * scaled there stay visible and solid over the live picture. */
static void np_blit_in_flush(const uint32_t *logical_src, bool swap,
                             uint32_t fw, uint32_t fh, uint32_t x0,
                             uint32_t y0, uint32_t cw, uint32_t ch) {
  if (!s_np_active || !s_np_valid || !s_np_src || !s_fb_map || !s_fb_stride)
    return;
  uint32_t px, py, pw, ph;
  np_logical_rect_to_phys(s_np_dx, s_np_dy, s_np_dw, s_np_dh, x0, y0, cw, ch,
                          &px, &py, &pw, &ph);
  if (px >= fw || py >= fh)
    return;
  if (pw > fw - px)
    pw = fw - px;
  if (ph > fh - py)
    ph = fh - py;
  if (pw > 1920)
    pw = 1920;
  if (ph > 1920)
    ph = 1920;
  if (s_np_cw != s_np_map_cw || s_np_ch != s_np_map_ch ||
      (int)pw != s_np_map_pw || (int)ph != s_np_map_ph ||
      s_np_flip != s_np_map_flip) {
    for (uint32_t dx = 0; dx < pw; dx++) {
      uint32_t sx = (uint32_t)(((uint64_t)dx * (uint32_t)s_np_cw) / pw);
      if (s_np_flip)
        sx = (uint32_t)s_np_cw - 1 - sx;
      s_np_xmap[dx] = (uint16_t)(s_np_cx + (int)sx);
    }
    for (uint32_t dy = 0; dy < ph; dy++) {
      uint32_t sy = (uint32_t)(((uint64_t)dy * (uint32_t)s_np_ch) / ph);
      if (s_np_flip)
        sy = (uint32_t)s_np_ch - 1 - sy;
      s_np_ymap[dy] = (uint16_t)(s_np_cy + (int)sy);
    }
    s_np_map_cw = s_np_cw;
    s_np_map_ch = s_np_ch;
    s_np_map_pw = (int)pw;
    s_np_map_ph = (int)ph;
    s_np_map_flip = s_np_flip;
  }
  uint32_t *fb = (uint32_t *)s_fb_map;
  int stride_px = (int)(s_fb_stride / 4);
  /* Physical overlay rects: the blit skips these (the logical scale above
   * already wrote the LVGL corners/chip there), so overlays never flicker. */
  uint32_t ovx[16], ovy[16], ovw[16], ovh[16];
  int nov = 0;
  if (s_np_noverlays > 0) {
    nov = s_np_noverlays;
    for (int r = 0; r < nov; r++) {
      np_logical_rect_to_phys(s_np_overlays[r][0], s_np_overlays[r][1],
                              s_np_overlays[r][2], s_np_overlays[r][3], x0, y0,
                              cw, ch, &ovx[r], &ovy[r], &ovw[r], &ovh[r]);
    }
  }
  enum { TILE = 32 };
  for (uint32_t by = 0; by < ph; by += TILE) {
    uint32_t bh = ph - by < TILE ? ph - by : TILE;
    for (uint32_t bx = 0; bx < pw; bx += TILE) {
      uint32_t bw = pw - bx < TILE ? pw - bx : TILE;
      uint32_t tx0 = px + bx, ty0 = py + by;
      bool skip_tile = false, partial = false;
      for (int r = 0; r < nov; r++) {
        uint32_t ox1 = ovx[r] + ovw[r], oy1 = ovy[r] + ovh[r];
        if (tx0 >= ovx[r] && ty0 >= ovy[r] && tx0 + bw <= ox1 &&
            ty0 + bh <= oy1) {
          skip_tile = true;
          break;
        }
        if (tx0 < ox1 && tx0 + bw > ovx[r] && ty0 < oy1 && ty0 + bh > ovy[r])
          partial = true;
      }
      if (skip_tile)
        continue;
      for (uint32_t j = 0; j < bh; j++) {
        uint32_t *drow = fb + (size_t)(ty0 + j) * stride_px + tx0;
        int uy = s_np_ymap[by + j];
        if (uy < 0)
          uy = 0;
        if (uy >= s_np_sw)
          uy = s_np_sw - 1;
        for (uint32_t i = 0; i < bw; i++) {
          if (partial) {
            uint32_t ax = tx0 + i, ay = ty0 + j;
            bool in_ov = false;
            for (int r = 0; r < nov; r++) {
              if (ax >= ovx[r] && ax < ovx[r] + ovw[r] && ay >= ovy[r] &&
                  ay < ovy[r] + ovh[r]) {
                in_ov = true;
                break;
              }
            }
            if (in_ov)
              continue;
          }
          int ux = s_np_xmap[bx + i];
          if (ux < 0)
            ux = 0;
          if (ux >= s_np_sh)
            ux = s_np_sh - 1;
          int sx = uy;
          int sy = s_np_sw - 1 - ux;
          if (sx < 0)
            sx = 0;
          if (sx >= s_np_sw)
            sx = s_np_sw - 1;
          if (sy < 0)
            sy = 0;
          if (sy >= s_np_sh)
            sy = s_np_sh - 1;
          unsigned v = s_np_src[(size_t)sy * s_np_sw + sx];
          drow[i] = (uint32_t)v * 0x00010101u;
        }
      }
    }
  }
}

static void flush_scale_cb(lv_display_t *disp, const lv_area_t *area,
                           uint8_t *px_map) {
  (void)area;
  /* fb0 registration can lag deferred probing by minutes; retry the
   * open here so the first frame after it appears is not dropped. */
  if (!s_fb_map)
    open_fb();
  if (s_fb_map && s_fb_stride) {
    uint32_t fw = s_fb_w ? s_fb_w : (s_fb_stride / 4);
    uint32_t fh = s_fb_h ? s_fb_h : 1920;
    uint32_t x0, y0, cw, ch;
    ui_canvas_rect(fw, fh, &x0, &y0, &cw, &ch);
    if (fw != s_map_fw || fh != s_map_fh) {
      if (cw > 1920) cw = 1920;
      if (ch > 1920) ch = 1920;
      for (uint32_t dx = 0; dx < cw; dx++)
        s_xmap[dx] = (uint16_t)(((uint64_t)dx * GF_UI_W) / cw);
      for (uint32_t dy = 0; dy < ch; dy++)
        s_ymap[dy] = (uint16_t)(((uint64_t)dy * GF_UI_H) / ch);
      s_map_fw = fw;
      s_map_fh = fh;
      s_map_cw = cw;
      s_map_ch = ch;
    }
    const uint32_t *src = (const uint32_t *)px_map;
    const bool swap = !s_msmfb_gone;
    uint32_t last_sy = UINT32_MAX;
    for (uint32_t dy = 0; dy < s_map_ch; dy++) {
      uint32_t sy = s_ymap[dy];
      if (sy != last_sy) {
        /* Horizontal scale one logical row into a line buffer, then
         * memcpy it to every physical row this source row covers.  At
         * 4.5x the old per-physical-pixel loop did 4.5x the source-map
         * lookups and scalar stores; a camera preview repaint now costs a
         * fraction of a core instead of most of one. */
        const uint32_t *srow = src + (size_t)sy * GF_UI_W;
        if (!swap) {
          for (uint32_t dx = 0; dx < s_map_cw; dx++)
            s_line[dx] = srow[s_xmap[dx]];
        } else {
          for (uint32_t dx = 0; dx < s_map_cw; dx++) {
            uint32_t px = srow[s_xmap[dx]];
            s_line[dx] = (px & 0xFF00FF00u) | ((px & 0x00FF0000u) >> 16) |
                         ((px & 0x000000FFu) << 16);
          }
        }
        last_sy = sy;
      }
      uint32_t *drow = (uint32_t *)((char *)s_fb_map +
                                    (size_t)(y0 + dy) * s_fb_stride) + x0;
      memcpy(drow, s_line, (size_t)s_map_cw * sizeof(uint32_t));
    }
    np_blit_in_flush(src, swap, fw, fh, x0, y0, cw, ch);
  }
  lv_display_flush_ready(disp);
}

/* Custom pointer input: map the Synaptics touchscreen (raw ABS range) onto
 * the centred GF_UI_SCALE canvas, then into the 240x320 logical screen. */
typedef struct {
  int fd;
  int min_x, min_y, max_x, max_y;
  int32_t root_x, root_y;
  lv_indev_state_t state;
} gf_touch_t;
static gf_touch_t s_touch = {.fd = -1};

static int gf_calib(int v, int in_min, int in_max, int out_max) {
  if (in_max <= in_min || out_max <= 0)
    return 0;
  long long num = (long long)(v - in_min) * out_max;
  int r = (int)(num / (in_max - in_min));
  if (r < 0)
    r = 0;
  if (r > out_max)
    r = out_max;
  return r;
}

static void gf_touch_read(lv_indev_t *indev, lv_indev_data_t *data) {
  (void)indev;
  struct input_event in;
  while (s_touch.fd >= 0 && read(s_touch.fd, &in, sizeof(in)) > 0) {
    if (in.type == EV_ABS) {
      if (in.code == ABS_X || in.code == ABS_MT_POSITION_X)
        s_touch.root_x = in.value;
      else if (in.code == ABS_Y || in.code == ABS_MT_POSITION_Y)
        s_touch.root_y = in.value;
      else if (in.code == ABS_MT_TRACKING_ID) {
        if (in.value == -1)
          s_touch.state = LV_INDEV_STATE_RELEASED;
        else if (in.value == 0)
          s_touch.state = LV_INDEV_STATE_PRESSED;
      }
    } else if (in.type == EV_KEY && in.code == BTN_TOUCH) {
      if (in.value == 0)
        s_touch.state = LV_INDEV_STATE_RELEASED;
      else if (in.value == 1)
        s_touch.state = LV_INDEV_STATE_PRESSED;
    }
  }
  uint32_t fw = s_fb_w ? s_fb_w : 1080;
  uint32_t fh = s_fb_h ? s_fb_h : 1920;
  uint32_t x0, y0, cw, ch;
  ui_canvas_rect(fw, fh, &x0, &y0, &cw, &ch);
  int px = gf_calib(s_touch.root_x, s_touch.min_x, s_touch.max_x, (int)fw - 1);
  int py = gf_calib(s_touch.root_y, s_touch.min_y, s_touch.max_y, (int)fh - 1);
  int lx = (int)(((int64_t)(px - (int)x0) * GF_UI_W) / (int)cw);
  int ly = (int)(((int64_t)(py - (int)y0) * GF_UI_H) / (int)ch);
  if (lx < 0)
    lx = 0;
  if (lx >= GF_UI_W)
    lx = GF_UI_W - 1;
  if (ly < 0)
    ly = 0;
  if (ly >= GF_UI_H)
    ly = GF_UI_H - 1;
  data->state = s_touch.state;
  data->point.x = lx;
  data->point.y = ly;
}

static lv_indev_t *gf_touch_create(const char *path) {
  int fd = open(path, O_RDONLY | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0)
    return NULL;
  s_touch.fd = fd;
  struct input_absinfo abs;
  if (ioctl(fd, EVIOCGABS(ABS_X), &abs) == 0) {
    s_touch.min_x = abs.minimum;
    s_touch.max_x = abs.maximum;
  }
  if (ioctl(fd, EVIOCGABS(ABS_Y), &abs) == 0) {
    s_touch.min_y = abs.minimum;
    s_touch.max_y = abs.maximum;
  }
  s_touch.state = LV_INDEV_STATE_RELEASED;
  lv_indev_t *in = lv_indev_create();
  if (!in)
    return NULL;
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, gf_touch_read);
  lv_indev_set_driver_data(in, &s_touch);
  return in;
}

/* Paint a square 8-bit luma frame straight into fb0: rotated 90 deg
 * clockwise into the upright portrait orientation and expanded to
 * XRGB8888 (R=G=B=v).  Tiled so both the strided source reads and the
 * contiguous destination writes stay cache-friendly. */
void bsp_display_blit_l8_rot90cw(const unsigned char *src, int src_w,
                                 int src_h, int dst_x, int dst_y) {
  if (!src || !s_fb_map || !s_fb_stride || src_w <= 0 || src_h <= 0 ||
      src_w != src_h)
    return;
  uint32_t fw = s_fb_w ? s_fb_w : (s_fb_stride / 4);
  uint32_t fh = s_fb_h ? s_fb_h : 1920;
  int out_w = src_h, out_h = src_w;
  if (dst_x < 0 || dst_y < 0 || (uint32_t)(dst_x + out_w) > fw ||
      (uint32_t)(dst_y + out_h) > fh)
    return;
  uint32_t *fb = (uint32_t *)s_fb_map;
  int stride_px = (int)(s_fb_stride / 4);

  enum { TILE = 32 };
  for (int by = 0; by < out_h; by += TILE) {
    int bh = out_h - by < TILE ? out_h - by : TILE;
    for (int bx = 0; bx < out_w; bx += TILE) {
      int bw = out_w - bx < TILE ? out_w - bx : TILE;
      for (int j = 0; j < bh; j++) {
        uint32_t *drow =
            fb + (size_t)(dst_y + by + j) * stride_px + (dst_x + bx);
        int sy = src_h - 1 - bx;
        for (int i = 0; i < bw; i++) {
          unsigned v = src[(size_t)(sy - i) * src_w + (by + j)];
          drow[i] = (uint32_t)v * 0x00010101u;
        }
      }
    }
  }
  panel_commit();
}

/* Unbind fbcon from fb0 (where present): kernel printk would
 * otherwise be drawn onto the panel behind kern's UI.  Kern never
 * uses tty0/fbcon (serial console only), so unbinding loses
 * nothing; on 6.16/7.3 kern builds fbcon is compiled out
 * (CONFIG_FRAMEBUFFER_CONSOLE=n) and this is a no-op. */
static void unbind_fbcon(void) {
  int i;
  for (i = 0; i < 8; i++) {
    char path[128];
    char name[64] = "";
    int fd;
    ssize_t n;

    snprintf(path, sizeof(path), "/sys/class/vtconsole/vtcon%d/name", i);
    fd = open(path, O_RDONLY);
    if (fd < 0)
      continue;
    n = read(fd, name, sizeof(name) - 1);
    close(fd);
    if (n <= 0)
      continue;
    name[n] = '\0';
    if (!strstr(name, "frame buffer"))
      continue;
    snprintf(path, sizeof(path), "/sys/class/vtconsole/vtcon%d/bind", i);
    fd = open(path, O_WRONLY);
    if (fd >= 0) {
      ssize_t w = write(fd, "0", 1);
      (void)w;
      close(fd);
    }
    return;
  }
}

static uint32_t lvgl_tick_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)((uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000);
}

lv_display_t *bsp_display_start(void) {
  lv_init();
  /* lv_linux_fbdev used to install this for us; Goldfish's display path
   * creates the display directly, so LVGL timers need the tick source. */
  lv_tick_set_cb(lvgl_tick_ms);
  pthread_once(&s_lvgl_once, init_mutex);
  /* fbdev registration can lag deferred probing by >10 s on 7.3; retry
   * the open here too — LVGL's own fbdev open at create time has no
   * retry, and a permanent failure leaves the bootloader splash. */
  for (int i = 0; i < 20; i++) {
    if (open_fb() == 0)
      break;
    usleep(500 * 1000);
  }
  unbind_fbcon();
  /* The bootloader or recovery may leave the panel paged to the second
   * framebuffer.  LVGL's fbdev driver mmaps from the page named by yoffset
   * at open time, so reset it before creating the display or the app draws
   * off-screen while the panel keeps showing the stale page. */
  panel_commit();
  /* Clear every page before the first LVGL commit: the previous run's
   * last frame (continuous splash / TWRP exit) would otherwise stay on
   * the panel until then -- a stale-frame leak in every context. */
  if (s_fb_map) {
    memset(s_fb_map, 0, s_fb_size);
    msync(s_fb_map, s_fb_size, MS_SYNC);
    panel_commit();
  }
  s_display = lv_display_create(GF_UI_W, GF_UI_H);
  if (s_display) {
    lv_display_set_default(s_display);
    lv_display_set_color_format(s_display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(s_display, logical_buf, NULL, sizeof(logical_buf),
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(s_display, flush_scale_cb);
    lv_display_add_event_cb(s_display, display_render_ready_cb,
                            LV_EVENT_RENDER_READY, NULL);
  }
#if LV_USE_EVDEV
  (void)gf_touch_create(find_input_node("Synaptics", TOUCH_NODE));
  (void)lv_evdev_create(LV_INDEV_TYPE_KEYPAD,
                        find_input_node("gpio-keys", KEY_NODE));
#endif
  return s_display;
}

bool bsp_display_lock(uint32_t timeout_ms) { return lvgl_port_lock(timeout_ms); }

void bsp_display_unlock(void) { lvgl_port_unlock(); }

esp_err_t bsp_display_brightness_init(void) { return ESP_OK; }

esp_err_t bsp_display_brightness_set(int pct) {
  if (pct < 0)
    pct = 0;
  if (pct > 100)
    pct = 100;
  /* Separate buffers: a shared static buffer would alias max and
   * brightness paths (maximum would read back current brightness
   * and every call would decay the level toward off). */
  char bl_max_buf[128], bl_bright_buf[128];
  const char *bl_max = backlight_file("max_brightness", bl_max_buf,
                                      sizeof(bl_max_buf));
  const char *bl_bright =
      backlight_file("brightness", bl_bright_buf, sizeof(bl_bright_buf));
  int maximum = read_int_file(bl_max ? bl_max : BACKLIGHT_MAX, 255);
  int class_value = maximum * pct / 100;
  /* Mainline curve+floor: the panel's lm3630a class mapping is
   * linear, so kern's 10% slider minimum (25/255) is below the
   * visible threshold and 50% reads like ~25% on 3.4's mdss LED
   * mapping (operator-verified on 6.16). Apply a sqrt curve on
   * the 6.16/7.3 class path only, with a 1/4-scale floor for
   * nonzero percentages; intentional off goes through
   * bsp_display_backlight_off (class 0), not through here. */
  if (pct > 0 && bl_bright &&
      strstr(bl_bright, "/sys/class/backlight/lcd-backlight/")) {
    class_value = (int)(maximum * sqrt(pct / 100.0) + 0.5);
    if (class_value < maximum / 4)
      class_value = maximum / 4;
  }
  write_int_file(bl_bright ? bl_bright : BACKLIGHT, class_value);
  /* Keep the mdss LED-path level in sync: after any LED-path write
   * (backlight_on/off), the next panel commit reapplies the stored
   * LED level, which would override this class-path level (saver
   * wake jumped to max despite the correct class value). */
  int led_maximum =
      read_int_file("/sys/class/leds/lcd-backlight/max_brightness", 255);
  write_int_file("/sys/class/leds/lcd-backlight/brightness",
                 led_maximum * pct / 100);
  return ESP_OK;
}

esp_err_t bsp_display_backlight_on(void) {
  /* Mainline has only the backlight-class device; restore the panel
   * pipeline first (it may have been blanked by backlight_off) so the
   * first frame lands on a powered display. */
  if (access("/sys/class/leds/lcd-backlight/brightness", F_OK) != 0)
    write_int_file("/sys/class/graphics/fb0/blank", 0);
  /* Restore via the mdss led-classdev path FIRST (the panel's own
   * backlight control; Krux's ensure_backlight_on does the same).
   * Order is load-bearing: lm3630_backlight_off (led=0) zeroes the
   * driver's internal brightness and disables the chip (CONTROL=0,
   * enable GPIO low), and lm3630_backlight_on only re-runs hw_init
   * (GPIO on + CONTROL rewritten) when that internal brightness is
   * still 0.  Writing the backlight-class path first presets it
   * nonzero (the core stores the value before update_status), so
   * hw_init never fires and the panel stays dark at any sysfs level
   * (verified on device).  The led-off path leaves the internal
   * brightness at 0, so led-first always satisfies the precondition;
   * in dim/normal states the chip is already enabled and the extra
   * hw_init-free write is harmless. */
  write_int_file("/sys/class/leds/lcd-backlight/brightness",
                 read_int_file("/sys/class/leds/lcd-backlight/max_brightness",
                               255));
  esp_err_t ret = bsp_display_brightness_set(100);
  return ret;
}

esp_err_t bsp_display_backlight_off(void) {
  /* Extinguish via the mdss led classdev only (verified on
   * device).  NEVER write 0 to the backlight-class path here:
   * lm3630_bl's bl_set_intensity substitutes default_brightness
   * for 0, immediately relighting the panel at the default level.
   * And never FBIOBLANK-powerdown: mdss_fb_blank_sub clears
   * panel_power_on, after which every MSMFB_DISPLAY_COMMIT fails
   * EPERM and unblank restoration is unreliable (see panel_commit
   * recovery).  The panel keeps scanning a black frame, which is
   * fine: the LEDs are the dominant draw.  lm3630_backlight_off
   * zeroes the driver's internal brightness; backlight_on relies
   * on that (led path first) to re-init the chip -- see there.
   *
   * Mainline has no mdss LED classdev (lm3630a registers only the
   * backlight class "lcd-backlight"), so the write above is a
   * no-op there and the screensaver never blanks the panel.
   * Mainline lm3630a treats class brightness 0 as off (unlike
   * 3.4's substitute-default quirk), so fall back to it only when
   * the LED path is absent. */
  if (access("/sys/class/leds/lcd-backlight/brightness", F_OK) == 0) {
    write_int_file("/sys/class/leds/lcd-backlight/brightness", 0);
  } else {
    char bl_buf[128];
    const char *bl = backlight_file("brightness", bl_buf, sizeof(bl_buf));
    if (bl)
      write_int_file(bl, 0);
    /* Mainline fbdev/DRM: a black frame with the backlight off still
     * keeps the panel powered and the MDP/DSI clocks running.  Power
     * the display pipeline down too; 6.16/7.3 unblank restores DSI and
     * MDSS cleanly (verified on device: mdss genpd suspends and DSI
     * clocks/rails turn off).  3.4 uses the LED path above and must
     * not take this path (FBIOBLANK powerdown breaks its commits). */
    write_int_file("/sys/class/graphics/fb0/blank", 4);
  }
  return ESP_OK;
}

void bsp_display_scrub_buffers(void) {
  if (open_fb() != 0 || !s_fb_map)
    return;
  memset(s_fb_map, 0, s_fb_size);
  msync(s_fb_map, s_fb_size, MS_SYNC);
  panel_commit();
}

esp_err_t bsp_wifi_coproc_disable(void) { return ESP_OK; }

/* ---------- I2C / PMIC ---------- */

esp_err_t bsp_i2c_init(void) { return ESP_OK; }
esp_err_t bsp_i2c_deinit(void) { return ESP_OK; }
i2c_master_bus_handle_t bsp_i2c_get_handle(void) {
  return (i2c_master_bus_handle_t)1;
}

esp_err_t bsp_pmic_init(void) { return ESP_OK; }

esp_err_t bsp_pmic_power_off(void) {
  /* Scrub the real framebuffer smem first: ui_display_scrub() only
   * wipes LVGL's draw buffers on this port (the BSP scrub call there is
   * ESP_PLATFORM-only), so without this the last frame stays in fbdev
   * memory across the power-off/reboot. */
  bsp_display_scrub_buffers();
  sync();
#ifdef GOLDFISH_BARE_INIT
  /* Bare supervisor model: exit the app so the kernel releases its user
   * pages (INIT_ON_FREE zeroes them); PID 1 then waits a grace period
   * and requests poweroff -> wipe reboot.  No-op when no supervisor
   * active (fork-failure fallback stays PID 1 and uses reboot below). */
  bare_supervisor_poweroff_if_child();
#endif
  reboot(RB_POWER_OFF);
  return ESP_FAIL;
}

esp_err_t bsp_pmic_get_battery_percent(uint8_t *pct) {
  if (!pct)
    return ESP_ERR_INVALID_ARG;
  *pct = (uint8_t)read_int_file("/sys/class/power_supply/battery/capacity", 0);
  return ESP_OK;
}

esp_err_t bsp_pmic_get_battery_mv(uint16_t *mv) {
  if (!mv)
    return ESP_ERR_INVALID_ARG;
  *mv = (uint16_t)(read_int_file("/sys/class/power_supply/battery/voltage_now",
                                 0) /
                   1000);
  return ESP_OK;
}

/* True when a power_supply "status" file reports Charging/Full, in
 * either the standard string form or the numeric enum some mainline
 * fuel gauges expose (1 = charging, 4 = full). */
static bool ps_status_is_charging(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f)
    return false;
  char buf[32] = {0};
  int got = (fscanf(f, "%31s", buf) == 1);
  fclose(f);
  if (!got)
    return false;
  if (strcmp(buf, "Charging") == 0 || strcmp(buf, "Full") == 0)
    return true;
  char *end = NULL;
  long v = strtol(buf, &end, 10);
  return end != buf && (*end == '\0') && (v == 1 || v == 4);
}

/* Does this supply report external power?  Battery-class supplies are
 * excluded from the online/present check: their "online" means the
 * battery is present / BATFET state, not that USB or AC power exists
 * (the bq24190-battery online property is exactly that trap).  Their
 * status still counts (a fuel gauge reporting Charging/Full proves
 * external power). */
static bool supply_reports_external_power(const char *name) {
  char path[128];
  bool is_battery =
      strcmp(name, "battery") == 0 || strcmp(name, "bq24190-battery") == 0;
  if (!is_battery) {
    snprintf(path, sizeof(path), "/sys/class/power_supply/%s/online", name);
    if (read_int_file(path, 0) != 0)
      return true;
    snprintf(path, sizeof(path), "/sys/class/power_supply/%s/present", name);
    if (read_int_file(path, 0) != 0)
      return true;
  }
  snprintf(path, sizeof(path), "/sys/class/power_supply/%s/status", name);
  return ps_status_is_charging(path);
}

esp_err_t bsp_pmic_get_charge_status(bsp_pmic_chg_t *status) {
  if (!status)
    return ESP_ERR_INVALID_ARG;
  char buf[32] = {0};
  FILE *f = fopen("/sys/class/power_supply/battery/status", "r");
  if (!f) {
    *status = BSP_PMIC_CHG_ABSENT;
    return ESP_OK;
  }
  if (fscanf(f, "%31s", buf) != 1)
    buf[0] = '\0';
  fclose(f);
  if (strcmp(buf, "Charging") == 0)
    *status = BSP_PMIC_CHG_CHARGING;
  else if (strcmp(buf, "Full") == 0)
    *status = BSP_PMIC_CHG_FULL;
  else if (strcmp(buf, "Discharging") == 0)
    *status = BSP_PMIC_CHG_DISCHARGING;
  else if (strcmp(buf, "1") == 0 || strcmp(buf, "4") == 0) {
    /* Mainline fuel gauges can return the numeric status enum
     * (1 = charging, 4 = full) instead of the string. */
    *status = strcmp(buf, "1") == 0 ? BSP_PMIC_CHG_CHARGING : BSP_PMIC_CHG_FULL;
  } else {
    /* Mainline max17040 battery/status returns a raw integer
     * instead of a string (observed on 6.16). Fall back to the
     * charger supply's status, then to capacity heuristics. */
    char cbuf[32] = {0};
    FILE *cf = fopen("/sys/class/power_supply/bq24190-charger/status", "r");
    if (!cf)
      cf = fopen("/sys/class/power_supply/usb/status", "r");
    if (cf) {
      int got = (fscanf(cf, "%31s", cbuf) == 1);
      fclose(cf);
      if (got && strcmp(cbuf, "Charging") == 0)
        *status = BSP_PMIC_CHG_CHARGING;
      else if (got && strcmp(cbuf, "Full") == 0)
        *status = BSP_PMIC_CHG_FULL;
      else
        *status = BSP_PMIC_CHG_DISCHARGING;
    } else {
      *status = BSP_PMIC_CHG_ABSENT;
    }
  }
  return ESP_OK;
}

bool bsp_pmic_is_vbus_present(void) {
  /* Enumerate every supply: the USB psy name differs between kernels
   * ("usb" on 3.4, "bq24190-charger" on mainline, possibly others),
   * and a charger supply can report online=0 while its status says
   * Charging/Full (or vice versa).  Any non-battery supply reporting
   * online/present, or any supply (battery included) reporting
   * Charging/Full, means external power is attached. */
  DIR *d = opendir("/sys/class/power_supply");
  if (d) {
    struct dirent *de;
    bool found = false;
    while ((de = readdir(d)) != NULL) {
      if (de->d_name[0] == '.')
        continue;
      if (supply_reports_external_power(de->d_name)) {
        found = true;
        break;
      }
    }
    closedir(d);
    if (found)
      return true;
  }
  /* Historic names as a belt-and-braces fallback. */
  return supply_reports_external_power("usb") ||
         supply_reports_external_power("bq24190-charger") ||
         supply_reports_external_power("ac");
}

bool bsp_pmic_is_available(void) { return true; }
bool bsp_pmic_can_power_off(void) { return true; }
