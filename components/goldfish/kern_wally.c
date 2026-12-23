/* Raw ECDH x coordinate for the SeedKeeper applet's secure channel.
 *
 * goldfish-nexus: helper copied from kern-nexus
 * kern/components/libwally-core/kern_wally.c (kern 5a0f6cc), without
 * the ESP secret-memory allocator policy.  wally_ecdh() hashes the
 * compressed point with SHA-256, but the SeedKeeper applet's secure
 * channel feeds the x coordinate straight into its HMAC-SHA1 key
 * derivation.  Keeping secp256k1 private to this component lets the
 * applet layer stay free of secp256k1 headers. */
#include "kern_wally.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <secp256k1.h>
#include <secp256k1_ecdh.h>

static int ecdh_hash_x(unsigned char *output, const unsigned char *x32,
                       const unsigned char *y32, void *data) {
  (void)y32;
  (void)data;
  memcpy(output, x32, 32);
  return 1;
}

static int fill_random32(unsigned char seed[32]) {
  FILE *f = fopen("/dev/urandom", "rb");
  size_t got = 0;
  if (!f)
    return -1;
  while (got < 32) {
    size_t n = fread(seed + got, 1, 32 - got, f);
    if (!n) {
      fclose(f);
      return -1;
    }
    got += n;
  }
  fclose(f);
  return 0;
}

int kern_ecdh_raw_x(const unsigned char *peer33, size_t peer33_len,
                    const unsigned char *priv32, size_t priv32_len,
                    unsigned char out[32]) {
  /* Per-call context, randomized for side-channel blinding: a shared
   * static context is neither thread-safe nor blinded.  This helper
   * runs on SeedKeeper NFC handshakes only, so the create cost is
   * irrelevant. */
  secp256k1_context *ctx;
  secp256k1_pubkey pub;
  unsigned char seed[32];
  int rc;

  if (!peer33 || peer33_len != 33 || !priv32 || priv32_len != 32 || !out)
    return -1;
  ctx = secp256k1_context_create(SECP256K1_CONTEXT_SIGN |
                                 SECP256K1_CONTEXT_VERIFY);
  if (!ctx)
    return -1;
  if (fill_random32(seed) != 0 || secp256k1_context_randomize(ctx, seed) != 1) {
    secp256k1_context_destroy(ctx);
    return -1;
  }
  {
    volatile unsigned char *p = seed;
    for (size_t i = 0; i < sizeof(seed); i++)
      p[i] = 0;
  }
  rc = -1;
  if (secp256k1_ec_pubkey_parse(ctx, &pub, peer33, 33))
    rc = secp256k1_ecdh(ctx, out, &pub, priv32, ecdh_hash_x, NULL) ? 0 : -1;
  secp256k1_context_destroy(ctx);
  return rc;
}
