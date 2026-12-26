#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

/* Cryptographically secure random bytes for the SeedKeeper secure channel.
 * On the signer target this reads the Qualcomm hardware RNG (/dev/hwrng),
 * failing closed if it is unavailable; host simulator/test builds may fall
 * back to /dev/urandom.  Never used for seed entropy. */
int seedkeeper_random_bytes(uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif
