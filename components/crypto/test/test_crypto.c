/* Host KATs for the shared crypto facade (components/crypto):
 * SHA-256, SHA-1, HMAC-SHA1, raw AES-128-CBC and BIP340 tagged SHA-256. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto_utils.h"
#include "sha1.h"

static int failures;

static int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static uint8_t *from_hex(const char *hex, size_t *len) {
  size_t n = strlen(hex) / 2;
  uint8_t *out = (uint8_t *)malloc(n ? n : 1);
  if (!out) exit(2);
  for (size_t i = 0; i < n; i++)
    out[i] = (uint8_t)((hexval(hex[2 * i]) << 4) | hexval(hex[2 * i + 1]));
  *len = n;
  return out;
}

static void check_hex(const char *what, const uint8_t *got, size_t n,
                      const char *want) {
  static const char hx[] = "0123456789abcdef";
  char hex[129];
  if (n * 2 + 1 > sizeof(hex)) {
    printf("FAIL %s: length %zu\n", what, n);
    failures++;
    return;
  }
  for (size_t i = 0; i < n; i++) {
    hex[2 * i] = hx[got[i] >> 4];
    hex[2 * i + 1] = hx[got[i] & 15];
  }
  hex[n * 2] = 0;
  if (strcmp(hex, want) != 0) {
    printf("FAIL %s: got %s want %s\n", what, hex, want);
    failures++;
  }
}

static void test_sha256(void) {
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
  for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
    uint8_t got[32];
    size_t len = strlen(vec[i].input);
    if (crypto_sha256((const uint8_t *)vec[i].input, len, got) != CRYPTO_OK)
      failures++;
    else
      check_hex(vec[i].name, got, sizeof(got), vec[i].want);
    for (size_t chunk = 1; chunk <= 7; chunk++) {
      crypto_sha256_ctx_t ctx;
      if (crypto_sha256_begin(&ctx) != CRYPTO_OK) { failures++; break; }
      for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off > chunk ? chunk : len - off;
        if (crypto_sha256_update(&ctx, (const uint8_t *)vec[i].input + off, n) !=
            CRYPTO_OK)
          failures++;
      }
      if (crypto_sha256_finish(&ctx, got) != CRYPTO_OK) failures++;
      char tag[64];
      snprintf(tag, sizeof(tag), "%s stream-%zu", vec[i].name, chunk);
      check_hex(tag, got, sizeof(got), vec[i].want);
    }
  }
  /* Million-a vector, fed in chunks without allocating 1 MB. */
  crypto_sha256_ctx_t ctx;
  uint8_t block[1000];
  memset(block, 'a', sizeof(block));
  uint8_t got[32];
  if (crypto_sha256_begin(&ctx) != CRYPTO_OK) failures++;
  for (int i = 0; i < 1000; i++)
    if (crypto_sha256_update(&ctx, block, sizeof(block)) != CRYPTO_OK)
      failures++;
  if (crypto_sha256_finish(&ctx, got) != CRYPTO_OK) failures++;
  check_hex("million-a", got, sizeof(got),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

static void test_sha1(void) {
  static const struct {
    const char *name;
    const char *input;
    const char *want;
  } vec[] = {
      {"abc", "abc", "a9993e364706816aba3e25717850c26c9cd0d89d"},
      {"448bit", "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
       "84983e441c3bd26ebaae4aa1f95129e5e54670f1"},
  };
  for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
    SHA1_CTX ctx;
    uint8_t got[20];
    SHA1Init(&ctx);
    SHA1Update(&ctx, (const uint8_t *)vec[i].input, (uint32_t)strlen(vec[i].input));
    SHA1Final(got, &ctx);
    check_hex(vec[i].name, got, sizeof(got), vec[i].want);
  }
  SHA1_CTX ctx;
  uint8_t block[1000], got[20];
  memset(block, 'a', sizeof(block));
  SHA1Init(&ctx);
  for (int i = 0; i < 1000; i++) SHA1Update(&ctx, block, sizeof(block));
  SHA1Final(got, &ctx);
  check_hex("million-a", got, sizeof(got),
            "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

static void test_hmac_sha1(void) {
  static const struct {
    const char *name, *key_hex, *data_hex, *want;
  } vec[] = {
      {"rfc2202-1", "0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b",
       "4869205468657265", "b617318655057264e28bc0b6fb378c8ef146be00"},
      {"rfc2202-2", "4a656665",
       "7768617420646f2079612077616e7420666f72206e6f7468696e673f",
       "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"},
      {"rfc2202-3", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
       "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd",
       "125d7342b9ac11cd91a39af48aa17b4f63f175d3"},
      {"rfc2202-4", "0102030405060708090a0b0c0d0e0f10111213141516171819",
       "cdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcd",
       "4c9007f4026250c6bc8414f9bf50c86c2d7235da"},
      {"rfc2202-5", "0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c",
       "546573742057697468205472756e636174696f6e",
       "4c1a03424b55e07fe7f27be1d58bb9324a9a5a04"},
      {"rfc2202-6", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
       "54657374205573696e67204c6172676572205468616e20426c6f636b2d53697a65204b6579202d2048617368204b6579204669727374",
       "aa4ae5e15272d00e95705637ce8a3b55ed402112"},
      {"rfc2202-7", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
       "54657374205573696e67204c6172676572205468616e20426c6f636b2d53697a65204b657920616e64204c6172676572205468616e204f6e6520426c6f636b2d53697a652044617461",
       "e8e99d0f45237d786d6bbaa7965c7808bbff1a91"},
  };
  for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
    size_t kl, dl;
    uint8_t *key = from_hex(vec[i].key_hex, &kl);
    uint8_t *data = from_hex(vec[i].data_hex, &dl);
    uint8_t got[20];
    if (crypto_hmac_sha1(key, kl, data, dl, got) != CRYPTO_OK)
      failures++;
    else
      check_hex(vec[i].name, got, sizeof(got), vec[i].want);
    free(key);
    free(data);
  }
}

static void test_aes_cbc(void) {
  const char *key_hex = "2b7e151628aed2a6abf7158809cf4f3c";
  const char *iv_hex = "000102030405060708090a0b0c0d0e0f";
  const char *pt_hex =
      "6bc1bee22e409f96e93d7e117393172a"
      "ae2d8a571e03ac9c9eb76fac45af8e51"
      "30c81c46a35ce411e5fbc1191a0a52ef"
      "f69f2445df4f9b17ad2b417be66c3710";
  const char *ct_hex =
      "7649abac8119b246cee98e9b12e9197d"
      "5086cb9b507219ee95db113a917678b2"
      "73bed6b8e3c1743b7116e69e22229516"
      "3ff1caa1681fac09120eca307586e1a7";
  size_t kl, il, pl, cl;
  uint8_t *key = from_hex(key_hex, &kl);
  uint8_t *iv0 = from_hex(iv_hex, &il);
  uint8_t *pt = from_hex(pt_hex, &pl);
  uint8_t *ct = from_hex(ct_hex, &cl);
  uint8_t iv[16], out[64];

  memcpy(iv, iv0, 16);
  if (crypto_aes_cbc_encrypt(key, iv, pt, pl, out) != CRYPTO_OK ||
      memcmp(out, ct, cl) != 0 || memcmp(iv, ct + cl - 16, 16) != 0)
    failures++;
  memcpy(iv, iv0, 16);
  if (crypto_aes_cbc_decrypt(key, iv, ct, cl, out) != CRYPTO_OK ||
      memcmp(out, pt, pl) != 0 || memcmp(iv, ct + cl - 16, 16) != 0)
    failures++;

  /* In-place encrypt/decrypt must match. */
  memcpy(iv, iv0, 16);
  memcpy(out, pt, pl);
  if (crypto_aes_cbc_encrypt(key, iv, out, pl, out) != CRYPTO_OK ||
      memcmp(out, ct, cl) != 0 || memcmp(iv, ct + cl - 16, 16) != 0)
    failures++;
  memcpy(iv, iv0, 16);
  if (crypto_aes_cbc_decrypt(key, iv, out, cl, out) != CRYPTO_OK ||
      memcmp(out, pt, pl) != 0 || memcmp(iv, ct + cl - 16, 16) != 0)
    failures++;

  /* Validation and zero-length behavior. */
  memcpy(iv, iv0, 16);
  if (crypto_aes_cbc_encrypt(key, iv, pt, 15, out) != CRYPTO_ERR_INVALID_ARG)
    failures++;
  if (crypto_aes_cbc_encrypt(key, iv, pt, 0, out) != CRYPTO_OK ||
      memcmp(iv, iv0, 16) != 0)
    failures++;

  free(key);
  free(iv0);
  free(pt);
  free(ct);
}

static void test_tagged_hash(void) {
  const uint8_t *tag = (const uint8_t *)"BIP0340/challenge";
  const uint8_t *msg = (const uint8_t *)"goldfish-nexus";
  uint8_t th[32], buf[32 + 32 + 14], got[32];
  if (crypto_sha256(tag, strlen((const char *)tag), th) != CRYPTO_OK)
    failures++;
  memcpy(buf, th, 32);
  memcpy(buf + 32, th, 32);
  memcpy(buf + 64, msg, 14);
  if (crypto_sha256(buf, sizeof(buf), got) != CRYPTO_OK)
    failures++;
  check_hex("bip340 tagged hash", got, sizeof(got),
            "d651610ef31764c0c85ece81bc80a0ded9acc15b5dd95bf2f5a48eb1e0ad6f4b");
}

int main(void) {
  test_sha256();
  test_sha1();
  test_hmac_sha1();
  test_aes_cbc();
  test_tagged_hash();
  if (failures) {
    printf("crypto KAT tests: %d failures\n", failures);
    return 1;
  }
  printf("crypto KAT tests: PASS\n");
  return 0;
}
