// goldfish-nexus: Nexus 5 platform hooks for the Goldfish application.
//
// Camera: reads camd's shared-memory Y8 frame (/tmp/goldfish/frame, seqlock)
// launched in-process as `goldfish-nexus --camd`; outputs Goldfish's
// 240x180 scan preview, 240x180 still and (on target, CAM_ZOOM=4) 960x720
// band view from the native 1080x1080 frame.
// Other hooks: pthreads for word_reader, backlight via the BSP, reboot to
// bootloader via BCB+IMEM, power-off via the borrowed BSP (framebuffer scrub
// + supervisor exit -> wipe reboot).  Borrowed platform knowledge from
// kern-nexus components/nexus5/app_video_camera.c / main_nexus5.c.
#include <errno.h>
#include <fcntl.h>
#include <linux/reboot.h>
#include <linux/memfd.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "bsp/esp-bsp.h"
#include "bsp/pmic.h"
#include "qrscan.h"
#include "ui.h"
#include "word_reader.h"

#ifdef KERN_CAMERA_IN_PROCESS
#include "kern_camera.h"
#endif

#define CAMD_SOCK "/tmp/goldfish/camd.sock"
#define CAMD_CTL_SOCK "/tmp/goldfish/camd-ctl.sock"
#define SHM_PATH "/tmp/goldfish/frame"
#define SHM_MAGIC 0x4b435246u /* "KCRF" */
/* Frame memory is an anonymous memfd shared with the camd child through
 * GOLDFISH_FRAME_FD: no file is created on /tmp and the kernel frees the
 * pages with the last fd.  The path open above remains as fallback. */
static int g_frame_memfd = -1;
static int g_frame_memfd_val = -1;
static int frame_memfd_prepare(void) {
  if (g_frame_memfd >= 0)
    return g_frame_memfd;
  long fd = syscall(SYS_memfd_create, "goldfish-frame", 0);
  if (fd >= 0) {
    g_frame_memfd = (int)fd;
    g_frame_memfd_val = (int)fd;
    char v[16];
    snprintf(v, sizeof(v), "%d", (int)fd);
    setenv("GOLDFISH_FRAME_FD", v, 1);
  }
  return g_frame_memfd;
}
#define PREV_W 240
#define PREV_H 180
#define BAND_W (PREV_W * CAM_ZOOM)
#define BAND_H (PREV_H * CAM_ZOOM)

/* Frame acquisition timeout for platform_camera_error(). */
#define CAM_FRAME_TIMEOUT_MS 4000

struct shm_frame_hdr {
  volatile uint32_t seq;
  uint32_t magic;
  uint32_t w, h;
  uint32_t y_size;
  uint32_t frame_seq;
  uint32_t sweeping;
  uint32_t src_w, src_h;
  uint64_t pub_ns;
};

static uint8_t *g_shm;
static size_t g_shm_size;
static uint32_t g_first_seq;
static bool g_shm_first;
/* Last camd frame_seq already copied to g_raw.  The UI tick runs at ~33 Hz
 * while camd publishes at ~15-30 fps; reprocessing the same frame burns a
 * core in QR decode/render and defeats AE's frame-based hysteresis (same
 * guard as kern-nexus app_video_camera.c). */
static uint32_t g_last_fseq;
static bool g_have_fseq;

static uint8_t *g_raw;
static size_t g_raw_cap;
static int g_raw_w, g_raw_h;

/* Full-resolution upright frame for the app: Goldfish scales its 240x180
 * on-screen preview from this but hands the whole frame to quirc, so a dense
 * QR (v17 etc.) keeps its sensor pixels.  Max upright size: 1080x1080. */
static uint8_t g_full[1080 * 1080];
static uint8_t g_still[2 * PREV_W * PREV_H]; /* strips are stored in the tail */
static int g_full_w, g_full_h;
static bool g_still_held;
static bool g_page_held;
static int g_camd_fd = -1;
static bool g_zoom;
static bool g_rotated;
static bool g_long_exp;
static bool g_cam_started;
static bool g_ever_frame;
static bool g_connected_once;
static int g_start_ms;
static int g_last_frame_ms;
static char g_cam_err[48];

/* Auto-exposure state (ported from kern-nexus app_video_camera.c, with the
 * scan-seed long-exposure clamp from Goldfish's platform contract). */
#define AE_EXP_MIN 0x0100
#define AE_EXP_DEFAULT 0x0400
#define AE_EXP_SHORT_MAX 0x0600
#define AE_EXP_LONG_MAX 0x09c8
#define AE_GAIN_MIN 0x0060
#define AE_GAIN_MAX 0x00ff
#define AE_GAIN_DEFAULT 0x00a5
#define AE_LUMA_MIN 1
#define AE_LUMA_MAX 4
#define AE_TARGET_DEFAULT 180
#define AE_SATURATED 254
#define AE_TOLERANCE 20
#define AE_CLIP_PCT 3
#define AE_SETTLE_MS 350
#define AE_WARMUP_FRAMES 3

static int ae_exp = AE_EXP_DEFAULT;
static int ae_gain = AE_GAIN_DEFAULT;
static int ae_luma = AE_LUMA_MIN;
static int ae_luma_applied = AE_LUMA_MIN;
static int ae_target = AE_TARGET_DEFAULT;
static int ae_frames;
static int ae_side;
static int ae_side_count;
static int ae_settle_count;
static int ae_locked;
static int ae_prev_level = -1;
static int ae_dark_blind;
static int ae_dark_hold;
static int ae_prev_changed;
static int ae_peg_count;
static int64_t ae_changed_at;
static int64_t ae_warmup_until;
static bool ae_started;
static bool g_sweeping;
static bool g_start_refocus;
static int64_t g_ae_hold_until;

static int64_t mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static uint64_t mono_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void scrub(void *p, size_t n) {
  volatile uint8_t *v = (volatile uint8_t *)p;
  while (n--)
    *v++ = 0;
}

static int unix_connect(const char *path) {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr;
  if (fd < 0)
    return -1;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static int read_exact_t(int fd, void *buf, size_t len, int timeout_ms) {
  uint8_t *p = (uint8_t *)buf;
  while (len) {
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr <= 0)
      return -1;
    ssize_t n = read(fd, p, len);
    if (n <= 0)
      return -1;
    p += n;
    len -= (size_t)n;
  }
  return 0;
}

static void cam_shm_detach(void) {
  if (g_shm) {
    /* g_shm is camd's PROT_READ mapping: never write (scrub) it, and our
     * private copy g_raw is wiped by the caller. */
    munmap(g_shm, g_shm_size);
    g_shm = nullptr;
    g_shm_size = 0;
  }
  g_shm_first = false;
  g_have_fseq = false;
}

static int camd_connect(void) {
  if (g_camd_fd >= 0)
    return 0;
  g_camd_fd = unix_connect(CAMD_SOCK);
  if (g_camd_fd >= 0)
    return 0;
#ifdef KERN_CAMERA_IN_PROCESS
  /* A previous camd may have exited/quiesced: drop the old /tmp/goldfish/frame
   * mapping so the fresh child's inode is mapped after relaunch. */
  cam_shm_detach();
  kern_camera_cancel_quiesce();
  unlink(CAMD_SOCK);
  unlink(CAMD_CTL_SOCK);
  (void)frame_memfd_prepare();
  (void)kern_camera_launch();
  for (int i = 0; i < 100; i++) {
    g_camd_fd = unix_connect(CAMD_SOCK);
    if (g_camd_fd >= 0)
      return 0;
    usleep(100000);
  }
#endif
  snprintf(g_cam_err, sizeof(g_cam_err), "No camera: check it");
  return -1;
}

static void camd_keepalive(void) {
  if (camd_connect() != 0)
    return;
  static const char a = 'A';
  char reply[2];
  if (write(g_camd_fd, &a, 1) != 1 ||
      read_exact_t(g_camd_fd, reply, sizeof(reply), 500) != 0) {
    close(g_camd_fd);
    g_camd_fd = -1;
    cam_shm_detach();
  }
}

/* The camd control socket serves one command per connection (see its
 * ctl_thread): open/send/read/close every time. */
static int camd_ctl_once(const uint8_t *cmd, size_t len, char *reply,
                         size_t reply_len) {
  int fd = unix_connect(CAMD_CTL_SOCK);
  if (fd < 0)
    return -1;
  if (write(fd, cmd, len) != (ssize_t)len) {
    close(fd);
    return -1;
  }
  int rc = 0;
  if (reply && reply_len &&
      read_exact_t(fd, reply, reply_len, 500) != 0)
    rc = -1;
  close(fd);
  return rc;
}

static int camd_ctl_exposure(int exp, int gain) {
  uint8_t cmd[5] = {'E', (uint8_t)(exp >> 8), (uint8_t)exp,
                    (uint8_t)(gain >> 8), (uint8_t)gain};
  char reply[2] = {0};
  if (camd_ctl_once(cmd, sizeof(cmd), reply, sizeof(reply)) != 0)
    return -1;
  return reply[0] == 'O' ? 0 : -1;
}

static int camd_ctl_snapshot(int *exp, int *gain, int *luma) {
  uint8_t cmd[1] = {'q'};
  uint8_t reply[6] = {0};
  if (camd_ctl_once(cmd, sizeof(cmd), (char *)reply, sizeof(reply)) != 0 ||
      reply[0] != 'O')
    return -1;
  *exp = (reply[1] << 8) | reply[2];
  *gain = (reply[3] << 8) | reply[4];
  *luma = reply[5] ? reply[5] : AE_LUMA_MIN;
  return 0;
}

/* Frame-socket commands (G luma gain, V frame length) share the A/OK
 * keepalive connection. */
static int camd_frame_cmd(const uint8_t *cmd, size_t len) {
  char reply[2] = {0};
  if (camd_connect() != 0)
    return -1;
  if (write(g_camd_fd, cmd, len) != (ssize_t)len ||
      read_exact_t(g_camd_fd, reply, sizeof(reply), 500) != 0) {
    close(g_camd_fd);
    g_camd_fd = -1;
    return -1;
  }
  return reply[0] == 'O' ? 0 : -1;
}

static int camd_ctl_luma_gain(int gain) {
  uint8_t cmd[2] = {'G', (uint8_t)gain};
  return camd_frame_cmd(cmd, sizeof(cmd));
}

static int ae_exp_max(void) {
  return g_long_exp ? AE_EXP_LONG_MAX : AE_EXP_SHORT_MAX;
}

static int isqrt256(int v) {
  int x = v, y = 0, bit = 1 << 14;
  while (bit > x)
    bit >>= 2;
  while (bit) {
    if (x >= y + bit) {
      x -= y + bit;
      y = (y >> 1) + bit;
    } else {
      y >>= 1;
    }
    bit >>= 2;
  }
  return y;
}

static int ae_level(const uint8_t *y, size_t len, int *clipped_pct) {
  int hist[256];
  size_t i, n = 0, acc = 0, total;
  int clipped = 0, p95 = 0;
  if (!y || len == 0)
    return -1;
  memset(hist, 0, sizeof(hist));
  for (i = 0; i < len; i += 16) {
    hist[y[i]]++;
    n++;
  }
  if (n == 0)
    return -1;
  for (i = AE_SATURATED; i < 256; i++)
    clipped += hist[i];
  *clipped_pct = (int)((clipped * 100) / n);
  total = n;
  for (i = 0; i < 256; i++) {
    acc += (size_t)hist[i];
    if (acc * 100 >= total * 95) {
      p95 = (int)i;
      break;
    }
  }
  return p95;
}

static void ae_apply(void) {
  ae_changed_at = mono_ms();
  if (ae_luma != ae_luma_applied) {
    if (camd_ctl_luma_gain(ae_luma) == 0)
      ae_luma_applied = ae_luma;
  }
  (void)camd_ctl_exposure(ae_exp, ae_gain);
}

static void ae_step(const uint8_t *y, size_t len) {
  int level, clipped_pct = 0;
  int error, factor, step_up, step_down;
  int entry_exp = ae_exp, entry_gain = ae_gain, entry_luma = ae_luma;
  int exp_max = ae_exp_max();

  ae_frames++;
  if (ae_warmup_until) {
    if (mono_ms() < ae_warmup_until)
      return;
    ae_warmup_until = 0;
  }
  if (ae_changed_at && mono_ms() - ae_changed_at < AE_SETTLE_MS)
    return;
  level = ae_level(y, len, &clipped_pct);
  if (level < 0)
    return;
  error = level - ae_target;
  if (error <= AE_TOLERANCE && error >= -AE_TOLERANCE) {
    ae_side_count = 0;
    ae_dark_blind = 0;
    ae_dark_hold = 0;
    ae_prev_changed = 0;
    ae_peg_count = 0;
    ae_prev_level = level;
    if (++ae_settle_count >= 3)
      ae_locked = 1;
    return;
  }
  ae_settle_count = 0;
  if (ae_locked) {
    if (error <= 30 && error >= -30 && clipped_pct <= AE_CLIP_PCT)
      return;
    ae_locked = 0;
  }
  {
    int side = error > 0 ? 1 : -1;
    if (side != ae_side) {
      ae_side = side;
      ae_side_count = 1;
      return;
    }
    if (level < 240 &&
        ++ae_side_count < (error > 60 || error < -60 ? 2 : 3))
      return;
    ae_side_count = 0;
  }
  if (level >= 235)
    ae_peg_count++;
  else
    ae_peg_count = 0;

  if (level > 0)
    factor = (ae_target * 256) / level;
  else
    factor = 256 + 358;
  if (factor > 256 + 128)
    factor = 256 + 128;
  if (factor < 166)
    factor = 166;
  if (error > 2 * AE_TOLERANCE || error < -2 * AE_TOLERANCE) {
    /* full correction on a large scene change */
  } else {
    factor = isqrt256(factor * 256);
    if (factor > 256 + 51)
      factor = 256 + 51;
    if (factor < 256 - 38)
      factor = 256 - 38;
  }
  step_up = (ae_exp * (factor - 256)) / 256;
  step_down = (ae_exp * (256 - factor)) / 256;
  if (step_up < 0x30)
    step_up = 0x30;
  if (step_down < 0x30)
    step_down = 0x30;

  if (clipped_pct > AE_CLIP_PCT || level >= AE_SATURATED) {
    ae_dark_blind = 0;
    ae_dark_hold = 0;
    if (ae_luma > AE_LUMA_MIN)
      ae_luma--;
    else if (ae_exp > AE_EXP_MIN)
      ae_exp =
          (ae_exp * (ae_peg_count >= 5 ? 65 : (ae_peg_count >= 3 ? 75 : 85))) /
          100;
    else if (ae_gain > AE_GAIN_MIN) {
      int d = ae_gain - AE_GAIN_MIN;
      ae_gain -= d < 0x30 ? d : 0x30;
    }
  } else if (level > ae_target + AE_TOLERANCE) {
    ae_dark_blind = 0;
    ae_dark_hold = 0;
    if (level >= 235) {
      if (ae_luma > AE_LUMA_MIN)
        ae_luma--;
      else if (ae_exp > AE_EXP_MIN)
        ae_exp = (ae_exp *
                  (ae_peg_count >= 5 ? 65 : (ae_peg_count >= 3 ? 75 : 85))) /
                 100;
      else if (ae_gain > AE_GAIN_MIN)
        ae_gain -= 0x18;
    } else if (ae_luma > AE_LUMA_MIN)
      ae_luma--;
    else if (ae_exp > AE_EXP_MIN)
      ae_exp -= step_down;
    else if (ae_gain > AE_GAIN_MIN)
      ae_gain -= 0x18;
  } else {
    int resp = ae_prev_level / 16;
    if (resp < 2)
      resp = 2;
    if (ae_prev_changed && ae_prev_level > 0 &&
        level < ae_prev_level + resp)
      ae_dark_blind++;
    else if (ae_prev_changed)
      ae_dark_blind = 0;
    if (ae_dark_blind >= 2) {
      if (++ae_dark_hold >= 4) {
        ae_dark_hold = 0;
        ae_dark_blind = 0;
      }
    }
    if (ae_dark_blind < 2) {
      if (level <= 60 && step_up > ae_exp / 2)
        step_up = ae_exp / 2;
      if (ae_dark_blind == 1 && step_up > ae_exp / 16)
        step_up = ae_exp / 16;
      if (ae_exp < exp_max)
        ae_exp += step_up;
      else if (ae_gain < AE_GAIN_MAX)
        ae_gain += (level > 100) ? 0x08 : 0x10;
      else if (ae_luma < AE_LUMA_MAX && level * 2 < ae_target)
        ae_luma++;
    }
  }
  if (ae_exp < AE_EXP_MIN)
    ae_exp = AE_EXP_MIN;
  if (ae_exp > exp_max)
    ae_exp = exp_max;
  if (ae_gain < AE_GAIN_MIN)
    ae_gain = AE_GAIN_MIN;
  if (ae_gain > AE_GAIN_MAX)
    ae_gain = AE_GAIN_MAX;
  if (ae_luma < AE_LUMA_MIN)
    ae_luma = AE_LUMA_MIN;
  if (ae_luma > AE_LUMA_MAX)
    ae_luma = AE_LUMA_MAX;
  ae_prev_changed = (ae_exp != entry_exp || ae_gain != entry_gain ||
                     ae_luma != entry_luma);
  ae_prev_level = level;
  ae_apply();
  if (level >= 235 && AE_SETTLE_MS > 100)
    ae_changed_at -= (AE_SETTLE_MS - 100);
}

static void ae_start(void) {
  int exp = 0, gain = 0, luma = 0;
  int exp_max = ae_exp_max();
  if (camd_ctl_snapshot(&exp, &gain, &luma) != 0 || exp <= 0) {
    exp = ae_exp;
    gain = ae_gain;
    luma = ae_luma_applied;
  }
  if (exp < AE_EXP_MIN)
    exp = AE_EXP_MIN;
  if (exp > exp_max)
    exp = exp_max;
  if (gain < AE_GAIN_MIN)
    gain = AE_GAIN_MIN;
  if (gain > AE_GAIN_MAX)
    gain = AE_GAIN_MAX;
  if (luma < AE_LUMA_MIN || luma > AE_LUMA_MAX)
    luma = AE_LUMA_MIN;
  ae_exp = exp;
  ae_gain = gain;
  ae_luma = luma;
  ae_luma_applied = luma;
  ae_frames = 0;
  ae_side = 0;
  ae_side_count = 0;
  ae_settle_count = 0;
  ae_locked = 0;
  ae_prev_level = -1;
  ae_dark_blind = 0;
  ae_dark_hold = 0;
  ae_prev_changed = 0;
  ae_peg_count = 0;
  ae_changed_at = 0;
  ae_warmup_until = mono_ms() + (int64_t)AE_WARMUP_FRAMES * 100;
  ae_apply();
  ae_started = true;
}

static bool cam_shm_attach(void) {
  if (g_shm)
    return true;
  const char *envfd = getenv("GOLDFISH_FRAME_FD");
  int from_memfd = envfd && *envfd ? atoi(envfd) : -1;
  int fd = from_memfd >= 0 ? from_memfd : open(SHM_PATH, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return false;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(struct shm_frame_hdr)) {
    if (from_memfd < 0) close(fd);
    return false;
  }
  size_t size = (size_t)st.st_size;
  void *p = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
  if (from_memfd < 0) close(fd);
  if (p == MAP_FAILED)
    return false;
  struct shm_frame_hdr *h = (struct shm_frame_hdr *)p;
  if (h->magic != SHM_MAGIC || h->w == 0 || h->h == 0 || h->y_size == 0 ||
      h->y_size > size - sizeof(*h)) {
    munmap(p, size);
    return false;
  }
  g_shm = (uint8_t *)p;
  g_shm_size = size;
  g_shm_first = false;
  return true;
}

/* Copy camd's latest published frame into g_raw.  new_only makes the
 * frequent UI tick skip duplicate frames without sleeping; stills and
 * bands pass false and may reuse the frame already in hand. */
static bool cam_read_latest(bool new_only) {
  camd_keepalive();
  if (!g_shm && !cam_shm_attach())
    return false;
  struct shm_frame_hdr *h = (struct shm_frame_hdr *)g_shm;
  for (int attempt = 0; attempt < 3; attempt++) {
    uint32_t seq;
    uint32_t w, hh, ysz, fseq, sweeping;
    uint64_t pub;
    do {
      seq = h->seq;
      __sync_synchronize();
      if (seq & 1)
        continue;
      w = h->w;
      hh = h->h;
      ysz = h->y_size;
      fseq = h->frame_seq;
      sweeping = h->sweeping;
      pub = h->pub_ns;
      __sync_synchronize();
    } while ((seq & 1) || seq != h->seq);
    g_sweeping = sweeping != 0;
    if (!g_shm_first) {
      g_first_seq = fseq;
      g_shm_first = true;
    }
    if (!pub || mono_ns() - pub > 300000000ULL || fseq <= g_first_seq ||
        !w || !hh || ysz != w * hh || ysz > 1080u * 1280u) {
      usleep(15000);
      continue;
    }
    if (new_only && g_have_fseq && fseq == g_last_fseq)
      return false;
    if (ysz > g_raw_cap) {
      if (g_raw) {
        scrub(g_raw, g_raw_cap);
        free(g_raw);
      }
      g_raw = (uint8_t *)malloc(ysz);
      g_raw_cap = g_raw ? ysz : 0;
      if (!g_raw)
        return false;
    }
    memcpy(g_raw, g_shm + sizeof(*h), ysz);
    __sync_synchronize();
    if ((h->seq & 1) || h->seq != seq)
      continue;
    g_raw_w = (int)w;
    g_raw_h = (int)hh;
    g_last_fseq = fseq;
    g_have_fseq = true;
    return true;
  }
  return false;
}

/* Render rows [row0, row0+nrows) of the landscape 4:3 view at out_w x out_h.
 *
 * camd publishes either:
 *  - non-square portrait (720x960 / 960x1280), rotated 90 deg CCW and mounted
 *    upside down: flip both axes to get upright;
 *  - square 1080x1080 mainline frame in sensor orientation: rotate 90 deg CW.
 * The viewfinder shows the middle 9/16 rows (4:3); g_zoom takes the middle
 * half of both axes, g_rotated turns the view 180 degrees (Goldfish's rotate
 * button).  Supersampled to avoid aliasing QR modules. */
static void render_view_rows(uint8_t *dst, int out_w, int out_h, int row0,
                             int nrows, int ss) {
  const int w = g_raw_w, h = g_raw_h;
  if (!g_raw || w <= 0 || h <= 0 || nrows <= 0)
    return;
  const bool square = (w == h);
  const int uw = square ? h : w; /* upright width */
  const int uh = square ? w : h; /* upright height */
  /* Goldfish's viewfinder is a 4:3 landscape band (240x180): the middle
   * crop must be 4:3 in both dimensions, not 9/16 of a square sensor's
   * upright height (which stretched the preview vertically 1.33x). */
  int band_h = (uw * 3) / 4;
  if (band_h > uh)
    band_h = uh;
  const int band_y0 = (uh - band_h) / 2;
  for (int oy = row0; oy < row0 + nrows; oy++) {
    uint8_t *orow = dst + (size_t)(oy - row0) * out_w;
    for (int ox = 0; ox < out_w; ox++) {
      unsigned sum = 0;
      for (int sy = 0; sy < ss; sy++) {
        float v = (oy + (sy + 0.5f) / ss) / out_h;
        if (g_zoom)
          v = 0.25f + 0.5f * v;
        if (g_rotated)
          v = 1.0f - v;
        int uy = band_y0 + (int)(v * band_h);
        if (uy < 0)
          uy = 0;
        if (uy >= uh)
          uy = uh - 1;
        for (int sx = 0; sx < ss; sx++) {
          float u = (ox + (sx + 0.5f) / ss) / out_w;
          if (g_zoom)
            u = 0.25f + 0.5f * u;
          if (g_rotated)
            u = 1.0f - u;
          int ux = (int)(u * uw);
          if (ux < 0)
            ux = 0;
          if (ux >= uw)
            ux = uw - 1;
          int rx, ry;
          if (square) {
            /* upright = 90 deg CW of sensor-orientation raw */
            rx = uy;
            ry = w - 1 - ux;
          } else {
            /* raw is upside down relative to upright */
            rx = uw - 1 - ux;
            ry = uh - 1 - uy;
          }
          if (rx < 0)
            rx = 0;
          if (rx >= w)
            rx = w - 1;
          if (ry < 0)
            ry = 0;
          if (ry >= h)
            ry = h - 1;
          sum += g_raw[(size_t)ry * w + rx];
        }
      }
      orow[ox] = (uint8_t)(sum / (unsigned)(ss * ss));
    }
  }
}

/* Whole upright sensor view (optionally zoomed to the centre half in both
 * axes), keeping native pixels for the QR decoder. */
static void render_full_frame(void) {
  const int w = g_raw_w, h = g_raw_h;
  if (!g_raw || w <= 0 || h <= 0)
    return;
  const bool square = (w == h);
  const int uw = square ? h : w;
  const int uh = square ? w : h;
  /* The app's preview is 240x180 (4:3): hand quirc the same 4:3 viewfinder
   * band at native resolution (1080x810 on mainline square frames), not a
   * square frame (which the preview copy stretched horizontally). */
  const int band_w = uw;
  int band_h = (uw * 3) / 4;
  if (band_h > uh)
    band_h = uh;
  const int band_y0 = (uh - band_h) / 2;
  int out_w = band_w, out_h = band_h, x0 = 0, y0 = band_y0;
  if (g_zoom) {
    out_w = band_w / 2;
    out_h = band_h / 2;
    x0 = (band_w - out_w) / 2;
    y0 = band_y0 + (band_h - out_h) / 2;
  }
  /* The common mainline frame is a 1080x1080 square, unzoomed and
   * unrotated.  The generic loop below reads a column of the sensor frame
   * per output row (1080-byte stride), which misses cache on every pixel;
   * tile the rotation so both source and destination stay in cache. */
  if (square && !g_zoom && !g_rotated && out_w == w) {
    const int rx0_off = y0;
    for (int ty = 0; ty < out_h; ty += 32) {
      int ty_end = ty + 32 < out_h ? ty + 32 : out_h;
      for (int tx = 0; tx < out_w; tx += 32) {
        int tx_end = tx + 32 < out_w ? tx + 32 : out_w;
        for (int ox = tx; ox < tx_end; ox++) {
          int ry = w - 1 - ox;
          const uint8_t *srcrow = g_raw + (size_t)ry * w + rx0_off + ty;
          for (int oy = ty; oy < ty_end; oy++)
            g_full[(size_t)oy * out_w + ox] = srcrow[oy - ty];
        }
      }
    }
    g_full_w = out_w;
    g_full_h = out_h;
    return;
  }
  for (int oy = 0; oy < out_h; oy++) {
    uint8_t *orow = g_full + (size_t)oy * out_w;
    int uy = y0 + oy;
    int base_uy = g_rotated ? uh - 1 - uy : uy;
    for (int ox = 0; ox < out_w; ox++) {
      int ux = x0 + ox;
      int base_ux = g_rotated ? uw - 1 - ux : ux;
      int rx, ry;
      if (square) {
        /* upright = 90 deg CW of sensor-orientation raw */
        rx = base_uy;
        ry = w - 1 - base_ux;
      } else {
        /* raw is upside down relative to upright */
        rx = uw - 1 - base_ux;
        ry = uh - 1 - base_uy;
      }
      if (rx < 0)
        rx = 0;
      if (rx >= w)
        rx = w - 1;
      if (ry < 0)
        ry = 0;
      if (ry >= h)
        ry = h - 1;
      orow[ox] = g_raw[(size_t)ry * w + rx];
    }
  }
  g_full_w = out_w;
  g_full_h = out_h;
}

const uint8_t *platform_camera_frame(int *width, int *height) {
  if (!g_cam_started) {
    g_cam_started = true;
    g_ever_frame = false;
    g_connected_once = false;
    g_start_ms = (int)mono_ms();
    g_cam_err[0] = 0;
    g_sweeping = false;
    g_start_refocus = true;
  }
  if (camd_connect() != 0)
    return nullptr;
  if (!g_connected_once) {
    /* Start the first-frame timeout when the daemon socket exists, not
     * before camd's ~1 s launch wait: the old scan-start clock could expire
     * while camd was still starting and flash "No picture" on a good camera. */
    g_connected_once = true;
    g_start_ms = (int)mono_ms();
  }
  if (!cam_read_latest(true)) {
    int since = (int)mono_ms() - (g_ever_frame ? g_last_frame_ms : g_start_ms);
    if (since >= CAM_FRAME_TIMEOUT_MS && !g_cam_err[0])
      snprintf(g_cam_err, sizeof(g_cam_err), "No picture: check its cable");
    return nullptr;
  }
  g_cam_err[0] = 0;
  g_ever_frame = true;
  g_last_frame_ms = (int)mono_ms();
  if (g_start_refocus) {
    /* A reused camd keeps the focus of the previous page; ask for a full
     * sweep when a scan page starts so a close-held page is sharp.  While
     * the sweep runs, camd reports sweeping=1 and AE below holds still. */
    g_start_refocus = false;
    uint8_t r = 'R';
    g_ae_hold_until = mono_ms() + 300;
    (void)camd_frame_cmd(&r, 1);
  }
  if (!ae_started)
    ae_start();
  if (!g_sweeping && mono_ms() >= g_ae_hold_until)
    ae_step(g_raw, (size_t)g_raw_w * (size_t)g_raw_h);
  if (g_raw_w == g_raw_h) {
    /* Mainline square frame: hand the raw sensor-orientation frame to the
     * caller (native preview blit rotates/crops it; quirc is orientation
     * invariant).  No rotation/crop copy in the hot path. */
    *width = g_raw_w;
    *height = g_raw_h;
    return g_raw;
  }
  render_full_frame();
  *width = g_full_w;
  *height = g_full_h;
  return g_full;
}

void platform_camera_preview_active(bool active) {
  bsp_display_native_preview_set(active);
}

void platform_camera_preview_overlays(const int *rects, int nrects) {
  bsp_display_native_preview_overlays(rects, nrects);
}

bool platform_camera_preview_present(const uint8_t *frame, int width,
                                     int height) {
  if (!frame || width <= 0 || width != height)
    return false;
  /* Upright 4:3 band of the square frame (see render_full_frame), with
   * the centre half in both axes when zoomed.  The BSP rotates the raw
   * square 90 deg CW into this crop and blits it 1:1 into the physical
   * preview rect (logical 0,48 240x180 at 4.5x). */
  int band_h = (width * 3) / 4;
  if (band_h > height)
    band_h = height;
  int band_y0 = (height - band_h) / 2;
  int crop_x = 0, crop_y = band_y0, crop_w = width, crop_h = band_h;
  if (g_zoom) {
    crop_w = width / 2;
    crop_h = band_h / 2;
    crop_x = (width - crop_w) / 2;
    crop_y = band_y0 + (band_h - crop_h) / 2;
  }
  bsp_display_native_preview_frame(frame, width, height, crop_x, crop_y,
                                   crop_w, crop_h, 0, 48, PREV_W, PREV_H,
                                   g_rotated);
  return true;
}

const char *platform_camera_error() { return g_cam_err[0] ? g_cam_err : nullptr; }

bool platform_camera_sweeping() { return g_sweeping; }

void platform_camera_stop() {
  bsp_display_native_preview_set(false);
  g_cam_started = false;
  g_connected_once = false;
  ae_started = false;
  g_sweeping = false;
  g_start_refocus = false;
  g_ae_hold_until = 0;
  if (g_camd_fd >= 0) {
    close(g_camd_fd);
    g_camd_fd = -1;
  }
  scrub(g_full, sizeof(g_full));
  g_page_held = false;
  if (g_raw) {
    scrub(g_raw, g_raw_cap);
    free(g_raw);
    g_raw = nullptr;
    g_raw_cap = 0;
  }
  cam_shm_detach();
}

uint8_t *platform_camera_still(int *width, int *height, size_t *room) {
  g_still_held = false;
  if (!cam_read_latest(false))
    return nullptr;
  bool old_zoom = g_zoom;
  g_zoom = false; /* scan seed's still is always the full view */
  render_view_rows(g_still, PREV_W, PREV_H, 0, PREV_H, 4);
  g_zoom = old_zoom;
  memset(g_still + PREV_W * PREV_H, 0, PREV_W * PREV_H);
  g_still_held = true;
  *width = PREV_W;
  *height = PREV_H;
  *room = sizeof(g_still);
  return g_still;
}

void platform_camera_still_free() {
  scrub(g_still, sizeof(g_still));
  g_still_held = false;
}

// Sharpness proxy for choosing the best frame of a short hand-held burst:
// subsampled adjacent-pixel gradient energy (motion/focus blur lowers it).
static int page_sharpness(const uint8_t *raw, int w, int h) {
  if (!raw || w < 16 || h < 16)
    return 0;
  const int step = w >= 900 ? 4 : 2;
  const int x0 = w / 8, x1 = w - x0, y0 = h / 8, y1 = h - y0;
  long long sum = 0;
  int n = 0;
  for (int y = y0; y + 1 < y1; y += step)
    for (int x = x0; x + 1 < x1; x += step) {
      int v = raw[(size_t)y * w + x];
      sum += abs(v - (int)raw[(size_t)y * w + x + 1]) +
             abs(v - (int)raw[(size_t)(y + 1) * w + x]);
      n++;
    }
  return n ? (int)(sum / n) : 0;
}

uint8_t *platform_camera_page_frame(int *width, int *height, size_t *room) {
  g_page_held = false;
  if (!g_cam_started || camd_connect() != 0)
    return nullptr;
  int got = 0, best = -1;
  // Only one or two consecutive frames: a 700ms multi-frame burst made
  // hand-held use move too much before the shutter finished.  Picking the
  // sharper of two frames ~75ms apart is enough without the long hold.
  int64_t deadline = mono_ms() + 250;
  while (got < 2 && mono_ms() < deadline) {
    if (!cam_read_latest(true)) {
      usleep(10000);
      continue;
    }
    got++;
    if (!ae_started)
      ae_start();
    if (!g_sweeping && mono_ms() >= g_ae_hold_until)
      ae_step(g_raw, (size_t)g_raw_w * (size_t)g_raw_h);
    int score = page_sharpness(g_raw, g_raw_w, g_raw_h);
    if (score > best) {
      best = score;
      bool old_zoom = g_zoom;
      g_zoom = false; /* page capture is always the full 4:3 view */
      render_full_frame();
      g_zoom = old_zoom;
    }
  }
  if (!got) {
    // Even if the burst saw no new frame, reuse the valid preview frame
    // already in g_raw rather than dropping the shutter tap.
    if (!g_raw || g_raw_w <= 0 || g_raw_h <= 0 || !cam_read_latest(false))
      return nullptr;
    bool old_zoom = g_zoom;
    g_zoom = false;
    render_full_frame();
    g_zoom = old_zoom;
  }
  g_page_held = true;
  if (width)
    *width = g_full_w;
  if (height)
    *height = g_full_h;
  if (room)
    *room = 0;
  return g_full;
}

void platform_camera_page_frame_free() {
  if (g_page_held)
    scrub(g_full, sizeof(g_full));
  g_page_held = false;
}

bool platform_camera_band(int y0, int rows, uint8_t *buf) {
  if (!g_still_held || y0 < 0 || rows <= 0 || y0 + rows > BAND_H || !buf)
    return false;
  /* A fresh picture of the same view for each strip band (wakes the camera
   * again if platform_camera_stop ran in between). */
  if (!cam_read_latest(false))
    return false;
  bool old_zoom = g_zoom;
  g_zoom = false;
  render_view_rows(buf, BAND_W, BAND_H, y0, rows, 2);
  g_zoom = old_zoom;
  return true;
}

void platform_camera_long_exposure(bool on) {
  if (g_long_exp == on)
    return;
  g_long_exp = on;
  /* Re-expose for the new shutter cap; the next frame's AE step adapts
   * (clamping immediately in the off direction prevents a long frame from
   * lingering over an animated QR). */
  if (!on && ae_exp > AE_EXP_SHORT_MAX)
    ae_exp = AE_EXP_SHORT_MAX;
  ae_locked = 0;
  ae_side_count = 0;
  ae_settle_count = 0;
  ae_prev_level = -1;
  if (ae_started)
    ae_changed_at = 0;
}

void platform_camera_trigger() {
  if (!g_cam_started)
    return;
  /* Full autofocus sweep on the camd frame socket ('R'), and restart the AE
   * controller immediately (skip warmup/settle/lock so a large scene change
   * is measured on the next frames). */
  uint8_t r = 'R';
  g_ae_hold_until = mono_ms() + 300;
  (void)camd_frame_cmd(&r, 1);
  ae_locked = 0;
  ae_side = 0;
  ae_side_count = 0;
  ae_settle_count = 0;
  ae_prev_level = -1;
  ae_dark_blind = 0;
  ae_dark_hold = 0;
  ae_prev_changed = 0;
  ae_peg_count = 0;
  ae_warmup_until = 0;
  ae_changed_at = 0;
}

void platform_camera_zoom(bool on) { g_zoom = on; }
void platform_camera_rotate() { g_rotated = !g_rotated; }
bool platform_battery_state(int *percent, bool *charging) {
  uint8_t pct = 0;
  if (percent)
    *percent = -1;
  if (charging)
    *charging = false;
  if (bsp_pmic_get_battery_percent(&pct) != ESP_OK || pct > 100)
    return false;
  if (percent)
    *percent = (int)pct;
  bsp_pmic_chg_t chg = BSP_PMIC_CHG_DISCHARGING;
  bsp_pmic_get_charge_status(&chg);
  if (charging)
    *charging = chg == BSP_PMIC_CHG_CHARGING ||
                (bsp_pmic_is_vbus_present() && chg != BSP_PMIC_CHG_ABSENT);
  return true;
}

bool platform_charger_connected() { return bsp_pmic_is_vbus_present(); }

bool platform_camera_still_average() {
  if (!g_still_held || !g_raw) return false;
  /* Only when AE is at its highest gain: with headroom left, one frame is
   * clean enough and the sharper bands still help. */
  if (ae_gain < AE_GAIN_MAX - 8) return false;
  size_t still_n = (size_t)PREV_W * PREV_H;
  unsigned long sum = 0;
  int n = 0;
  for (size_t i = 0; i < still_n; i += 7, n++) sum += g_still[i];
  int mean = n ? (int)(sum / (unsigned long)n) : 0;
  if (mean <= 0) return false;
  int want = (130 * 130) / (mean * mean);
  if (want < 2) return false;
  if (want > 8) want = 8;
  uint8_t *scratch = g_still + still_n;
  int k = 1;
  int64_t deadline = mono_ms() + 900;
  for (int tries = 0; k < want && tries < want * 8 && mono_ms() < deadline; tries++) {
    if (!cam_read_latest(true)) {
      usleep(10000);
      continue;
    }
    bool old_zoom = g_zoom;
    g_zoom = false;
    render_view_rows(scratch, PREV_W, PREV_H, 0, PREV_H, 4);
    g_zoom = old_zoom;
    k++;
    for (size_t i = 0; i < still_n; i++) {
      int d = (int)scratch[i] - (int)g_still[i];
      g_still[i] = (uint8_t)((int)g_still[i] +
                             (d >= 0 ? (d + k / 2) / k : (d - k / 2) / k));
    }
  }
  return k > 1;
}

// ---------------------------------------------------------------- UI hooks
void platform_backlight(int percent) {
  if (percent <= 0)
    (void)bsp_display_backlight_off();
  else
    (void)bsp_display_brightness_set(percent);
}

void platform_landscape(bool on) { (void)on; } /* v1 upright only */

struct ParallelArg {
  void (*fn)(void *);
  void *arg;
};

void platform_parallel(void (*fn)(void *), void *a, void *b) {
  if (!fn) return;
  ParallelArg par = {fn, b};
  pthread_t t;
  if (pthread_create(&t, nullptr, [](void *arg) -> void * {
        ParallelArg *p = (ParallelArg *)arg;
        p->fn(p->arg);
        return nullptr;
      }, &par) != 0) {
    fn(a);
    fn(b);
    return;
  }
  fn(a);
  pthread_join(t, nullptr);
}

void platform_reboot_to_bootloader() {
  /* Warm restart via syscon-reboot-mode: the kernel writes the IMEM
   * reason (0x77665500 = bootloader) from the RESTART2 string; no
   * /dev/mem access and no flash write from the app.  REBOOT_COLD
   * would hard-reset and drop the reason, so request warm first. */
  int fd = open("/sys/kernel/reboot/mode", O_WRONLY | O_CLOEXEC);
  if (fd >= 0) {
    ssize_t noz = write(fd, "warm", 4);
    (void)noz;
    close(fd);
  }
  sync();
  (void)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                LINUX_REBOOT_CMD_RESTART2, "bootloader");
  for (;;)
    pause();
}

void platform_power_off() {
  (void)bsp_pmic_power_off();
  for (;;)
    pause();
}
