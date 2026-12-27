# Shared crypto facade

Files in this directory:

- `crypto_utils.{c,h}` — the shared facade:
  - **SHA-256**: self-contained portable implementation (used by all builds,
    including the upstream RP2350 board environment).
  - **HMAC-SHA1**: RFC 2104 HMAC over `sha1.c`/`sha1.h`; required by the
    SeedKeeper applet secure channel, not for wallet hashing or signatures.
  - **AES-128-CBC**: raw CBC with no padding over libwally-core's `wally_aes`
    block primitive; the IV is updated to the last ciphertext block.
  - `crypto_scrub()` for compiler-proof wiping of secret-bearing buffers.
- `sha1.{c,h}` — Steve Reid's public-domain SHA-1 implementation, vendored
  from https://github.com/clibs/sha1 (master, retrieved 2026-12-26) with
  local changes: compiler-derived endian selection and a volatile wipe helper.
- `test/` — host KATs run from `scripts/run-tests.sh`.

The facade was moved here from `goldfish/firmware/src/app` so the submodule
firmware and the outer `components/` tree share one implementation without
mbedTLS/TF-PSA-Crypto.
