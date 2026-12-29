# components/seedkeeper

The SeedKeeper/Satochip applet layer.  It speaks APDUs through
`seedkeeper_transport.h` and does not know which NFC frontend is behind it:

```c
typedef struct {
  int (*transmit)(void *ctx, const uint8_t *apdu, size_t apdu_len,
                  uint8_t *resp, size_t *resp_len,
                  uint8_t *sw1, uint8_t *sw2);
  int (*reactivate)(void *ctx);   /* optional */
} kern_seedkeeper_transport_t;
```

The plaintext protocol (P1=0x01) is the one SeedSigner writes and reads.
The applet v0.1 secure channel (INS 0x81/0x82) is implemented for cards
that report `needs_secure_channel`; it is on by default and can be built
out with `-DSEEDKEEPER_SECURE_CHANNEL=0`.

Ported from `krux-nexus/krux/src/krux/seedkeeper.py`:

* CLA `0xB0`; AID ASCII `"SeedKeeper"`;
* SELECT `00 A4 04 00 0A 53 65 65 64 4B 65 65 70 65 72`;
* INS: `2A` SETUP, `42` VERIFY_PIN, `44` CHANGE_PIN, `46` UNBLOCK_PIN,
  `3C` GET_STATUS, `A0` GENERATE_MASTERSEED, `A1` IMPORT_SECRET,
  `A2` EXPORT_SECRET, `A3` GENERATE_RANDOM_SECRET, `A5` RESET_SECRET,
  `A6` LIST_HEADERS, `A7` SEEDKEEPER_STATUS;
* 15-byte header + label; 128-byte import chunks; `9C12` ends a header walk;
* PIN 4..16; `63Cx` = wrong credential with tries left (`63C0` means zero
  tries left/blocked); `9C0C` = blocked; `9C07` = setup already done;
  `FF00` = applet reset itself to factory; `6A82` = no applet;
* GET_STATUS: `pin_tries_left` (byte 4), `puk_tries_left` (byte 5),
  `setup_done` (byte 10), `needs_secure_channel` (byte 11);
* secret types `0x10/0x30/0x90/0xC0/0xC1`; subtype `0x01` = masterseed
  carrying BIP39 entropy, wordlist and passphrase;
* plaintext export `P1=0x01` is SeedSigner-compatible.

## Card maintenance (setup, Change PIN, factory reset)

The same applet layer and session code expose the v0.2 maintenance commands,
all inside the existing `0x81/0x82` secure-channel envelope (the downgrade
refusal covers `0x2A/0x44/0x46` too; `needs_secure_channel=0` cards are
refused before any of these run):

* **First-time setup (`INS 0x2A`)**: only on a blank applet (`setup_done=0`;
  a freshly GP-installed applet or one wiped by v0.2 factory reset). The
  applet accepts only SETUP in that state; it is not a PIN change from the
  legacy `Muscle00` value. `seedkeeper_setup_card()` sends the exact
  Krux/pysatochip layout (legacy default pin field, `pin_tries=5`,
  `ublk_tries=1`, user PIN, three independent 16-byte random values for PUK0,
  dummy PIN1 and dummy PUK1, RFU/ACL bytes). The three random values come
  from the existing `seedkeeper_random.h` source (`/dev/hwrng` on target,
  fail-closed; host/sim fallback). If randomness is unavailable setup aborts
  with `SEEDKEEPER_ERR_RANDOM` before sending any APDU — never a known or
  deterministic fallback PUK. The caller then logs in with VERIFY_PIN.
  A blank applet refuses the `0xAD` liveness command (`9C04`), so blank-card
  identify relies on the fresh `0x81` handshake and the user's Check-card
  confirmation before SETUP.
* **Change PIN (`INS 0x44`)**: data `[len(old)][old][len(new)][new]`, both
  lengths policy-checked locally and by the applet before any try is touched.
  Secrets are untouched. Wrong old PIN burns one try (`63Cx`), `9C0C` when
  already blocked; no automatic retry. This is also how a host-provisioned
  card with public default PIN `123456` is secured on the signer.
* **Factory reset (v0.2 burn)**: requires `setup_done=1` and protocol `>= 0.2`
  (v0.1's legacy `0xFF` remove/reinsert sequence is future work). The reset
  is user-prompted only: wrong PIN entries burn PIN tries to blocked
  (`9C0C`/`63C0`), then wrong PUK entries burn the PUK tries; at zero PUK
  tries the applet resets to factory and answers `FF00` (secrets, label, NFC
  policy and setup state wiped; logs/authentikey survive). A correct PIN or
  correct PUK during the loop aborts; the session re-derives stage/tries from
  GET_STATUS on entry so an interrupted reset resumes. Counter-burning
  commands are never blindly resent on link loss; GET_STATUS is re-read
  instead. After `FF00` the session confirms `setup_done=0`; the card can then
  be set up again. There is no standalone PIN-unblock UI in Goldfish:
  `0x46` is used only as this reset-burn primitive.

**Discarded random PUK rationale / known-PUK warning:** the PUK is generated
randomly and discarded, with `ublk_tries=1`, so the user cannot recover the
PIN; forgetting it means factory reset (secrets lost, card reusable). This is
intentional upstream behavior: a known PUK would let an attacker cycle
PIN-unblock -> retry forever instead of triggering the wipe. Factory reset
uses the PUK's counter as the wipe trigger; on cards set up by this tree the
first PUK-stage entry (any 4-16 chars) reaches `FF00`. Do not provision cards
elsewhere with a guessable/known PUK if you rely on that wipe protection.
**Change PIN is never done through reset:** reset+re-setup destroys every
secret; `0x44` preserves them.

Host provisioning (GP install + default PIN `123456`, then secure on the
signer) is documented in [`docs/seedkeeper-provisioning.md`](../../docs/seedkeeper-provisioning.md);
the script is host-only and never shipped to the target.

`seedkeeper.c` also packs/unpacks the BIP39 Masterseed payload and describes
status words.  Fingerprints use the shared crypto_utils SHA-256.

```sh
cd components/seedkeeper/test
make test
# seedkeeper: checks passed
```

The mock transport tests cover select/PIN/status/list/import/export/reset,
the BIP39 payload, malformed responses and lost-command retry.  They build
with the secure channel off, so they need only the shared crypto facade; the
firmware build compiles the secure path (libwally AES/SHA-1 + `seedkeeper_ecdh.c`'s raw-ECDH helper).
Session/blinding randomness uses `/dev/hwrng` on the signer target (fails
closed if absent) and falls back to `/dev/urandom` only in host/sim builds;
it is never used for seed entropy.

## Card authentikey (verified against hardware 2026-12-07)

Host probing over a USB CCID reader (direct APDUs, no PC/SC daemon)
against a real SeedKeeper card established the 0x81 response format:

```
len16 ‖ cardEphemeralX ‖ len16 ‖ sig1(DER) ‖ len16 ‖ sig2(DER) ‖ len16 ‖ authentikeyX
```

- `sig1`: ephemeral self-signature over `SHA256(0x0020‖cardX)`.
- `sig2`: authentikey signature over `SHA256(transcript prefix)`
  (everything before sig2), the same formula pysatochip verifies
  against the registered authentikey.
- Trailing field: the authentikey X coordinate in clear, constant
  across sessions.  Our card: `79a5fb39162ff84e61c4c821a469cb59714f10be1176376d5fe4270d11753938`.

`seedkeeper.c` recovers the authentikey from sig2, pins it by
SHA256 fingerprint (TOFU enrollment at `/data/kern/seedkeeper_authfp`,
enforced thereafter), and verifies export signatures (authentikey
over `header‖secret`) plus the header fingerprint.  Applet secure-
channel responses carry **no MAC** (body is `iv‖len‖ciphertext`
only; verified on-card) — the unwrap verifies a MAC only if present
and always checks the response counter's monotonicity.

Per-card uniqueness of the authentikey is inferred (upstream PKI
binds per-card certificates to the CPLC serial) but not yet directly
observed on two initialized cards: a second, same-batch card turned
out to be a blank JCOP with no applet installed.  CPLC serials read
via GP GET DATA (`80 CA 9F 7F`) differ per chip (card 1 serial region
`31553333353439`, card 2 `3235333333533438`); re-run the authentikey
comparison once card 2 is personalized.

The component has an `idf_component_register()` and can be built by
ESP-IDF; other ports may link the same sources directly.

## Plaintext mode policy

A card that does not report `needs_secure_channel` speaks plaintext
(P1=0x01, SeedSigner-compatible). Plaintext is **never** used for PIN
or secret operations in the shipped UI: the component latches
`sc_required` on (permanently for the session once a secure-channel
card is seen, via `seedkeeper_require_secure_channel()`), sensitive
commands are refused when secure channel is required but the card is
in plaintext mode, and the pages refuse plaintext cards outright
before any PIN is sent. `SEEDKEEPER_SECURE_CHANNEL` defaults on; the
plaintext builders remain only for SELECT/status handling and the
SC=0 host mock tests.

## goldfish-nexus port
Copied from kern-nexus `0da2c36` (see `docs/design.md`); secure channel
is enabled in simulator and Nexus builds.  The C tests use
`GOLDFISH_NEXUS_TMP`/`GOLDFISH_NEXUS_DEPS` roots; headers are `extern "C"`
for the Goldfish C++ UI.  Card PIN is 4..16 printable characters.
