/* The host crypto KAT links only libwally's src/aes.c (wally_aes) instead of
 * rebuilding the whole amalgamation.  wally_aes calls wally_clear() internally;
 * the remaining unresolved symbols in aes.c belong to the unused
 * wally_aes_cbc_with_ecdh_key path and are dropped by --gc-sections. */
#include <stddef.h>

void wally_clear(void *p, size_t len) {
  volatile unsigned char *v = (volatile unsigned char *)p;
  while (len--)
    *v++ = 0;
}
