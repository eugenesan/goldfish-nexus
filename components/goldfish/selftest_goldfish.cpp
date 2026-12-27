// goldfish-nexus: dev-image self tests (compiled only when GOLDFISH_BARE_SHELL=1).
//
// Run the same binary as `/init --selftest <mode>` from the serial shell:
//   sha       SHA-256, HMAC-SHA1 and AES-CBC KATs on the device
//   vectors   unified sighash 166-vector gate on the device
//   sk PIN    real NFC SeedKeeper identify/login/info/list + temp generate
//   cam       camera init/stream preview/still/band + QR decode if visible
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include "crypto_utils.h"
}
#include "qrscan.h"
#include "seedkeeper_card.h"
#include "unified_sighash.h"
#include "../../goldfish/firmware/test/fixtures/unified_sighash_vectors.h"

static int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static unsigned char *unhex(const char *s, size_t *len) {
  size_t n = strlen(s) / 2;
  unsigned char *out = (unsigned char *)malloc(n ? n : 1);
  if (!out) abort();
  for (size_t i = 0; i < n; i++)
    out[i] = (unsigned char)((hexval(s[2 * i]) << 4) | hexval(s[2 * i + 1]));
  *len = n;
  return out;
}

static int sha_hex_eq(const unsigned char got[32], const char *want,
                      const char *what) {
  static const char hx[] = "0123456789abcdef";
  char hex[65];
  for (int i = 0; i < 32; i++) {
    hex[2 * i] = hx[got[i] >> 4];
    hex[2 * i + 1] = hx[got[i] & 15];
  }
  hex[64] = 0;
  if (strcmp(hex, want) != 0) {
    printf("SHA FAIL %s: got %s want %s\n", what, hex, want);
    return 1;
  }
  return 0;
}

static int selftest_sha(void) {
  static const struct {
    const char *name;
    const char *input;
    const char *want;
  } vec[] = {
      {"empty", "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
      {"abc", "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
      {"448bit", "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
       "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
  };
  int fail = 0;
  for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
    const unsigned char *in = (const unsigned char *)vec[i].input;
    size_t len = strlen(vec[i].input);
    unsigned char got[32];
    char tag[64];

    if (crypto_sha256(in, len, got) == CRYPTO_OK) {
      snprintf(tag, sizeof(tag), "%s sha256-oneshot", vec[i].name);
      fail += sha_hex_eq(got, vec[i].want, tag);
    } else fail++;
    for (size_t chunk = 1; chunk <= 7; chunk++) {
      crypto_sha256_ctx_t ctx;
      if (crypto_sha256_begin(&ctx) != CRYPTO_OK) { fail++; continue; }
      for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off > chunk ? chunk : len - off;
        if (crypto_sha256_update(&ctx, in + off, n) != CRYPTO_OK) fail++;
      }
      if (crypto_sha256_finish(&ctx, got) != CRYPTO_OK) fail++;
      snprintf(tag, sizeof(tag), "%s sha256-stream-%zu", vec[i].name, chunk);
      fail += sha_hex_eq(got, vec[i].want, tag);
    }
  }
  {
    static const char *key_hex = "4a656665"; /* "Jefe" */
    static const char *msg = "what do ya want for nothing?";
    static const char *want = "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79";
    size_t key_len = 0, mlen = strlen(msg);
    unsigned char *key = unhex(key_hex, &key_len);
    unsigned char got[20];
    static const char hx[] = "0123456789abcdef";
    char hex[41];
    if (crypto_hmac_sha1(key, key_len, (const unsigned char *)msg, mlen,
                         got) != CRYPTO_OK) {
      printf("HMAC-SHA1 FAIL: call\n");
      fail++;
    } else {
      for (int i = 0; i < 20; i++) {
        hex[2 * i] = hx[got[i] >> 4];
        hex[2 * i + 1] = hx[got[i] & 15];
      }
      hex[40] = 0;
      if (strcmp(hex, want) != 0) {
        printf("HMAC-SHA1 FAIL: got %s want %s\n", hex, want);
        fail++;
      }
    }
    free(key);
  }
  {
    /* NIST SP 800-38A F.2.1 CBC-AES128 encrypt/decrypt, 4 blocks. */
    static const char *key_hex = "2b7e151628aed2a6abf7158809cf4f3c";
    static const char *iv_hex = "000102030405060708090a0b0c0d0e0f";
    static const char *pt_hex =
        "6bc1bee22e409f96e93d7e117393172a"
        "ae2d8a571e03ac9c9eb76fac45af8e51"
        "30c81c46a35ce411e5fbc1191a0a52ef"
        "f69f2445df4f9b17ad2b417be66c3710";
    static const char *ct_hex =
        "7649abac8119b246cee98e9b12e9197d"
        "5086cb9b507219ee95db113a917678b2"
        "73bed6b8e3c1743b7116e69e22229516"
        "3ff1caa1681fac09120eca307586e1a7";
    size_t kl, il, pl, cl;
    unsigned char *key = unhex(key_hex, &kl);
    unsigned char *iv0 = unhex(iv_hex, &il);
    unsigned char *pt = unhex(pt_hex, &pl);
    unsigned char *ct = unhex(ct_hex, &cl);
    unsigned char iv[16], out[64];
    int ok = 1;
    memcpy(iv, iv0, 16);
    if (crypto_aes_cbc_encrypt(key, iv, pt, pl, out) != CRYPTO_OK ||
        memcmp(out, ct, cl) != 0 || memcmp(iv, ct + cl - 16, 16) != 0)
      ok = 0;
    memcpy(iv, iv0, 16);
    if (crypto_aes_cbc_decrypt(key, iv, ct, cl, out) != CRYPTO_OK ||
        memcmp(out, pt, pl) != 0 || memcmp(iv, ct + cl - 16, 16) != 0)
      ok = 0;
    if (!ok) {
      printf("AES-CBC FAIL\n");
      fail++;
    }
    free(key); free(iv0); free(pt); free(ct);
  }
  printf("crypto self-test: %d failures\n", fail);
  return fail ? 1 : 0;
}

static int selftest_vectors(void) {
  int failed = 0;
  for (size_t i = 0; i < tvec_count; i++) {
    const struct tvec *v = &tvecs[i];
    size_t raw_len, sc_len = 0;
    unsigned char *raw = unhex(v->rawtx, &raw_len);
    unsigned char *sc =
        v->script_code[0] ? unhex(v->script_code, &sc_len) : nullptr;
    ush_spent sp[4];
    unsigned char *scripts[4] = {nullptr};
    for (size_t j = 0; j < v->nspent; j++) {
      size_t sl;
      scripts[j] = unhex(v->spent[j].script, &sl);
      sp[j].value = v->spent[j].value;
      sp[j].script = scripts[j];
      sp[j].script_len = sl;
    }
    unsigned char got[32];
    char err[128] = {0};
    int rc = ush_sighash(raw, raw_len, v->in_idx, v->script_type,
                         v->hash_type, sc, sc_len, sp, v->nspent, got, err,
                         sizeof(err));
    bool ok = rc == 0;
    if (ok) {
      char hex[65];
      for (int k = 0; k < 32; k++)
        snprintf(hex + 2 * k, 3, "%02x", got[k]);
      ok = strcmp(hex, v->expected) == 0;
    }
    if (!ok) {
      failed++;
      printf("FAIL vector %zu type=%u hash=%#x idx=%u: %s\n", i,
             v->script_type, v->hash_type, v->in_idx,
             rc ? err : "digest mismatch");
    }
    for (size_t j = 0; j < v->nspent; j++)
      free(scripts[j]);
    free(sc);
    free(raw);
  }
  printf("unified sighash vectors: %zu total, %d failed\n", tvec_count,
         failed);
  return failed ? 1 : 0;
}

static int write_file(const char *path, const void *data, size_t len) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0)
    return -1;
  const uint8_t *p = (const uint8_t *)data;
  while (len) {
    ssize_t n = write(fd, p, len);
    if (n <= 0) {
      close(fd);
      return -1;
    }
    p += n;
    len -= (size_t)n;
  }
  close(fd);
  return 0;
}

static void gray_stats(const char *what, const uint8_t *p, size_t n,
                       int *min_out, int *max_out, unsigned *mean_out) {
  unsigned lo = 255, hi = 0;
  unsigned long long sum = 0;
  for (size_t i = 0; i < n; i++) {
    if (p[i] < lo)
      lo = p[i];
    if (p[i] > hi)
      hi = p[i];
    sum += p[i];
  }
  *min_out = (int)lo;
  *max_out = (int)hi;
  *mean_out = (unsigned)(sum / (n ? n : 1));
  printf("%s: %zu bytes min=%u max=%u mean=%u\n", what, n, lo, hi,
         *mean_out);
}

static int selftest_camera(bool long_exp) {
  mkdir("/tmp/goldfish", 0700);
  platform_camera_long_exposure(long_exp);
  int w = 0, h = 0;
  const uint8_t *frame = nullptr;
  int frames = 0;
  bool found = false;
  static QrPayload p;
  uint8_t *qr_w = nullptr, *qr_h = nullptr;
  (void)qr_w;
  (void)qr_h;
  for (int i = 0; i < 120; i++) { /* up to ~6 s for AE warmup/settle */
    frame = platform_camera_frame(&w, &h);
    if (frame) {
      frames++;
      if (frames == 1) {
        if (!qrscan_init(w, h))
          printf("camera: qrscan_init failed\n");
      }
      if (!found && qrscan_frame(frame, &p)) {
        found = true;
        printf("camera QR: len=%zu mode=%d finders=%d data=%.*s\n", p.len,
               p.mode, qrscan_finders(), p.len > 160 ? 160 : (int)p.len,
               (const char *)p.data);
      }
      if (found && frames > 2)
        break;
    } else {
      const char *e = platform_camera_error();
      if (e && (i % 10) == 0)
        printf("camera error: %s\n", e);
    }
    usleep(30000);
  }
  if (!frame) {
    printf("camera: no frame (%s)\n",
           platform_camera_error() ? platform_camera_error() : "no error");
    platform_camera_stop();
    return 1;
  }
  int lo, hi;
  unsigned mean;
  gray_stats("camera preview", frame, (size_t)w * h, &lo, &hi, &mean);
  printf("camera: frames=%d %dx%d finders=%d long=%d\n", frames, w, h,
         qrscan_finders(), long_exp ? 1 : 0);
  write_file("/tmp/goldfish/cam_preview.gray", frame, (size_t)w * h);
  if (!found)
    printf("camera QR: none (finders=%d)\n", qrscan_finders());

  int sw = 0, sh = 0;
  size_t room = 0;
  uint8_t *still = platform_camera_still(&sw, &sh, &room);
  if (still) {
    gray_stats("camera still", still, (size_t)sw * sh, &lo, &hi, &mean);
    printf("camera still: %dx%d room=%zu\n", sw, sh, room);
    write_file("/tmp/goldfish/cam_still.gray", still, (size_t)sw * sh);
    static uint8_t band[96 * 480];
    if (platform_camera_band(0, 96, band)) {
      gray_stats("camera band", band, sizeof(band), &lo, &hi, &mean);
      write_file("/tmp/goldfish/cam_band.gray", band, sizeof(band));
    } else {
      printf("camera band: failed (%s)\n",
             platform_camera_error() ? platform_camera_error() : "no error");
    }
  } else {
    printf("camera still: failed\n");
  }
  platform_camera_still_free();
  platform_camera_stop();
  qrscan_free();
  return 0;
}

static int selftest_sk(const char *pin) {
  uint8_t fp[32] = {0};
  bool is_new = false;
  char err[128] = {0};
  int rc = sk_card_identify(fp, &is_new, err, sizeof(err));
  if (rc != 0) {
    printf("sk identify: failed rc=%d %s\n", rc, err);
    sk_card_close();
    return 1;
  }
  printf("sk identify: ok new=%d fp=", is_new ? 1 : 0);
  for (int i = 0; i < 8; i++)
    printf("%02x", fp[i]);
  printf("\n");
  /* Non-interactive selftest accepts the just-identified card, matching
   * Send PIN on the Check card screen. */
  sk_card_accept_identity();
  rc = sk_card_login(pin ? pin : "123456", err, sizeof(err));
  if (rc != 0) {
    printf("sk login: failed rc=%d %s\n", rc, err);
    sk_card_close();
    return 1;
  }
  printf("sk login: ok\n");
  kern_seedkeeper_card_status_t st;
  kern_seedkeeper_memory_status_t mem;
  memset(&st, 0, sizeof(st));
  memset(&mem, 0, sizeof(mem));
  rc = sk_card_info(&st, &mem, err, sizeof(err));
  if (rc == 0) {
    printf("sk info: ok secrets=%u mem=%u/%u proto=%u.%u applet=%u.%u sc=%d\n",
           (unsigned)mem.nb_secrets, (unsigned)mem.free_memory,
           (unsigned)mem.total_memory, (unsigned)st.protocol_major,
           (unsigned)st.protocol_minor, (unsigned)st.applet_major,
           (unsigned)st.applet_minor, st.needs_secure_channel);
  } else {
    printf("sk info: failed rc=%d %s\n", rc, err);
  }
  kern_seedkeeper_header_t headers[32];
  size_t count = 32;
  rc = sk_card_list(headers, &count, err, sizeof(err));
  if (rc == 0) {
    printf("sk list: ok count=%zu\n", count);
    for (size_t i = 0; i < count; i++)
      printf("  id=%u type=%u label=%.*s\n", (unsigned)headers[i].id,
             (unsigned)headers[i].type, (int)headers[i].label_len,
             (const char *)headers[i].label);
  } else {
    printf("sk list: failed rc=%d %s\n", rc, err);
  }
  SeedEntropy ent;
  memset(&ent, 0, sizeof(ent));
  rc = sk_card_generate_seed(&ent, err, sizeof(err));
  if (rc == 0)
    printf("sk generate: ok len=%zu entropy=", ent.len);
  else
    printf("sk generate: failed rc=%d %s\n", rc, err);
  if (rc == 0) {
    for (size_t i = 0; i < ent.len; i++)
      printf("%02x", ent.bytes[i]);
    printf("\n");
    memset(&ent, 0, sizeof(ent));
  }
  sk_card_close();
  return rc == 0 ? 0 : 1;
}

int goldfish_selftest(int argc, char **argv) {
  if (argc < 1)
    return 2;
  if (strcmp(argv[0], "sha") == 0)
    return selftest_sha();
  if (strcmp(argv[0], "vectors") == 0)
    return selftest_vectors();
  if (strcmp(argv[0], "cam") == 0 || strcmp(argv[0], "camera") == 0)
    return selftest_camera(argc > 1 && strcmp(argv[1], "long") == 0);
  if (strcmp(argv[0], "sk") == 0)
    return selftest_sk(argc > 1 ? argv[1] : nullptr);
  printf("selftest: unknown mode '%s' (sha|vectors|cam|sk)\n", argv[0]);
  return 2;
}
