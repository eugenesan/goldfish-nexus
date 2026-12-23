#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

/* Raw ECDH x coordinate for the SeedKeeper applet's secure channel.
 * peer33 is a compressed public key, priv32 a 32-byte private key.
 *
 * goldfish-nexus: copied from kern-nexus kern/components/libwally-core/
 * kern_wally.c at kern commit 5a0f6cc (helper only; the ESP allocator
 * policy wrapper is not used here).  Works over goldfish's pinned
 * libwally-core 1.6.1 secp256k1-zkp sources. */
int kern_ecdh_raw_x(const unsigned char *peer33, size_t peer33_len,
                    const unsigned char *priv32, size_t priv32_len,
                    unsigned char out[32]);

#ifdef __cplusplus
}
#endif
