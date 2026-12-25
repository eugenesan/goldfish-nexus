/* Host test for every SHA-256 backend used by the firmware:
 *   - mbedTLS one-shot and streaming (device_verify.c, seedkeeper.c)
 *   - PSA one-shot and streaming (crypto_utils.c with GOLDFISH_USE_PSA=1)
 *   - crypto_utils.c plain fallback (upstream RP2350 board env)
 * The same vectors are checked on-device by `--selftest sha`.
 */
#include <psa/crypto.h>
#include <mbedtls/sha256.h>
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
  if (psa_crypto_init() != PSA_SUCCESS) {
    printf("FAIL psa_crypto_init\n");
    return 1;
  }
  for (size_t v = 0; v < sizeof(vec) / sizeof(vec[0]); v++) {
    const unsigned char *in = (const unsigned char *)vec[v].input;
    size_t len = strlen(vec[v].input);
    uint8_t got[32];
    char tag[64];

    if (mbedtls_sha256(in, len, got, 0) != 0) failures++;
    else {
      snprintf(tag, sizeof(tag), "%s mbedtls-one-shot", vec[v].name);
      check(tag, got, vec[v].want);
    }
    for (size_t chunk = 1; chunk <= 7; chunk++) {
      mbedtls_sha256_context ctx;
      mbedtls_sha256_init(&ctx);
      mbedtls_sha256_starts(&ctx, 0);
      for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off > chunk ? chunk : len - off;
        mbedtls_sha256_update(&ctx, in + off, n);
      }
      mbedtls_sha256_finish(&ctx, got);
      mbedtls_sha256_free(&ctx);
      snprintf(tag, sizeof(tag), "%s mbedtls-stream-%zu", vec[v].name, chunk);
      check(tag, got, vec[v].want);
    }
    size_t olen = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, in, len, got, sizeof(got), &olen) !=
            PSA_SUCCESS || olen != 32) {
      printf("FAIL psa-one-shot %s\n", vec[v].name);
      failures++;
    } else {
      snprintf(tag, sizeof(tag), "%s psa-one-shot", vec[v].name);
      check(tag, got, vec[v].want);
    }
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) failures++;
    for (size_t off = 0; off < len; off++)
      if (psa_hash_update(&op, in + off, 1) != PSA_SUCCESS) failures++;
    olen = 0;
    if (psa_hash_finish(&op, got, sizeof(got), &olen) != PSA_SUCCESS || olen != 32) {
      printf("FAIL psa-stream %s\n", vec[v].name);
      failures++;
    } else {
      snprintf(tag, sizeof(tag), "%s psa-stream-1", vec[v].name);
      check(tag, got, vec[v].want);
    }
    if (crypto_sha256(in, len, got) != CRYPTO_OK) failures++;
    else {
      snprintf(tag, sizeof(tag), "%s crypto_plain-one-shot", vec[v].name);
      check(tag, got, vec[v].want);
    }
    crypto_sha256_ctx_t c;
    if (crypto_sha256_begin(&c) != CRYPTO_OK) failures++;
    for (size_t off = 0; off < len; off += 3) {
      size_t n = len - off > 3 ? 3 : len - off;
      if (crypto_sha256_update(&c, in + off, n) != CRYPTO_OK) failures++;
    }
    if (crypto_sha256_finish(&c, got) != CRYPTO_OK) failures++;
    else {
      snprintf(tag, sizeof(tag), "%s crypto_plain-stream-3", vec[v].name);
      check(tag, got, vec[v].want);
    }
  }
  if (failures) {
    printf("sha256 backends test: %d failures\n", failures);
    return 1;
  }
  printf("sha256 backends test: PASS\n");
  return 0;
}
