#if defined(KERN_NFC_BACKEND_MOCK)
/* goldfish-nexus: virtual SeedKeeper card backend for the host simulator.
 *
 * This is an in-process emulation of the SeedKeeper applet v0.1 at the
 * APDU/NFC backend boundary (kern_nfc_reader_ops_t), so the same UI and
 * SeedKeeper stack run without hardware and exercise the secure channel
 * (INS 0x81/0x82), authentikey recovery and export signatures.  It is not
 * a security component: the keys and randomness are test-only.
 */
#include "nfc_mock.h"

#include <fcntl.h>
#include <secp256k1.h>
#include <secp256k1_ecdh.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "seedkeeper.h"
#include "crypto_utils.h"

#define MOCK_TRACE(...) do { if (getenv("GOLDFISH_NFC_MOCK_TRACE")) fprintf(stderr, "[mock] " __VA_ARGS__); } while (0)

#define MOCK_MAX_SECRETS 16
#define MOCK_SECRET_CAP 600
#define MOCK_CHUNK 128

typedef struct {
  uint16_t id;
  uint8_t type;
  uint8_t subtype;
  uint8_t export_rights;
  char label[SEEDKEEPER_MAX_LABEL + 1];
  uint8_t data[MOCK_SECRET_CAP];
  size_t len;
} mock_secret_t;

typedef struct {
  mock_secret_t secrets[MOCK_MAX_SECRETS];
  int count;
  int initialised;
  int setup_done;
  int pin_valid;
  int pin_tries;
  int puk_tries;
  char pin[SEEDKEEPER_PIN_MAX + 1];
  uint8_t puk[16];
  size_t puk_len;
  uint16_t next_id;
  int list_index;
  int import_open;
  uint16_t import_id;
  uint8_t import_header[80];
  size_t import_header_len;
  uint8_t import_data[MOCK_SECRET_CAP];
  size_t import_len;
  size_t import_padded;
  int export_open;
  uint16_t export_id;
  size_t export_offset;
  size_t export_total;
  uint8_t export_header[80];
  size_t export_header_len;
  uint32_t generated;
  /* Secure channel state. */
  int secure_ready;
  uint8_t session_key[16];
  uint8_t mac_key[20];
  uint32_t last_client_counter;
  uint32_t resp_counter;
} mock_card_t;

static mock_card_t cards[2];
static int active_card;
#define card (cards[active_card])

/* Fault injection for the e2e worker/cancel/swap/replay tests. */
static void mock_init(void);
static int mock_delay_ms;
static volatile int mock_cancelled;
static int mock_drop_after_login;
static int mock_swap_on_drop;
static int mock_login_seen;
static int mock_drop_done;
static int mock_replay_on;
static int mock_drop_next_armed;
static int mock_drop_next_swap;
static int mock_replay_have;
static uint8_t mock_replay_buf[512];
static size_t mock_replay_len;
static int mock_pin_sent[2];
static int mock_saves[2];
static int mock_deletes[2];

void kern_nfc_mock_delay(int ms) { mock_delay_ms = ms; }
void kern_nfc_mock_drop_after_login(int swap) {
  mock_drop_after_login = 1;
  mock_swap_on_drop = swap != 0;
  mock_login_seen = 0;
  mock_drop_done = 0;
}
void kern_nfc_mock_swap(int idx) { active_card = idx ? 1 : 0; mock_init(); }
void kern_nfc_mock_replay(int on) { mock_replay_on = on != 0 ? 1 : 0; }
void kern_nfc_mock_drop_next(int swap) {
  mock_drop_next_armed = 1;
  mock_drop_next_swap = swap != 0;
}
void kern_nfc_mock_stats(int which, int *pin_sent, int *saves, int *deletes) {
  int w = which ? 1 : 0;
  if (pin_sent) *pin_sent = mock_pin_sent[w];
  if (saves) *saves = mock_saves[w];
  if (deletes) *deletes = mock_deletes[w];
}

static void put_sw(uint8_t *sw1, uint8_t *sw2, uint16_t sw) {
  *sw1 = (uint8_t)(sw >> 8);
  *sw2 = (uint8_t)(sw & 0xFF);
}

static int mock_random(uint8_t *out, size_t len) {
  int fd = open("/dev/urandom", O_RDONLY);
  size_t got = 0;
  if (fd < 0)
    return -1;
  while (got < len) {
    ssize_t n = read(fd, out + got, len - got);
    if (n <= 0) {
      close(fd);
      return -1;
    }
    got += (size_t)n;
  }
  close(fd);
  return 0;
}

static int hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
                     size_t data_len, uint8_t out[20]) {
  return crypto_hmac_sha1(key, key_len, data, data_len, out);
}

static int aes_cbc(const uint8_t key[16], uint8_t iv[16], const uint8_t *in,
                   size_t len, uint8_t *out, int decrypt) {
  return decrypt ? crypto_aes_cbc_decrypt(key, iv, in, len, out)
                 : crypto_aes_cbc_encrypt(key, iv, in, len, out);
}

static int ecdh_hash_x(unsigned char *output, const unsigned char *x32,
                       const unsigned char *y32, void *data) {
  (void)y32;
  (void)data;
  memcpy(output, x32, 32);
  return 1;
}

/* Compute ECDH x between a 65-byte uncompressed peer key and our 32-byte
 * private key. */
static int ecdh_pub65(const uint8_t peer65[65], const uint8_t priv[32],
                      uint8_t out[32]) {
  secp256k1_context *ctx = secp256k1_context_create(
      SECP256K1_CONTEXT_SIGN | SECP256K1_CONTEXT_VERIFY);
  secp256k1_pubkey pub;
  int rc = -1;
  if (!ctx)
    return -1;
  if (secp256k1_ec_pubkey_parse(ctx, &pub, peer65, 65) &&
      secp256k1_ecdh(ctx, out, &pub, priv, ecdh_hash_x, NULL))
    rc = 0;
  secp256k1_context_destroy(ctx);
  return rc;
}

static int pub_from_priv(const uint8_t priv[32], uint8_t pub65[65],
                         uint8_t pub33[33]) {
  secp256k1_context *ctx = secp256k1_context_create(
      SECP256K1_CONTEXT_SIGN | SECP256K1_CONTEXT_VERIFY);
  secp256k1_pubkey pub;
  size_t len = 65;
  int rc = -1;
  if (!ctx)
    return -1;
  if (secp256k1_ec_pubkey_create(ctx, &pub, priv)) {
    if (secp256k1_ec_pubkey_serialize(ctx, pub65, &len, &pub,
                                      SECP256K1_EC_UNCOMPRESSED) &&
        len == 65) {
      len = 33;
      if (secp256k1_ec_pubkey_serialize(ctx, pub33, &len, &pub,
                                        SECP256K1_EC_COMPRESSED) &&
          len == 33)
        rc = 0;
    }
  }
  secp256k1_context_destroy(ctx);
  return rc;
}

/* Sign hash with priv and return a 64-byte compact (r||s) signature, which
 * the SeedKeeper layer accepts everywhere it reads DER or compact. */
static int sign_compact(const uint8_t priv[32], const uint8_t hash[32],
                        uint8_t out64[64]) {
  secp256k1_context *ctx = secp256k1_context_create(
      SECP256K1_CONTEXT_SIGN | SECP256K1_CONTEXT_VERIFY);
  secp256k1_ecdsa_signature sig;
  int rc = -1;
  if (!ctx)
    return -1;
  if (secp256k1_ecdsa_sign(ctx, &sig, hash, priv, NULL, NULL) &&
      secp256k1_ecdsa_signature_serialize_compact(ctx, out64, &sig))
    rc = 0;
  secp256k1_context_destroy(ctx);
  return rc;
}

static int valid_priv(const uint8_t priv[32]) {
  secp256k1_context *ctx = secp256k1_context_create(
      SECP256K1_CONTEXT_SIGN | SECP256K1_CONTEXT_VERIFY);
  int ok = ctx && secp256k1_ec_seckey_verify(ctx, priv);
  if (ctx)
    secp256k1_context_destroy(ctx);
  return ok;
}

/* Fixed test authentikey (deterministic across mock sessions). */
static const uint8_t auth_priv_a[32] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb,
    0xcc, 0xdd, 0xee, 0xff, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd,
    0xef, 0x02, 0x24, 0x46, 0x68, 0x8a, 0xac, 0xce, 0xe0, 0x42};
static const uint8_t auth_priv_b[32] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb,
    0xcc, 0xdd, 0xee, 0xff, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd,
    0xef, 0x02, 0x24, 0x46, 0x68, 0x8a, 0xac, 0xce, 0xe0, 0x43};
#define auth_priv (active_card ? auth_priv_b : auth_priv_a)

static void preload_seed(uint16_t id, const char *label,
                         const uint8_t *seed, size_t seed_len,
                         const uint8_t *entropy, size_t entropy_len) {
  mock_secret_t *s = &card.secrets[card.count++];
  memset(s, 0, sizeof(*s));
  s->id = id;
  s->type = SEEDKEEPER_TYPE_MASTERSEED;
  s->subtype = SEEDKEEPER_SUBTYPE_BIP39;
  s->export_rights = SEEDKEEPER_EXPORT_PLAINTEXT_ALLOWED;
  snprintf(s->label, sizeof(s->label), "%s", label);
  size_t payload_len = 0;
  if (seedkeeper_pack_bip39(seed, seed_len, entropy, entropy_len, "",
                            s->data, sizeof(s->data), &payload_len) != 0)
    payload_len = 0;
  s->len = payload_len;
}

static void fill_default_puk(uint8_t puk[16]) {
  for (int i = 0; i < 16; i++)
    puk[i] = (uint8_t)(0x5a + i * 7);
}

static void mock_init(void) {
  if (card.initialised)
    return;
  card.initialised = 1;
  card.setup_done = 1;
  card.pin_tries = 5;
  card.puk_tries = 1;
  card.puk_len = 16;
  fill_default_puk(card.puk);
  card.next_id = 1;
  snprintf(card.pin, sizeof(card.pin), "%s",
           getenv("GOLDFISH_NFC_MOCK_PIN") ? getenv("GOLDFISH_NFC_MOCK_PIN")
                                           : "123456");
  /* Preloaded 12-word seed: BIP39 entropy all zero = "abandon ... about".
   * Its BIP39 master seed (passphrase empty) is the standard test vector. */
  static const uint8_t vector_seed[64] = {
      0x5e, 0xb0, 0x0b, 0xbd, 0xdc, 0xf0, 0x69, 0x08, 0x48, 0x89, 0xa8,
      0xab, 0x91, 0x55, 0x56, 0x81, 0x65, 0xf5, 0xc4, 0x53, 0xcc, 0xb8,
      0x5e, 0x70, 0x81, 0x1a, 0xae, 0xd6, 0xf6, 0xda, 0x5f, 0xc1, 0x9a,
      0x5a, 0xc4, 0x0b, 0x38, 0x9c, 0xd3, 0x70, 0xd0, 0x86, 0x20, 0x6d,
      0xec, 0x8a, 0xa6, 0xc4, 0x3d, 0xae, 0xa6, 0x69, 0x0f, 0x20, 0xad,
      0x3d, 0x8d, 0x48, 0xb2, 0xd2, 0xce, 0x9e, 0x38, 0xe4};
  /* Preloaded 24-word seed (mixed lengths, fits two Standard disk sides):
   * "grunt spoon bleak can blush warm farm fame country file argue melody
   *  future version donor best property labor style sign oppose mixture
   *  air weapon". Its BIP39 entropy and empty-passphrase seed are fixed. */
  static const uint8_t vector_seed_24[64] = {
      0xb1, 0x77, 0x74, 0x5c, 0x50, 0x8b, 0xa7, 0xa6, 0xdd, 0x6d, 0xbd, 0xcc,
      0xa9, 0xe3, 0xe7, 0x25, 0xbb, 0xdf, 0x5d, 0x62, 0xcf, 0xc3, 0xe3, 0x04,
      0xbf, 0x36, 0xcb, 0x90, 0x25, 0xcf, 0x58, 0x1a, 0x11, 0xe7, 0x6c, 0xc9,
      0x88, 0x40, 0x28, 0xca, 0x01, 0xbd, 0x13, 0x7e, 0x00, 0x30, 0x1d, 0x8d,
      0x6d, 0x0d, 0xdc, 0xb3, 0x98, 0xd7, 0x42, 0xd2, 0x23, 0x23, 0xa3, 0xa2,
      0x56, 0xff, 0x68, 0x56};
  static const uint8_t entropy_24[32] = {
      0x67, 0x3a, 0x50, 0x5e, 0x10, 0x71, 0x89, 0xee, 0x54, 0xca, 0x93, 0x31,
      0x0a, 0xc4, 0x2e, 0x45, 0x45, 0xe9, 0xe5, 0x90, 0x50, 0xaa, 0xac, 0x6f,
      0x8b, 0x5f, 0x64, 0x29, 0xb9, 0x1c, 0x81, 0x5f};
  uint8_t entropy_12[16] = {0};
  preload_seed(1, "Sim seed 12", vector_seed, sizeof(vector_seed),
               entropy_12, sizeof(entropy_12));
  preload_seed(2, "Sim seed 24", vector_seed_24, sizeof(vector_seed_24),
               entropy_24, sizeof(entropy_24));
  card.next_id = 3;
}

void kern_nfc_mock_reset(void) {
  memset(cards, 0, sizeof(cards));
  active_card = 0;
  mock_delay_ms = 0;
  mock_cancelled = 0;
  mock_drop_after_login = 0;
  mock_swap_on_drop = 0;
  mock_login_seen = 0;
  mock_drop_done = 0;
  mock_replay_on = 0;
  mock_drop_next_armed = 0;
  mock_drop_next_swap = 0;
  mock_replay_have = 0;
  mock_replay_len = 0;
  memset(mock_pin_sent, 0, sizeof(mock_pin_sent));
  memset(mock_saves, 0, sizeof(mock_saves));
  memset(mock_deletes, 0, sizeof(mock_deletes));
  mock_init();
}

static void mock_card_blank(mock_card_t *c) {
  memset(c, 0, sizeof(*c));
  c->initialised = 1;
  c->setup_done = 0;
  c->next_id = 1;
}

void kern_nfc_mock_blank(void) {
  memset(cards, 0, sizeof(cards));
  active_card = 0;
  mock_card_blank(&cards[0]);
  mock_card_blank(&cards[1]);
  mock_delay_ms = 0;
  mock_cancelled = 0;
  mock_drop_after_login = 0;
  mock_swap_on_drop = 0;
  mock_login_seen = 0;
  mock_drop_done = 0;
  mock_replay_on = 0;
  mock_drop_next_armed = 0;
  mock_drop_next_swap = 0;
  mock_replay_have = 0;
  mock_replay_len = 0;
  memset(mock_pin_sent, 0, sizeof(mock_pin_sent));
  memset(mock_saves, 0, sizeof(mock_saves));
  memset(mock_deletes, 0, sizeof(mock_deletes));
}

void kern_nfc_mock_set_tries(int pin_tries, int puk_tries) {
  mock_init();
  card.pin_tries = pin_tries;
  card.puk_tries = puk_tries;
}

void kern_nfc_mock_get_status(int which, int *setup_done, int *pin_tries,
                              int *puk_tries, int *secrets) {
  int idx = which ? 1 : 0;
  if (idx == active_card)
    mock_init();
  mock_card_t *c = &cards[idx];
  if (setup_done) *setup_done = c->setup_done;
  if (pin_tries) *pin_tries = c->setup_done ? c->pin_tries : 0;
  if (puk_tries) *puk_tries = c->setup_done ? c->puk_tries : 0;
  if (secrets) *secrets = c->count;
}

static void mock_reset_factory(void) {
  card.secrets[0].id = 0;
  memset(card.secrets, 0, sizeof(card.secrets));
  card.count = 0;
  card.next_id = 1;
  card.setup_done = 0;
  card.pin_valid = 0;
  card.pin_tries = 5;
  card.puk_tries = 0;
  card.puk_len = 0;
  memset(card.puk, 0, sizeof(card.puk));
  snprintf(card.pin, sizeof(card.pin), "%s", "Muscle00");
  card.list_index = 0;
  card.import_open = 0;
  card.export_open = 0;
}

static mock_secret_t *find_secret(uint16_t id) {
  for (int i = 0; i < card.count; i++)
    if (card.secrets[i].id == id)
      return &card.secrets[i];
  return NULL;
}

static size_t write_header(uint8_t *out, const mock_secret_t *s) {
  size_t label_len = strlen(s->label);
  uint8_t digest[32];
  memset(out, 0, 15 + label_len);
  out[0] = (uint8_t)(s->id >> 8);
  out[1] = (uint8_t)(s->id & 0xFF);
  out[2] = s->type;
  out[3] = 0x01;
  out[4] = s->export_rights;
  crypto_sha256(s->data, s->len, digest);
  memcpy(out + 8, digest, SEEDKEEPER_FINGERPRINT_SIZE);
  out[12] = s->subtype;
  out[14] = (uint8_t)label_len;
  memcpy(out + 15, s->label, label_len);
  return 15 + label_len;
}

static int fingerprint_of(const uint8_t *data, size_t len, uint8_t out[4]) {
  uint8_t digest[32];
  crypto_sha256(data, len, digest);
  memcpy(out, digest, 4);
  return 0;
}

/* Execute an applet command (the inner APDU after secure-channel unwrap).
 * Returns body length; *sw carries the applet status word. */
static size_t applet_command(uint8_t ins, uint8_t p1, uint8_t p2,
                             const uint8_t *data, size_t len, uint8_t *resp,
                             size_t cap, uint16_t *sw) {
  size_t out = 0;
  *sw = 0x9000;

  if (ins == 0xA4) { /* SELECT: resets session state */
    static const uint8_t aid[10] = {'S', 'e', 'e', 'd', 'K', 'e', 'e',
                                    'p', 'e', 'r'};
    card.pin_valid = 0;
    card.secure_ready = 0;
    card.last_client_counter = 0;
    card.resp_counter = 0;
    memset(card.session_key, 0, sizeof(card.session_key));
    memset(card.mac_key, 0, sizeof(card.mac_key));
    card.list_index = 0;
    card.export_open = 0;
    card.import_open = 0;
    if (len < sizeof(aid) || memcmp(data, aid, sizeof(aid)) != 0) {
      *sw = SEEDKEEPER_SW_APPLET_NOT_FOUND;
      return 0;
    }
    if (cap < 14)
      return 0;
    resp[0] = 0x6F;
    resp[1] = 0x0B;
    resp[2] = 0x84;
    resp[3] = 0x0A;
    memcpy(resp + 4, aid, 10);
    return 14;
  }

  if (ins == 0x3C) { /* GET_STATUS */
    if (cap < 13)
      return 0;
    resp[0] = 0x00; /* protocol major */
    resp[1] = 0x02; /* protocol minor */
    resp[2] = 0x00; /* applet major */
    resp[3] = 0x01; /* applet minor */
    resp[4] = card.setup_done ? (uint8_t)card.pin_tries : 0;
    resp[5] = card.setup_done ? (uint8_t)card.puk_tries : 0;
    resp[6] = 0;
    resp[7] = 0;
    resp[8] = 0;
    resp[9] = 1;
    resp[10] = card.setup_done ? 1 : 0;
    resp[11] = 1; /* needs secure channel */
    resp[12] = 0;
    return 13;
  }

  if (ins == 0xFF)
    return 0;

  /* All other commands require a secure channel and a session. */
  if (!card.secure_ready) {
    *sw = 0x9C21; /* secure channel not initialized */
    return 0;
  }

  if (ins == SEEDKEEPER_INS_SETUP) { /* INS 0x2A */
    if (p1 != 0 || p2 != 0) {
      *sw = 0x6A86;
      return 0;
    }
    if (card.setup_done) {
      *sw = SEEDKEEPER_SW_SETUP_ALREADY_DONE;
      return 0;
    }
    size_t pos = 0;
    if (len < 9 || data[pos++] != 0x08 ||
        memcmp(data + pos, "Muscle00", 8) != 0)
      goto bad_setup;
    pos += 8;
    if (pos + 3 > len || data[pos++] != SEEDKEEPER_PIN_TRIES_DEFAULT ||
        data[pos++] != 0x01)
      goto bad_setup;
    {
      uint8_t pin_len = data[pos++];
      if (pin_len < SEEDKEEPER_PIN_MIN || pin_len > SEEDKEEPER_PIN_MAX ||
          pos + pin_len + 1 > len)
        goto bad_setup;
      const uint8_t *pinp = data + pos;
      pos += pin_len;
      uint8_t puk_len = data[pos++];
      if (puk_len != 16 || pos + puk_len + 3 > len)
        goto bad_setup;
      const uint8_t *pukp = data + pos;
      pos += puk_len;
      if (data[pos++] != 0x01 || data[pos++] != 0x01)
        goto bad_setup;
      uint8_t pin1_len = data[pos++];
      if (pin1_len != 16 || pos + pin1_len + 1 > len)
        goto bad_setup;
      pos += pin1_len;
      uint8_t puk1_len = data[pos++];
      if (puk1_len != 16 || pos + puk1_len + 7 > len)
        goto bad_setup;
      pos += puk1_len;
      static const uint8_t tail[7] = {0x00, 0x20, 0x00, 0x00,
                                      0x01, 0x01, 0x01};
      if (pos + 7 != len || memcmp(data + pos, tail, 7) != 0)
        goto bad_setup;
      memcpy(card.pin, pinp, pin_len);
      card.pin[pin_len] = '\0';
      memcpy(card.puk, pukp, 16);
      card.puk_len = 16;
      card.pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
      card.puk_tries = 1;
      card.pin_valid = 0;
      card.setup_done = 1;
      card.count = 0;
      card.next_id = 1;
      card.list_index = 0;
      card.import_open = 0;
      card.export_open = 0;
      return 0;
    }
  bad_setup:
    *sw = 0x6A80;
    return 0;
  }

  if (ins == 0x42) { /* VERIFY_PIN */
    if (!card.setup_done) {
      *sw = SEEDKEEPER_SW_SETUP_NOT_DONE;
      return 0;
    }
    if (len < SEEDKEEPER_PIN_MIN || len > SEEDKEEPER_PIN_MAX) {
      *sw = 0x9C0F;
      return 0;
    }
    if (card.pin_tries <= 0) {
      *sw = SEEDKEEPER_SW_PIN_BLOCKED;
      return 0;
    }
    if (strlen(card.pin) == len && memcmp(data, card.pin, len) == 0) {
      card.pin_valid = 1;
      card.pin_tries = 5;
      mock_pin_sent[active_card ? 1 : 0]++;
      if (mock_drop_after_login)
        mock_login_seen = 1;
    } else {
      card.pin_valid = 0;
      card.pin_tries--;
      *sw = (uint16_t)(0x63C0 | (card.pin_tries & 0xF));
    }
    return 0;
  }

  if (ins == SEEDKEEPER_INS_CHANGE_PIN) { /* INS 0x44 */
    if (p1 != 0 || p2 != 0) {
      *sw = p1 ? 0x9C10 : 0x9C11;
      return 0;
    }
    if (!card.setup_done) {
      *sw = SEEDKEEPER_SW_SETUP_NOT_DONE;
      return 0;
    }
    if (len < 4) {
      *sw = 0x9C0F;
      return 0;
    }
    size_t pos = 0;
    uint8_t old_len = data[pos++];
    if (old_len < SEEDKEEPER_PIN_MIN || old_len > SEEDKEEPER_PIN_MAX ||
        pos + old_len + 1 > len) {
      *sw = 0x9C0F;
      return 0;
    }
    const uint8_t *oldp = data + pos;
    pos += old_len;
    uint8_t new_len = data[pos++];
    if (new_len < SEEDKEEPER_PIN_MIN || new_len > SEEDKEEPER_PIN_MAX ||
        pos + new_len != len) {
      *sw = 0x9C0F;
      return 0;
    }
    const uint8_t *newp = data + pos;
    if (card.pin_tries <= 0) {
      *sw = SEEDKEEPER_SW_PIN_BLOCKED;
      return 0;
    }
    if (strlen(card.pin) == old_len && memcmp(oldp, card.pin, old_len) == 0) {
      memcpy(card.pin, newp, new_len);
      card.pin[new_len] = '\0';
      card.pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
      card.pin_valid = 1;
    } else {
      card.pin_valid = 0;
      card.pin_tries--;
      *sw = (uint16_t)(0x63C0 | (card.pin_tries & 0xF));
    }
    return 0;
  }

  if (ins == SEEDKEEPER_INS_UNBLOCK_PIN) { /* INS 0x46, bare PUK */
    if (p1 != 0 || p2 != 0) {
      *sw = p1 ? 0x9C10 : 0x9C11;
      return 0;
    }
    if (!card.setup_done) {
      *sw = SEEDKEEPER_SW_SETUP_NOT_DONE;
      return 0;
    }
    if (len < SEEDKEEPER_PIN_MIN || len > SEEDKEEPER_PIN_MAX) {
      *sw = 0x9C0F;
      return 0;
    }
    if (card.pin_tries != 0) {
      *sw = SEEDKEEPER_SW_OPERATION_NOT_ALLOWED;
      return 0;
    }
    if (card.puk_tries <= 0) {
      *sw = SEEDKEEPER_SW_PIN_BLOCKED;
      return 0;
    }
    if (len == card.puk_len && memcmp(data, card.puk, len) == 0) {
      card.pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
      card.pin_valid = 0;
    } else {
      card.puk_tries--;
      if (card.puk_tries <= 0) {
        mock_reset_factory();
        *sw = SEEDKEEPER_SW_RESET_TO_FACTORY;
      } else {
        *sw = (uint16_t)(0x63C0 | (card.puk_tries & 0xF));
      }
    }
    return 0;
  }

  if (!card.setup_done) {
    *sw = SEEDKEEPER_SW_SETUP_NOT_DONE;
    return 0;
  }

  if (ins == 0xAD) { /* EXPORT_AUTHENTIKEY: self-signed pubkey, no PIN */
    uint8_t pub65[65], pub33[33], msg[34], hash[32], sig[64];
    if (pub_from_priv(auth_priv, pub65, pub33) != 0) {
      *sw = 0x9CFF;
      return 0;
    }
    msg[0] = 0;
    msg[1] = 0x20;
    memcpy(msg + 2, pub33 + 1, 32);
    crypto_sha256(msg, sizeof(msg), hash);
    if (sign_compact(auth_priv, hash, sig) != 0) {
      *sw = 0x9CFF;
      return 0;
    }
    if (cap < 2 + 32 + 2 + 64) {
      *sw = 0x6A80;
      return 0;
    }
    resp[0] = 0x00;
    resp[1] = 0x20;
    memcpy(resp + 2, pub33 + 1, 32);
    resp[34] = 0x00;
    resp[35] = 0x40; /* 64-byte compact signature */
    memcpy(resp + 36, sig, 64);
    return 2 + 32 + 2 + 64;
  }

  if (!card.pin_valid) {
    *sw = 0x9C06; /* PIN required */
    return 0;
  }

  switch (ins) {
  case 0xA0: { /* GENERATE_MASTERSEED */
    if (card.count >= MOCK_MAX_SECRETS) {
      *sw = 0x9C01;
      break;
    }
    if (p1 < 16 || p1 > 64 || len < 1 || data[0] > SEEDKEEPER_MAX_LABEL ||
        len < (size_t)data[0] + 1) {
      *sw = 0x9C0F;
      break;
    }
    mock_secret_t *s = &card.secrets[card.count++];
    memset(s, 0, sizeof(*s));
    s->id = card.next_id++;
    s->type = SEEDKEEPER_TYPE_MASTERSEED;
    s->export_rights = p2;
    memcpy(s->label, data + 1, data[0]);
    s->label[data[0]] = '\0';
    s->data[0] = p1;
    for (size_t i = 0; i < p1; i++)
      s->data[1 + i] = (uint8_t)(0x40 + (card.generated++ & 0x3F));
    s->len = 1 + p1;
    if (cap < 6)
      break;
    resp[0] = (uint8_t)(s->id >> 8);
    resp[1] = (uint8_t)(s->id & 0xFF);
    fingerprint_of(s->data, s->len, resp + 2);
    out = 6;
    break;
  }
  case 0xA3: { /* GENERATE_RANDOM_SECRET */
    if (card.count >= MOCK_MAX_SECRETS) {
      *sw = 0x9C01;
      break;
    }
    if (p1 < 16 || p1 > 64 || len < 4) {
      *sw = 0x9C0F;
      break;
    }
    size_t label_len = data[3];
    if (label_len > SEEDKEEPER_MAX_LABEL || len < 4 + label_len) {
      *sw = 0x9C0F;
      break;
    }
    mock_secret_t *s = &card.secrets[card.count++];
    memset(s, 0, sizeof(*s));
    s->id = card.next_id++;
    s->type = data[0];
    s->subtype = data[1];
    s->export_rights = p2;
    memcpy(s->label, data + 4, label_len);
    s->label[label_len] = '\0';
    s->data[0] = p1;
    for (size_t i = 0; i < p1; i++)
      s->data[1 + i] = (uint8_t)(0x40 + (card.generated++ & 0x3F));
    s->len = 1 + p1;
    if (cap < 6)
      break;
    resp[0] = (uint8_t)(s->id >> 8);
    resp[1] = (uint8_t)(s->id & 0xFF);
    fingerprint_of(s->data, s->len, resp + 2);
    out = 6;
    break;
  }
  case 0xA1: { /* IMPORT_SECRET */
    if (p2 == 0x01) {
      if (len < 15 + 2) {
        *sw = 0x6A80;
        break;
      }
      size_t label_len = data[12];
      size_t hdr = 13 + label_len;
      if (label_len > SEEDKEEPER_MAX_LABEL || len < hdr + 2) {
        *sw = 0x6A80;
        break;
      }
      if (card.count >= MOCK_MAX_SECRETS) {
        *sw = 0x9C01;
        break;
      }
      card.import_open = 1;
      card.import_len = 0;
      card.import_padded = ((size_t)data[hdr] << 8) | data[hdr + 1];
      memcpy(card.import_header, data, hdr);
      card.import_header_len = hdr;
      mock_secret_t *s = &card.secrets[card.count++];
      memset(s, 0, sizeof(*s));
      s->id = card.next_id++;
      card.import_id = s->id;
      break;
    }
    if (!card.import_open) {
      *sw = 0x9CFF;
      break;
    }
    if (p2 == 0x02) {
      if (len < 2) {
        *sw = 0x6A80;
        break;
      }
      size_t chunk = ((size_t)data[0] << 8) | data[1];
      if (chunk > len - 2 ||
          card.import_len + chunk > sizeof(card.import_data)) {
        *sw = 0x6A80;
        break;
      }
      memcpy(card.import_data + card.import_len, data + 2, chunk);
      card.import_len += chunk;
      break;
    }
    if (p2 == 0x03) {
      if (len < 2) {
        *sw = 0x6A80;
        break;
      }
      size_t chunk = ((size_t)data[0] << 8) | data[1];
      if (chunk > len - 2 ||
          card.import_len + chunk > sizeof(card.import_data)) {
        *sw = 0x6A80;
        break;
      }
      memcpy(card.import_data + card.import_len, data + 2, chunk);
      card.import_len += chunk;
      mock_secret_t *s = find_secret(card.import_id);
      if (!s) {
        *sw = 0x9C08;
        break;
      }
      size_t label_len = card.import_header[12];
      size_t hdr = 13 + label_len;
      s->type = card.import_header[0];
      s->export_rights = card.import_header[2];
      s->subtype = card.import_header[10];
      memcpy(s->label, card.import_header + 13, label_len);
      s->label[label_len] = '\0';
      /* Keep the exact imported payload: seedkeeper.c fingerprints and
       * exports the secret without the card-side padding. */
      if (card.import_len > sizeof(s->data)) {
        *sw = 0x6A80;
        break;
      }
      memset(s->data, 0, sizeof(s->data));
      memcpy(s->data, card.import_data, card.import_len);
      s->len = card.import_len;
      card.import_open = 0;
      mock_saves[active_card ? 1 : 0]++;
      if (cap < 6)
        break;
      resp[0] = (uint8_t)(s->id >> 8);
      resp[1] = (uint8_t)(s->id & 0xFF);
      fingerprint_of(s->data, s->len, resp + 2);
      out = 6;
      break;
    }
    *sw = 0x9C10;
    break;
  }
  case 0xA2: { /* EXPORT_SECRET */
    if (p2 == 0x01) {
      if (len < 2) {
        *sw = 0x6A80;
        break;
      }
      uint16_t id = (uint16_t)((data[0] << 8) | data[1]);
      mock_secret_t *s = find_secret(id);
      if (!s) {
        *sw = SEEDKEEPER_SW_SECRET_NOT_FOUND;
        break;
      }
      if (s->export_rights != SEEDKEEPER_EXPORT_PLAINTEXT_ALLOWED) {
        *sw = SEEDKEEPER_SW_EXPORT_NOT_ALLOWED;
        break;
      }
      card.export_open = 1;
      card.export_id = id;
      card.export_offset = 0;
      card.export_total = s->len;
      if (cap < 80) {
        *sw = 0x6A80;
        break;
      }
      card.export_header_len = write_header(card.export_header, s);
      memcpy(resp, card.export_header, card.export_header_len);
      out = card.export_header_len;
      break;
    }
    if (!card.export_open) {
      *sw = 0x9CFF;
      break;
    }
    mock_secret_t *s = find_secret(card.export_id);
    if (!s) {
      *sw = SEEDKEEPER_SW_SECRET_NOT_FOUND;
      break;
    }
    if (card.export_total - card.export_offset > MOCK_CHUNK) {
      size_t chunk = MOCK_CHUNK;
      if (cap < 2 + chunk)
        break;
      resp[0] = (uint8_t)(chunk >> 8);
      resp[1] = (uint8_t)(chunk & 0xFF);
      memcpy(resp + 2, s->data + card.export_offset, chunk);
      card.export_offset += chunk;
      out = 2 + chunk;
      break;
    }
    {
      size_t total = s->len;
      size_t chunk = total - card.export_offset;
      if (cap < 2 + chunk + 2 + 64)
        break;
      resp[0] = (uint8_t)(chunk >> 8);
      resp[1] = (uint8_t)(chunk & 0xFF);
      memcpy(resp + 2, s->data + card.export_offset, chunk);
      /* Append an authentikey signature over SHA256(header || full secret). */
      uint8_t full[80 + MOCK_SECRET_CAP];
      if (card.export_header_len + total > sizeof(full)) {
        *sw = 0x9CFF;
        break;
      }
      memcpy(full, card.export_header, card.export_header_len);
      memcpy(full + card.export_header_len, s->data, total);
      uint8_t hash[32];
      crypto_sha256(full, card.export_header_len + total, hash);
      uint8_t sig[64];
      if (sign_compact(auth_priv, hash, sig) != 0) {
        *sw = 0x9CFF;
        break;
      }
      resp[2 + chunk] = 0;
      resp[3 + chunk] = 64;
      memcpy(resp + 4 + chunk, sig, 64);
      out = 4 + chunk + 64;
      card.export_open = 0;
    }
    break;
  }
  case 0xA5: { /* RESET_SECRET */
    if (len < 2) {
      *sw = 0x6A80;
      break;
    }
    uint16_t id = (uint16_t)((data[0] << 8) | data[1]);
    for (int i = 0; i < card.count; i++) {
      if (card.secrets[i].id == id) {
        memmove(&card.secrets[i], &card.secrets[i + 1],
                sizeof(mock_secret_t) * (size_t)(card.count - i - 1));
        card.count--;
        mock_deletes[active_card ? 1 : 0]++;
        return 0;
      }
    }
    *sw = SEEDKEEPER_SW_SECRET_NOT_FOUND;
    break;
  }
  case 0xA6: { /* LIST_HEADERS */
    if (p2 == 0x01)
      card.list_index = 0;
    if (card.list_index >= card.count) {
      *sw = SEEDKEEPER_SW_NO_MORE_SECRETS;
      break;
    }
    if (cap < 80) {
      *sw = 0x6A80;
      break;
    }
    out = write_header(resp, &card.secrets[card.list_index]);
    card.list_index++;
    break;
  }
  case 0xA7: { /* SEEDKEEPER_STATUS */
    if (cap < 10)
      break;
    uint16_t total = MOCK_SECRET_CAP * MOCK_MAX_SECRETS;
    uint16_t used = 0;
    for (int i = 0; i < card.count; i++)
      used += (uint16_t)(15 + strlen(card.secrets[i].label) +
                         card.secrets[i].len);
    resp[0] = (uint8_t)(card.count >> 8);
    resp[1] = (uint8_t)(card.count & 0xFF);
    resp[2] = (uint8_t)(total >> 8);
    resp[3] = (uint8_t)(total & 0xFF);
    resp[4] = (uint8_t)((total - used) >> 8);
    resp[5] = (uint8_t)((total - used) & 0xFF);
    resp[6] = 0;
    resp[7] = 10;
    resp[8] = 0;
    resp[9] = 10;
    out = 10;
    break;
  }
  default:
    *sw = 0x6D00;
    break;
  }
  return out;
}

/* Secure channel init (INS 0x81): response layout exactly as
 * seedkeeper.c recovers it:
 *   len16||cardEphemeralX || len16||sig1(64) || len16||sig2(64)
 *   || len16||authentikeyX */
static size_t sc_init(const uint8_t *data, size_t len, uint8_t *resp,
                      size_t cap) {
  uint8_t eph_priv[32], eph_pub65[65], eph_pub33[33];
  uint8_t auth_pub65[65], auth_pub33[33];
  uint8_t peer65[65];
  MOCK_TRACE("sc_init len=%zu b0=%02x\n", len, len ? data[0] : 0);
  if (len != 65 || data[0] != 0x04)
    return 0;
  memcpy(peer65, data, 65);
  for (int tries = 0; tries < 32; tries++) {
    if (mock_random(eph_priv, sizeof(eph_priv)) != 0)
      return 0;
    if (valid_priv(eph_priv))
      break;
  }
  if (pub_from_priv(eph_priv, eph_pub65, eph_pub33) != 0) { MOCK_TRACE("eph pub fail\n"); return 0; }
  if (pub_from_priv(auth_priv, auth_pub65, auth_pub33) != 0) { MOCK_TRACE("auth pub fail\n"); return 0; }

  uint8_t shared[32];
  if (ecdh_pub65(peer65, eph_priv, shared) != 0) { MOCK_TRACE("ecdh fail\n"); return 0; }
  uint8_t key_material[20];
  if (hmac_sha1(shared, sizeof(shared), (const uint8_t *)"sc_key", 6,
                key_material) != 0)
    return 0;
  memcpy(card.session_key, key_material, 16);
  if (hmac_sha1(shared, sizeof(shared), (const uint8_t *)"sc_mac", 6,
                card.mac_key) != 0)
    return 0;
  memset(shared, 0, sizeof(shared));
  memset(key_material, 0, sizeof(key_material));
  card.last_client_counter = 0;
  card.resp_counter = 0;
  card.pin_valid = 0;
  card.secure_ready = 1;
  card.list_index = 0;
  card.import_open = 0;
  card.export_open = 0;

  size_t p = 0;
  uint8_t x[32];
  memcpy(x, eph_pub65 + 1, 32); /* X coordinate */
  if (cap < 34 + 66 + 66 + 34)
    return 0;
  resp[p++] = 0;
  resp[p++] = 32;
  memcpy(resp + p, x, 32);
  p += 32;

  /* sig1: ephemeral key signs SHA256(0x00 0x20 || X). */
  uint8_t msg[34];
  msg[0] = 0;
  msg[1] = 0x20;
  memcpy(msg + 2, x, 32);
  uint8_t hash[32], sig[64];
  crypto_sha256(msg, sizeof(msg), hash);
  if (sign_compact(eph_priv, hash, sig) != 0) { MOCK_TRACE("sig1 fail\n"); return 0; }
  resp[p++] = 0;
  resp[p++] = 64;
  memcpy(resp + p, sig, 64);
  p += 64;

  /* sig2: authentikey signs SHA256(transcript prefix up to here). */
  size_t prefix_len = p;
  crypto_sha256(resp, prefix_len, hash);
  if (sign_compact(auth_priv, hash, sig) != 0) { MOCK_TRACE("sig2 fail\n"); return 0; }
  resp[p++] = 0;
  resp[p++] = 64;
  memcpy(resp + p, sig, 64);
  p += 64;

  /* authentikey X coordinate. */
  resp[p++] = 0;
  resp[p++] = 32;
  memcpy(resp + p, auth_pub33 + 1, 32);
  p += 32;
  memset(eph_priv, 0, sizeof(eph_priv));
  return p;
}

/* Unwrap a 0x82 APDU, run the inner applet command, and wrap the response.
 * Returns response length; *sw is the outer status word (0x9000 for a
 * successful wrapped command; applet errors are returned as outer SW). */
static size_t sc_process(const uint8_t *data, size_t len, uint8_t *resp,
                         size_t cap, uint16_t *sw) {
  uint8_t iv[16];
  uint8_t plain[300];
  uint8_t inner_resp[512];
  *sw = 0x9000;
  if (!card.secure_ready) {
    *sw = 0x9C21;
    return 0;
  }
  if (len < 18) {
    *sw = 0x6700;
    return 0;
  }
  memcpy(iv, data, 16);
  uint32_t counter = ((uint32_t)iv[12] << 24) | ((uint32_t)iv[13] << 16) |
                     ((uint32_t)iv[14] << 8) | iv[15];
  if (counter <= card.last_client_counter) {
    *sw = 0x9C22; /* IV rejected / replay */
    return 0;
  }
  size_t padded = ((size_t)data[16] << 8) | data[17];
  if (!padded || padded > sizeof(plain) || padded % 16 ||
      len < 18 + padded) {
    *sw = 0x6700;
    return 0;
  }
  /* Verify the MAC if present (client always sends it). */
  size_t off = 18 + padded;
  if (len >= off + 2) {
    size_t mac_len = ((size_t)data[off] << 8) | data[off + 1];
    if (mac_len == 20 && len >= off + 2 + 20) {
      uint8_t mac_data[18 + 256];
      uint8_t expect[20];
      memcpy(mac_data, data, 18);
      memcpy(mac_data + 18, data + 18, padded);
      if (hmac_sha1(card.mac_key, sizeof(card.mac_key), mac_data,
                    18 + padded, expect) != 0 ||
          memcmp(expect, data + off + 2, 20) != 0) {
        *sw = 0x9C23; /* MAC rejected */
        return 0;
      }
    }
  }
  card.last_client_counter = counter;
  memcpy(plain, data + 18, padded);
  uint8_t iv_dec[16];
  memcpy(iv_dec, iv, 16);
  if (aes_cbc(card.session_key, iv_dec, plain, padded, plain, 1) != 0) {
    *sw = 0x9CFF;
    return 0;
  }
  size_t pad = plain[padded - 1];
  if (!pad || pad > 16 || pad > padded) {
    *sw = 0x9CFF;
    return 0;
  }
  size_t inner_len = padded - pad;
  if (inner_len < 5) {
    *sw = 0x6700;
    return 0;
  }
  uint8_t cls = plain[0], ins = plain[1], p1 = plain[2], p2 = plain[3];
  size_t lc = plain[4];
  if (inner_len < 5 + lc || cls != SEEDKEEPER_CLA) {
    *sw = 0x6700;
    return 0;
  }
  uint16_t inner_sw = 0x9000;
  size_t out = applet_command(ins, p1, p2, plain + 5, lc, inner_resp,
                              sizeof(inner_resp), &inner_sw);
  if (inner_sw != 0x9000) {
    *sw = inner_sw;
    return 0;
  }
  if (out == 0)
    return 0; /* empty success body: client handles data_len 0 */

  /* Wrap: iv || len16 || ciphertext (applet responses carry no MAC). */
  size_t padded_out = out + 16 - (out % 16);
  uint8_t padded_buf[512];
  memcpy(padded_buf, inner_resp, out);
  memset(padded_buf + out, (int)(padded_out - out), padded_out - out);
  uint8_t out_iv[16];
  if (mock_random(out_iv, 12) != 0)
    out_iv[0] = 0;
  card.resp_counter += 2;
  out_iv[12] = (uint8_t)(card.resp_counter >> 24);
  out_iv[13] = (uint8_t)(card.resp_counter >> 16);
  out_iv[14] = (uint8_t)(card.resp_counter >> 8);
  out_iv[15] = (uint8_t)card.resp_counter;
  uint8_t cipher[512];
  uint8_t iv_enc[16];
  memcpy(iv_enc, out_iv, 16);
  if (aes_cbc(card.session_key, iv_enc, padded_buf, padded_out, cipher, 0) !=
      0) {
    *sw = 0x9CFF;
    return 0;
  }
  if (cap < 18 + padded_out) {
    *sw = 0x6700;
    return 0;
  }
  memcpy(resp, out_iv, 16);
  resp[16] = (uint8_t)(padded_out >> 8);
  resp[17] = (uint8_t)(padded_out & 0xFF);
  memcpy(resp + 18, cipher, padded_out);
  memset(plain, 0, sizeof(plain));
  return 18 + padded_out;
}

static size_t mock_apdu(const uint8_t *apdu, size_t apdu_len, uint8_t *resp,
                        size_t cap, uint8_t *sw1, uint8_t *sw2) {
  mock_init();
  uint16_t sw = 0x9000;
  size_t out = 0;
  if (!apdu || apdu_len < 4) {
    put_sw(sw1, sw2, 0x6700);
    return 0;
  }
  uint8_t cls = apdu[0], ins = apdu[1], p1 = apdu[2], p2 = apdu[3];
  size_t lc = apdu_len >= 5 ? apdu[4] : 0;
  if (apdu_len < 5 + lc && lc) {
    put_sw(sw1, sw2, 0x6700);
    return 0;
  }
  if (apdu_len < 4 + 1 && lc) {
    put_sw(sw1, sw2, 0x6700);
    return 0;
  }
  const uint8_t *data = apdu_len >= 5 ? apdu + 5 : apdu + 4;

  if (cls == 0x00 && ins == 0xA4) {
    out = applet_command(ins, p1, p2, data, lc, resp, cap, &sw);
  } else if (cls == SEEDKEEPER_CLA && ins == 0x81) {
    if (mock_replay_on && mock_replay_have && mock_replay_len <= cap) {
      memcpy(resp, mock_replay_buf, mock_replay_len);
      out = mock_replay_len;
      card.secure_ready = 0;
    } else {
      out = sc_init(data, lc, resp, cap);
      if (!out)
        sw = 0x9CFF;
      else if (!mock_replay_on && out <= sizeof(mock_replay_buf)) {
        memcpy(mock_replay_buf, resp, out);
        mock_replay_len = out;
        mock_replay_have = 1;
      }
    }
  } else if (cls == SEEDKEEPER_CLA && ins == 0x82) {
    out = sc_process(data, lc, resp, cap, &sw);
  } else if (cls == SEEDKEEPER_CLA) {
    out = applet_command(ins, p1, p2, data, lc, resp, cap, &sw);
  } else {
    sw = 0x6E00;
  }
  MOCK_TRACE("apdu ins=%02x lc=%zu out=%zu sw=%04x\n", ins, lc, out, sw);
  put_sw(sw1, sw2, sw);
  return out;
}

static int mock_open(kern_nfc_t *r) {
  mock_init();
  r->impl = &card;
  r->fd = 1;
  return 0;
}
static int mock_call(kern_nfc_t *r) {
  (void)r;
  mock_init();
  return 0;
}
static int mock_wait_ms(kern_nfc_t *r, int timeout_ms) {
  (void)r;
  (void)timeout_ms;
  mock_init();
  return mock_cancelled ? -1 : 0;
}
static int mock_reactivate(kern_nfc_t *r) {
  (void)r;
  return 0;
}
static int mock_transmit(kern_nfc_t *r, const uint8_t *apdu, size_t apdu_len,
                         uint8_t *resp, size_t *resp_len, uint8_t *sw1,
                         uint8_t *sw2) {
  (void)r;
  if (!resp || !resp_len)
    return -1;
  if (mock_cancelled)
    return -1;
  if (mock_delay_ms > 0) {
    int left = mock_delay_ms;
    while (left > 0) {
      int slice = left > 10 ? 10 : left;
      usleep((useconds_t)slice * 1000);
      if (mock_cancelled)
        return -1;
      left -= slice;
    }
  }
  if (mock_drop_next_armed) {
    mock_drop_next_armed = 0;
    if (mock_drop_next_swap) {
      mock_drop_next_swap = 0;
      active_card = 1;
      mock_init();
    }
    return -1;
  }
  if (mock_login_seen && !mock_drop_done) {
    mock_login_seen = 0;
    mock_drop_done = 1;
    mock_drop_after_login = 0;
    if (mock_swap_on_drop) {
      mock_swap_on_drop = 0;
      active_card = 1;
      mock_init();
    }
    return -1;
  }
  size_t n = mock_apdu(apdu, apdu_len, resp, *resp_len, sw1, sw2);
  *resp_len = n;
  return 0;
}
static void mock_close(kern_nfc_t *r) {
  if (r)
    r->impl = NULL;
}
static void mock_void(void) {}
static void mock_void_r(kern_nfc_t *r) { (void)r; }
static void mock_cancel(void) { mock_cancelled = 1; }
static void mock_reset_cancel(void) { mock_cancelled = 0; }

const kern_nfc_reader_ops_t kern_nfc_mock_ops = {
    .open = mock_open,
    .bring_up = mock_call,
    .prepare = mock_call,
    .wait_card = mock_call,
    .wait_card_ms = mock_wait_ms,
    .reactivate = mock_reactivate,
    .transmit = mock_transmit,
    .cancel = mock_cancel,
    .reset_cancel = mock_reset_cancel,
    .close = mock_close,
};
#endif /* KERN_NFC_BACKEND_MOCK */
