#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

/* Raw ECDH x coordinate for the SeedKeeper applet's secure channel.
 * peer33 is a compressed public key, priv32 a 32-byte private key.
 *
 * libwally's wally_ecdh() hashes the compressed point with SHA-256, but the
 * SeedKeeper applet feeds the raw x coordinate into its HMAC-SHA1 key
 * derivation.  This helper provides that raw coordinate over goldfish's
 * pinned libwally-core secp256k1-zkp sources.  (The upstream Goldfish
 * firmware has no SeedKeeper stack; this port adds one, and the ESP secret
 * allocator wrapper from kern-nexus is not used here.) */
int seedkeeper_ecdh_raw_x(const unsigned char *peer33, size_t peer33_len,
                          const unsigned char *priv32, size_t priv32_len,
                          unsigned char out[32]);

#ifdef __cplusplus
}
#endif
