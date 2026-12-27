/* Host tests for the Nexus 5 GPT validation / measurement fail-closed
 * paths.  A synthetic GPT disk image is pointed to via
 * device_verify_set_disk_path(); missing fallback /dev paths make any
 * GPT validation failure surface as ok=0. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "device_verify.h"
#include "wally_bip39.h"

/* Stubbed word-list calls (words4 is not exercised here). */
struct words { int dummy; };
int bip39_get_wordlist(const char *lang, struct words **output) {
  (void)lang; (void)output; return 1;
}
const char *bip39_get_word_by_index(const struct words *w, size_t index) {
  (void)w; (void)index; return NULL;
}

#define SECT 512
#define DISK_SECTORS 256
#define ENTRY_SZ 128
#define NUM_ENTRIES 128
#define TABLE_SECTORS ((NUM_ENTRIES * ENTRY_SZ) / SECT)
#define PRIMARY_HDR_LBA 1
#define PRIMARY_ENT_LBA 2
#define BACKUP_ENT_LBA (DISK_SECTORS - 1 - TABLE_SECTORS)
#define BACKUP_HDR_LBA (DISK_SECTORS - 1)
#define DISK_SIZE ((size_t)DISK_SECTORS * SECT)

static uint8_t image[DISK_SIZE];

static uint32_t crc32_calc(const uint8_t *p, size_t len) {
  uint32_t crc = 0xffffffffu;
  while (len--) {
    crc ^= *p++;
    for (int i = 0; i < 8; i++)
      crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1));
  }
  return ~crc;
}

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put64(uint8_t *p, uint64_t v) {
  for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

typedef struct {
  const char *name;
  uint64_t first, last;
} part_t;

static const part_t base_parts[] = {
    {"sbl1", 34, 34},     {"sbl1b", 35, 35},   {"rpm", 36, 36},
    {"rpmb", 37, 37},     {"tz", 38, 38},      {"tzb", 39, 39},
    {"sdi", 40, 40},      {"aboot", 41, 41},   {"abootb", 42, 42},
    {"laf", 43, 43},      {"misc", 44, 44},    {"boot", 48, 63},
    {"recovery", 64, 79},
};
#define N_BASE_PARTS (sizeof(base_parts) / sizeof(base_parts[0]))

static void put_entry(uint8_t *e, const char *name, uint64_t first,
                      uint64_t last) {
  memset(e, 0, ENTRY_SZ);
  memset(e, 0xA5, 16);          /* type GUID */
  memset(e + 16, 0x5A, 16);     /* unique GUID */
  put64(e + 32, first);
  put64(e + 40, last);
  for (size_t i = 0; name[i] && i < 36; i++) {
    e[56 + 2 * i] = (uint8_t)name[i];
    e[56 + 2 * i + 1] = 0;
  }
}

static void put_gpt_header(uint8_t *h, uint64_t current, uint64_t backup,
                           uint64_t entries_lba, uint32_t entries_crc) {
  memset(h, 0, SECT);
  memcpy(h, "EFI PART", 8);
  put32(h + 8, 0x00010000);
  put32(h + 12, 92);
  put64(h + 24, current);
  put64(h + 32, backup);
  put64(h + 40, 34);
  put64(h + 48, BACKUP_ENT_LBA - 1);
  memset(h + 56, 0x3C, 16);
  put64(h + 72, entries_lba);
  put32(h + 80, NUM_ENTRIES);
  put32(h + 84, ENTRY_SZ);
  put32(h + 88, entries_crc);
  put32(h + 16, 0);
  put32(h + 16, crc32_calc(h, 92));
}

static void put_entries(uint8_t *buf, const part_t *parts, size_t n) {
  memset(buf, 0, NUM_ENTRIES * ENTRY_SZ);
  for (size_t i = 0; i < n; i++)
    put_entry(buf + i * ENTRY_SZ, parts[i].name, parts[i].first,
              parts[i].last);
}

static void put_android_header(uint64_t first_lba) {
  uint8_t *p = image + first_lba * SECT;
  memcpy(p, "ANDROID!", 8);
  put32(p + 8, 4096);    /* kernel size */
  put32(p + 16, 2048);   /* ramdisk size */
  put32(p + 36, 2048);   /* page size */
  /* Nonzero kernel/ramdisk contents so their hashes are distinct. */
  p[2048] = 0x11;
  p[4096] = 0x22;
}

static void build_valid_image(void) {
  memset(image, 0, sizeof(image));
  uint8_t *primary = image + PRIMARY_ENT_LBA * SECT;
  uint8_t *backup = image + BACKUP_ENT_LBA * SECT;
  put_entries(primary, base_parts, N_BASE_PARTS);
  memcpy(backup, primary, NUM_ENTRIES * ENTRY_SZ);
  uint32_t ecrc = crc32_calc(primary, NUM_ENTRIES * ENTRY_SZ);
  put_gpt_header(image + PRIMARY_HDR_LBA * SECT, PRIMARY_HDR_LBA,
                 BACKUP_HDR_LBA, PRIMARY_ENT_LBA, ecrc);
  put_gpt_header(image + BACKUP_HDR_LBA * SECT, BACKUP_HDR_LBA,
                 PRIMARY_HDR_LBA, BACKUP_ENT_LBA, ecrc);
  put_android_header(48);
  put_android_header(64);
}

static void fix_all_crcs(void) {
  uint8_t *primary = image + PRIMARY_ENT_LBA * SECT;
  uint8_t *backup = image + BACKUP_ENT_LBA * SECT;
  uint8_t *ph = image + PRIMARY_HDR_LBA * SECT;
  uint8_t *bh = image + BACKUP_HDR_LBA * SECT;
  uint32_t p_crc = crc32_calc(primary, NUM_ENTRIES * ENTRY_SZ);
  uint32_t b_crc = crc32_calc(backup, NUM_ENTRIES * ENTRY_SZ);
  put32(ph + 88, p_crc);
  put32(ph + 16, 0);
  put32(ph + 16, crc32_calc(ph, 92));
  put32(bh + 88, b_crc);
  put32(bh + 16, 0);
  put32(bh + 16, crc32_calc(bh, 92));
}

static void write_image(const char *path) {
  FILE *f = fopen(path, "wb");
  if (!f) { perror(path); exit(2); }
  if (fwrite(image, 1, sizeof(image), f) != sizeof(image)) {
    perror("fwrite"); exit(2);
  }
  fclose(f);
}

static int all_zero(const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; i++) if (p[i]) return 0;
  return 1;
}

static int failures;
#define CHECK(cond, msg) do { \
  if (!(cond)) { printf("FAIL: %s\n", msg); failures++; } \
} while (0)

static void measure_expect_fail(const char *path, const char *what,
                               int expect_no_recovery) {
  device_verify_set_disk_path(path);
  device_verify_result_t r;
  memset(&r, 0, sizeof(r));
  int rc = device_verify_measure(&r);
  char msg[128];
  snprintf(msg, sizeof(msg), "%s: rc=0 and ok=0", what);
  CHECK(rc == 0 && r.ok == 0, msg);
  if (expect_no_recovery) {
    snprintf(msg, sizeof(msg), "%s: no recovery fingerprint", what);
    CHECK(all_zero(r.recovery_logical_sha, 32), msg);
  }
  uint8_t g[32], rec[32];
  snprintf(msg, sizeof(msg), "%s: light fingerprint refuses", what);
  CHECK(device_verify_light_fingerprint(g, rec) != 0, msg);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s IMAGE_PATH\n", argv[0]);
    return 2;
  }
  const char *path = argv[1];

  build_valid_image();
  write_image(path);
  device_verify_set_disk_path(path);
  device_verify_result_t r;
  memset(&r, 0, sizeof(r));
  CHECK(device_verify_measure(&r) == 0 && r.ok == 1,
        "valid GPT: measurement succeeds");
  CHECK(!all_zero(r.gpt_sha, 32), "valid GPT: gpt hash present");
  CHECK(!all_zero(r.aboot_sha, 32), "valid GPT: aboot hash present");
  CHECK(!all_zero(r.recovery_logical_sha, 32), "valid GPT: recovery hash present");
  CHECK(!all_zero(r.boot_logical_sha, 32), "valid GPT: boot hash present");
  CHECK(!all_zero(r.global_sha, 32), "valid GPT: global fingerprint present");
  uint8_t g[32], rec[32];
  CHECK(device_verify_light_fingerprint(g, rec) == 0,
        "valid GPT: light fingerprint succeeds");
  CHECK(memcmp(g, r.global_sha, 32) == 0 &&
        memcmp(rec, r.recovery_logical_sha, 32) == 0,
        "valid GPT: light matches full measurement");
  {
    const struct { const char *name; const uint8_t *got; const char *want; } gold[] = {
      {"gpt_sha", r.gpt_sha, "89da8bc60dd23f824760174793dbbfb7759f431e542d3767d9d3c9a849c14949"},
      {"aboot_sha", r.aboot_sha, "076a27c79e5ace2a3d47f9dd2e83e4ff6ea8872b3c2218f66c92b89b55f36560"},
      {"bootloader_chain_sha", r.bootloader_chain_sha, "2251e754fc5b56b079fc6a28b850740cb101f1ed0a94ebdad07ab5e4d49b4314"},
      {"boot_logical_sha", r.boot_logical_sha, "575d4980f3317214b8d204cf2b53ae8a1d6ac8ca3ca2dbf6aef25dd8dc94d32f"},
      {"recovery_logical_sha", r.recovery_logical_sha, "575d4980f3317214b8d204cf2b53ae8a1d6ac8ca3ca2dbf6aef25dd8dc94d32f"},
      {"global_sha", r.global_sha, "ce02c0a8f9f1f6af6dadfc380341e35f7ab2d6ef27020970dbf1aca17075f8dc"},
    };
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(gold)/sizeof(gold[0]); i++) {
      char hex[65];
      for (int j = 0; j < 32; j++) {
        hex[2*j] = hx[gold[i].got[j] >> 4];
        hex[2*j+1] = hx[gold[i].got[j] & 15];
      }
      hex[64] = 0;
      if (strcmp(hex, gold[i].want) != 0) {
        printf("FAIL golden %s: got %s want %s\n", gold[i].name, hex, gold[i].want);
        failures++;
      }
    }
  }

  /* Bad primary header CRC. */
  build_valid_image();
  image[PRIMARY_HDR_LBA * SECT + 16] ^= 0xff;
  write_image(path);
  measure_expect_fail(path, "bad primary CRC", 1);

  /* Primary/backup entry arrays differ, both CRCs valid. */
  build_valid_image();
  image[BACKUP_ENT_LBA * SECT + 32] ^= 0x01;   /* first LBA */
  fix_all_crcs();
  write_image(path);
  measure_expect_fail(path, "primary/backup mismatch", 1);

  /* Duplicate partition name with valid CRCs in both tables. */
  build_valid_image();
  {
    uint8_t *pe = image + PRIMARY_ENT_LBA * SECT;
    uint8_t *be = image + BACKUP_ENT_LBA * SECT;
    memcpy(pe + ENTRY_SZ + 56, pe + 56, 72);
    memcpy(be + ENTRY_SZ + 56, be + 56, 72);
  }
  fix_all_crcs();
  write_image(path);
  measure_expect_fail(path, "duplicate partition name", 1);

  /* A name that only the bootloader reads as "recovery" (high byte set). */
  build_valid_image();
  image[PRIMARY_ENT_LBA * SECT + 56 + 1] = 1;
  image[BACKUP_ENT_LBA * SECT + 56 + 1] = 1;
  fix_all_crcs();
  write_image(path);
  measure_expect_fail(path, "non-ASCII partition name", 1);

  /* Duplicate name hidden behind different bytes after the terminator. */
  build_valid_image();
  for (int t = 0; t < 2; t++) {
    uint8_t *ent = image + (t ? BACKUP_ENT_LBA : PRIMARY_ENT_LBA) * SECT;
    memcpy(ent + 128 + 56, ent + 56, 72);
    ent[128 + 56 + 70] = 'x';
  }
  fix_all_crcs();
  write_image(path);
  measure_expect_fail(path, "duplicate name with trailing bytes", 1);

  /* Truncated/missing ANDROID! recovery image. */
  build_valid_image();
  memset(image + 64 * SECT, 0, 64);
  write_image(path);
  measure_expect_fail(path, "missing recovery image", 1);

  /* Missing chain partition (removed from both tables with valid CRCs). */
  build_valid_image();
  {
    part_t fewer[N_BASE_PARTS - 1];
    memcpy(fewer, base_parts, 9 * sizeof(part_t));      /* drop laf (index 9) */
    memcpy(fewer + 9, base_parts + 10, 3 * sizeof(part_t));
    put_entries(image + PRIMARY_ENT_LBA * SECT, fewer, N_BASE_PARTS - 1);
    put_entries(image + BACKUP_ENT_LBA * SECT, fewer, N_BASE_PARTS - 1);
  }
  fix_all_crcs();
  write_image(path);
  measure_expect_fail(path, "missing chain partition", 0);

  unlink(path);
  if (failures) {
    printf("device_verify tests: %d failures\n", failures);
    return 1;
  }
  printf("device_verify tests: PASS\n");
  return 0;
}
