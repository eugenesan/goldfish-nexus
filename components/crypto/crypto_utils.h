#pragma once
// Shared crypto facade: SHA-256, HMAC-SHA1 and raw AES-CBC (no padding).
// Moved here from goldfish/firmware/src/app so the Goldfish firmware and the
// Nexus/SeedKeeper/NFC components share one implementation.  SHA-256 is a
// self-contained portable implementation; HMAC-SHA1 uses vendored public-domain
// SHA-1 and AES-CBC uses libwally's raw wally_aes block primitive.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CRYPTO_SHA256_SIZE 32
#define CRYPTO_HMAC_SHA1_SIZE 20
#define CRYPTO_AES_BLOCK_SIZE 16

#define CRYPTO_OK 0
#define CRYPTO_ERR_INVALID_ARG -1
#define CRYPTO_ERR_INTERNAL -2

/* Compiler-proof wipe for secret-bearing buffers. */
void crypto_scrub(void *p, size_t n);

int crypto_sha256(const uint8_t *data, size_t data_len, uint8_t *hash_out);

typedef struct {
  uint64_t align_;
  uint8_t opaque_[512];
  int active_;
} crypto_sha256_ctx_t;

int crypto_sha256_begin(crypto_sha256_ctx_t *ctx);
int crypto_sha256_update(crypto_sha256_ctx_t *ctx, const uint8_t *data,
                         size_t data_len);
int crypto_sha256_finish(crypto_sha256_ctx_t *ctx,
                         uint8_t hash_out[CRYPTO_SHA256_SIZE]);
void crypto_sha256_abort(crypto_sha256_ctx_t *ctx);

/* One-shot HMAC-SHA1 (RFC 2104), used by the SeedKeeper secure channel. */
int crypto_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
                     size_t data_len, uint8_t out[CRYPTO_HMAC_SHA1_SIZE]);

/* Raw AES-128-CBC, no padding.  len must be a multiple of 16.  On success
 * iv is updated in place to the last ciphertext block.  in and out may be
 * the same buffer. */
int crypto_aes_cbc_encrypt(const uint8_t key[16], uint8_t iv[16],
                           const uint8_t *in, size_t len, uint8_t *out);
int crypto_aes_cbc_decrypt(const uint8_t key[16], uint8_t iv[16],
                           const uint8_t *in, size_t len, uint8_t *out);

#ifdef __cplusplus
}
#endif
