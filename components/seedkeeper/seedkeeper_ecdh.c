/* Raw ECDH x coordinate for the SeedKeeper applet's secure channel.
 *
 * goldfish-nexus: this helper originated as kern-nexus's kern_wally.c
 * (kern 5a0f6cc), without the ESP secret-memory allocator policy, and is
 * kept because the SeedKeeper applet needs the raw x coordinate while
 * libwally's wally_ecdh() hashes the point first.  Keeping secp256k1
 * private to the SeedKeeper component leaves the applet layer free of
 * secp256k1 headers.  Context blinding randomness comes from
 * seedkeeper_random_bytes() (hardware RNG on the target). */
#include "seedkeeper_ecdh.h"
#include "seedkeeper_random.h"

#include <stdbool.h>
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

int seedkeeper_ecdh_raw_x(const unsigned char *peer33, size_t peer33_len,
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
  if (seedkeeper_random_bytes(seed, sizeof(seed)) != 0 ||
      secp256k1_context_randomize(ctx, seed) != 1) {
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
