// Shared crypto facade implementation.
//
// SHA-256 is the self-contained portable implementation.  HMAC-SHA1 uses
// vendored public-domain SHA-1 (Steve Reid); AES-CBC uses libwally's raw
// wally_aes block primitive with manual CBC chaining and no padding.
#include "crypto_utils.h"

#include <string.h>
#include <wally_crypto.h>

#include "sha1.h"

void crypto_scrub(void *p, size_t n) {
  volatile uint8_t *v = (volatile uint8_t *)p;
  while (n--)
    *v++ = 0;
}

static void sha1_update_all(SHA1_CTX *ctx, const uint8_t *data, size_t len) {
  while (len) {
    uint32_t n = len > UINT32_MAX ? UINT32_MAX : (uint32_t)len;
    SHA1Update(ctx, data, n);
    data += n;
    len -= n;
  }
}

int crypto_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
                     size_t data_len, uint8_t out[CRYPTO_HMAC_SHA1_SIZE]) {
  if ((!key && key_len) || (!data && data_len) || !out)
    return CRYPTO_ERR_INVALID_ARG;
  uint8_t key_block[64], ipad[64], opad[64], inner[CRYPTO_HMAC_SHA1_SIZE];
  SHA1_CTX ctx;
  memset(key_block, 0, sizeof(key_block));
  if (key_len > sizeof(key_block)) {
    SHA1Init(&ctx);
    sha1_update_all(&ctx, key, key_len);
    SHA1Final(key_block, &ctx);
  } else if (key_len) {
    memcpy(key_block, key, key_len);
  }
  for (size_t i = 0; i < sizeof(key_block); i++) {
    ipad[i] = (uint8_t)(key_block[i] ^ 0x36);
    opad[i] = (uint8_t)(key_block[i] ^ 0x5c);
  }
  SHA1Init(&ctx);
  SHA1Update(&ctx, ipad, sizeof(ipad));
  sha1_update_all(&ctx, data, data_len);
  SHA1Final(inner, &ctx);
  SHA1Init(&ctx);
  SHA1Update(&ctx, opad, sizeof(opad));
  SHA1Update(&ctx, inner, sizeof(inner));
  SHA1Final(out, &ctx);
  crypto_scrub(key_block, sizeof(key_block));
  crypto_scrub(ipad, sizeof(ipad));
  crypto_scrub(opad, sizeof(opad));
  crypto_scrub(inner, sizeof(inner));
  crypto_scrub(&ctx, sizeof(ctx));
  return CRYPTO_OK;
}

static int aes_cbc_common(const uint8_t key[16], uint8_t iv[16],
                          const uint8_t *in, size_t len, uint8_t *out,
                          int decrypt) {
  if (!key || !iv || (!in && len) || (!out && len))
    return CRYPTO_ERR_INVALID_ARG;
  if (len % CRYPTO_AES_BLOCK_SIZE)
    return CRYPTO_ERR_INVALID_ARG;
  if (!len)
    return CRYPTO_OK;
  uint8_t iv_work[16], tmp[16], ct[16];
  memcpy(iv_work, iv, sizeof(iv_work));
  int rc = CRYPTO_OK;
  for (size_t off = 0; off < len; off += CRYPTO_AES_BLOCK_SIZE) {
    if (!decrypt) {
      for (size_t i = 0; i < CRYPTO_AES_BLOCK_SIZE; i++)
        tmp[i] = (uint8_t)(in[off + i] ^ iv_work[i]);
      if (wally_aes(key, 16, tmp, sizeof(tmp), AES_FLAG_ENCRYPT, out + off,
                    CRYPTO_AES_BLOCK_SIZE) != WALLY_OK) {
        rc = CRYPTO_ERR_INTERNAL;
        break;
      }
      memcpy(iv_work, out + off, CRYPTO_AES_BLOCK_SIZE);
    } else {
      memcpy(ct, in + off, sizeof(ct));
      if (wally_aes(key, 16, ct, sizeof(ct), AES_FLAG_DECRYPT, tmp,
                    sizeof(tmp)) != WALLY_OK) {
        rc = CRYPTO_ERR_INTERNAL;
        break;
      }
      for (size_t i = 0; i < CRYPTO_AES_BLOCK_SIZE; i++)
        out[off + i] = (uint8_t)(tmp[i] ^ iv_work[i]);
      memcpy(iv_work, ct, CRYPTO_AES_BLOCK_SIZE);
    }
  }
  if (rc == CRYPTO_OK)
    memcpy(iv, iv_work, sizeof(iv_work));
  crypto_scrub(iv_work, sizeof(iv_work));
  crypto_scrub(tmp, sizeof(tmp));
  crypto_scrub(ct, sizeof(ct));
  return rc;
}

int crypto_aes_cbc_encrypt(const uint8_t key[16], uint8_t iv[16],
                           const uint8_t *in, size_t len, uint8_t *out) {
  return aes_cbc_common(key, iv, in, len, out, 0);
}

int crypto_aes_cbc_decrypt(const uint8_t key[16], uint8_t iv[16],
                           const uint8_t *in, size_t len, uint8_t *out) {
  return aes_cbc_common(key, iv, in, len, out, 1);
}


typedef struct {
  uint32_t h[8];
  uint64_t total;
  uint8_t buf[64];
  size_t used;
} sha256_state_t;

_Static_assert(sizeof(sha256_state_t) <=
                   sizeof(((crypto_sha256_ctx_t *)0)->opaque_),
               "crypto_sha256_ctx_t opaque storage too small");

static const uint32_t K256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
    0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
    0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
    0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
    0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
    0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
    0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
    0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

static uint32_t ror32(uint32_t x, int n) {
  return (x >> n) | (x << (32 - n));
}

static void sha256_block(sha256_state_t *s, const uint8_t *p) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++)
    w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
           ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
  uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = h + S1 + ch + K256[i] + w[i];
    uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + maj;
    h = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
  s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static sha256_state_t *sha_state(crypto_sha256_ctx_t *ctx) {
  return (sha256_state_t *)ctx->opaque_;
}

static void sha256_init(sha256_state_t *s) {
  static const uint32_t iv[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                                 0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                                 0x1f83d9abu, 0x5be0cd19u};
  memcpy(s->h, iv, sizeof(iv));
  s->total = 0;
  s->used = 0;
}

static void sha256_update_state(sha256_state_t *s, const uint8_t *data,
                                size_t len) {
  s->total += len;
  while (len) {
    size_t n = 64 - s->used;
    if (n > len) n = len;
    memcpy(s->buf + s->used, data, n);
    s->used += n;
    data += n;
    len -= n;
    if (s->used == 64) {
      sha256_block(s, s->buf);
      s->used = 0;
    }
  }
}

static void sha256_final_state(sha256_state_t *s, uint8_t out[32]) {
  uint64_t bits = s->total * 8;
  uint8_t pad[72];
  size_t padlen = (s->used < 56) ? 56 - s->used : 120 - s->used;
  memset(pad, 0, sizeof(pad));
  pad[0] = 0x80;
  uint8_t lenbe[8];
  for (int i = 0; i < 8; i++) lenbe[i] = (uint8_t)(bits >> (56 - 8 * i));
  sha256_update_state(s, pad, padlen);
  s->total -= padlen; /* length bytes below are not message data */
  sha256_update_state(s, lenbe, 8);
  for (int i = 0; i < 8; i++) {
    out[i * 4] = (uint8_t)(s->h[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
    out[i * 4 + 3] = (uint8_t)s->h[i];
  }
}

int crypto_sha256(const uint8_t *data, size_t data_len, uint8_t *hash_out) {
  crypto_sha256_ctx_t ctx;
  if (!data || !hash_out)
    return CRYPTO_ERR_INVALID_ARG;
  crypto_sha256_begin(&ctx);
  crypto_sha256_update(&ctx, data, data_len);
  return crypto_sha256_finish(&ctx, hash_out);
}

int crypto_sha256_begin(crypto_sha256_ctx_t *ctx) {
  if (!ctx)
    return CRYPTO_ERR_INVALID_ARG;
  memset(ctx, 0, sizeof(*ctx));
  sha256_init(sha_state(ctx));
  ctx->active_ = 1;
  return CRYPTO_OK;
}

int crypto_sha256_update(crypto_sha256_ctx_t *ctx, const uint8_t *data,
                         size_t data_len) {
  if (!ctx || !ctx->active_ || (!data && data_len > 0))
    return CRYPTO_ERR_INVALID_ARG;
  if (data_len)
    sha256_update_state(sha_state(ctx), data, data_len);
  return CRYPTO_OK;
}

int crypto_sha256_finish(crypto_sha256_ctx_t *ctx,
                         uint8_t hash_out[CRYPTO_SHA256_SIZE]) {
  if (!ctx || !ctx->active_ || !hash_out)
    return CRYPTO_ERR_INVALID_ARG;
  sha256_final_state(sha_state(ctx), hash_out);
  crypto_scrub(ctx, sizeof(*ctx));
  return CRYPTO_OK;
}

void crypto_sha256_abort(crypto_sha256_ctx_t *ctx) {
  if (ctx && ctx->active_) crypto_scrub(ctx, sizeof(*ctx));
}

