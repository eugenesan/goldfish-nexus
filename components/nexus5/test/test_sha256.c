/* Host KAT for the shared SHA-256 facade (crypto_utils.c). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "crypto_utils.h"

static int failures;

static void check(const char *what, const uint8_t got[32], const char *want) {
  static const char hx[] = "0123456789abcdef";
  char hex[65];
  for (int i = 0; i < 32; i++) {
    hex[2 * i] = hx[got[i] >> 4];
    hex[2 * i + 1] = hx[got[i] & 15];
  }
  hex[64] = 0;
  if (strcmp(hex, want) != 0) {
    printf("FAIL %s: got %s want %s\n", what, hex, want);
    failures++;
  }
}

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

int main(void) {
  for (size_t v = 0; v < sizeof(vec) / sizeof(vec[0]); v++) {
    const unsigned char *in = (const unsigned char *)vec[v].input;
    size_t len = strlen(vec[v].input);
    uint8_t got[32];
    char tag[64];

    if (crypto_sha256(in, len, got) != CRYPTO_OK) failures++;
    else {
      snprintf(tag, sizeof(tag), "%s one-shot", vec[v].name);
      check(tag, got, vec[v].want);
    }
    for (size_t chunk = 1; chunk <= 7; chunk++) {
      crypto_sha256_ctx_t c;
      if (crypto_sha256_begin(&c) != CRYPTO_OK) failures++;
      for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off > chunk ? chunk : len - off;
        if (crypto_sha256_update(&c, in + off, n) != CRYPTO_OK) failures++;
      }
      if (crypto_sha256_finish(&c, got) != CRYPTO_OK) failures++;
      else {
        snprintf(tag, sizeof(tag), "%s stream-%zu", vec[v].name, chunk);
        check(tag, got, vec[v].want);
      }
    }
  }
  uint8_t block[1000], got[32];
  memset(block, 'a', sizeof(block));
  crypto_sha256_ctx_t c;
  if (crypto_sha256_begin(&c) != CRYPTO_OK) failures++;
  for (int i = 0; i < 1000; i++)
    if (crypto_sha256_update(&c, block, sizeof(block)) != CRYPTO_OK)
      failures++;
  if (crypto_sha256_finish(&c, got) != CRYPTO_OK) failures++;
  else check("million-a", got,
             "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  if (failures) {
    printf("sha256 test: %d failures\n", failures);
    return 1;
  }
  printf("sha256 test: PASS\n");
  return 0;
}
