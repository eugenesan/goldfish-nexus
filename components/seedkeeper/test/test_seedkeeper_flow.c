/*
 * Host tests for the SeedKeeper flows the kern pages run.
 *
 * A small emulation of the SeedKeeper applet answers the APDUs, so the
 * sequences the pages send are checked end to end without a card:
 *
 *   new seed:   A0 generate -> A2 export -> A1 import -> A5 free
 *   load seed:  A6 list -> A2 export
 *   backup:     A1 import
 *   delete:     A5 reset -> A6 list
 *
 * The emulator follows the applet's rules that matter here: a generated
 * secret is a plain [size | bytes] blob, an import is padded to a multiple
 * of 16 bytes, the fingerprint is the first four bytes of the secret's
 * SHA-256, and an export strips the padding and signs the last chunk.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../seedkeeper.h"
#include "crypto_utils.h"

static int failures;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                              \
    }                                                                          \
  } while (0)

#define MAX_SECRETS 8
#define SECRET_CAP 600
#define CHUNK 128

typedef struct {
  uint16_t id;
  uint8_t type;
  uint8_t subtype;
  uint8_t export_rights;
  char label[65];
  uint8_t data[SECRET_CAP];
  size_t len;
} applet_secret_t;

typedef struct {
  applet_secret_t secrets[MAX_SECRETS];
  int count;
  int pin_valid;
  int setup_done;
  int pin_tries;
  int puk_tries;
  char pin[17];
  char puk[17];
  uint16_t next_id;
  int list_index;
  /* import in progress */
  int import_open;
  uint16_t import_id;
  uint8_t import_header[64];
  size_t import_header_len;
  size_t import_padded;
  uint8_t import_data[SECRET_CAP];
  size_t import_len;
  /* export in progress */
  int export_open;
  uint16_t export_id;
  size_t export_offset;
  size_t export_total;
  int generated;
  /* setup/change/reset assertions */
  int tx_count;
  int setup_count;
  int change_count;
  int reset_count;
  uint8_t last_setup_puk[16];
  uint8_t last_setup_pin1[16];
  uint8_t last_setup_puk1[16];
} applet_t;

static void applet_reset(applet_t *a) {
  memset(a, 0, sizeof(*a));
  a->next_id = 0x0001;
  a->setup_done = 1;
  a->pin_tries = 5;
  a->puk_tries = 1;
  snprintf(a->pin, sizeof(a->pin), "%s", "123456");
  snprintf(a->puk, sizeof(a->puk), "%s", "testpuk1");
}

static void applet_blank(applet_t *a) {
  memset(a, 0, sizeof(*a));
  a->next_id = 0x0001;
  a->setup_done = 0;
  a->pin_tries = 0;
  a->puk_tries = 0;
}

/* Deterministic/failing random source for setup tests (strong override of
 * the weak host default in seedkeeper.c). */
static int test_rand_fail;
static uint8_t test_rand_next;
int seedkeeper_random_bytes(uint8_t *out, size_t len) {
  if (!out && len)
    return -1;
  if (test_rand_fail) {
    if (out && len)
      memset(out, 0, len);
    return -1;
  }
  for (size_t i = 0; i < len; i++)
    out[i] = (uint8_t)(test_rand_next++);
  return 0;
}

static applet_secret_t *applet_find(applet_t *a, uint16_t id) {
  for (int i = 0; i < a->count; i++)
    if (a->secrets[i].id == id)
      return &a->secrets[i];
  return NULL;
}

static applet_secret_t *applet_add(applet_t *a) {
  if (a->count >= MAX_SECRETS)
    return NULL;
  return &a->secrets[a->count++];
}

static void put_sw(uint8_t *sw1, uint8_t *sw2, uint16_t sw) {
  *sw1 = (uint8_t)(sw >> 8);
  *sw2 = (uint8_t)(sw & 0xFF);
}

static size_t fingerprint(const uint8_t *data, size_t len, uint8_t out[4]) {
  uint8_t digest[32];
  crypto_sha256(data, len, digest);
  memcpy(out, digest, 4);
  return 4;
}

/* Writes a 15-byte header prefix plus the label. */
static size_t write_header(uint8_t *out, const applet_secret_t *s) {
  size_t label_len = strlen(s->label);
  memset(out, 0, 15 + label_len);
  out[0] = (uint8_t)(s->id >> 8);
  out[1] = (uint8_t)(s->id & 0xFF);
  out[2] = s->type;
  out[3] = 0x01; /* origin: on card */
  out[4] = s->export_rights;
  fingerprint(s->data, s->len, out + 8);
  out[12] = s->subtype;
  out[14] = (uint8_t)label_len;
  memcpy(out + 15, s->label, label_len);
  return 15 + label_len;
}

/* The size is in P1, so a separate entry point is clearer. */
static size_t applet_generate_seed(applet_t *a, uint8_t seed_size,
                                   const uint8_t *data, size_t len,
                                   uint8_t *resp) {
  applet_secret_t *s;
  size_t label_len;

  if (a->count >= MAX_SECRETS)
    return 0;
  s = applet_add(a);
  if (!s)
    return 0;
  memset(s, 0, sizeof(*s));
  s->id = a->next_id++;
  s->type = SEEDKEEPER_TYPE_MASTERSEED;
  s->subtype = 0;
  s->export_rights = SEEDKEEPER_EXPORT_PLAINTEXT_ALLOWED;
  label_len = data[0];
  if (label_len > 64 || label_len + 1 > len)
    return 0;
  memcpy(s->label, data + 1, label_len);
  s->label[label_len] = '\0';
  /* [size | bytes], with the bytes from a counter. */
  s->len = 1 + seed_size;
  s->data[0] = seed_size;
  for (size_t i = 0; i < seed_size; i++)
    s->data[1 + i] = (uint8_t)(0x40 + (a->generated++ & 0x3F));
  resp[0] = (uint8_t)(s->id >> 8);
  resp[1] = (uint8_t)(s->id & 0xFF);
  fingerprint(s->data, s->len, resp + 2);
  return 6;
}

static void applet_reset_factory(applet_t *a) {
  a->count = 0;
  a->next_id = 0x0001;
  a->setup_done = 0;
  a->pin_valid = 0;
  a->pin_tries = 5; /* OwnerPIN resets to the hardcoded PIN; unusable before setup */
  a->puk_tries = 0;
  snprintf(a->pin, sizeof(a->pin), "%s", "Muscle00");
  memset(a->puk, 0, sizeof(a->puk));
  a->list_index = 0;
  a->import_open = 0;
  a->export_open = 0;
  a->reset_count++;
}

static int applet_setup(applet_t *a, const uint8_t *data, size_t len,
                        uint16_t *sw) {
  size_t pos = 0;
  if (a->setup_done) {
    *sw = SEEDKEEPER_SW_SETUP_ALREADY_DONE;
    return 0;
  }
  /* Exact Krux/pysatochip/SeedKeeper setup layout assertions. */
  if (len < 9 || data[pos++] != 0x08 ||
      memcmp(data + pos, "Muscle00", 8) != 0) {
    *sw = 0x6A80;
    return 0;
  }
  pos += 8;
  if (pos + 3 > len)
    goto bad;
  if (data[pos++] != SEEDKEEPER_PIN_TRIES_DEFAULT)
    goto bad;
  if (data[pos++] != 0x01)
    goto bad;
  uint8_t pin_len = data[pos++];
  if (pin_len < SEEDKEEPER_PIN_MIN || pin_len > SEEDKEEPER_PIN_MAX ||
      pos + pin_len + 1 > len)
    goto bad;
  const uint8_t *pin = data + pos;
  pos += pin_len;
  uint8_t puk_len = data[pos++];
  if (puk_len != 16 || pos + puk_len + 3 > len)
    goto bad;
  const uint8_t *puk = data + pos;
  pos += puk_len;
  if (data[pos++] != 0x01 || data[pos++] != 0x01)
    goto bad;
  uint8_t pin1_len = data[pos++];
  if (pin1_len != 16 || pos + pin1_len + 1 > len)
    goto bad;
  const uint8_t *pin1 = data + pos;
  pos += pin1_len;
  uint8_t puk1_len = data[pos++];
  if (puk1_len != 16 || pos + puk1_len + 7 > len)
    goto bad;
  const uint8_t *puk1 = data + pos;
  pos += puk1_len;
  static const uint8_t tail[7] = {0x00, 0x20, 0x00, 0x00, 0x01, 0x01, 0x01};
  if (pos + 7 != len || memcmp(data + pos, tail, 7) != 0)
    goto bad;
  memcpy(a->pin, pin, pin_len);
  a->pin[pin_len] = '\0';
  memcpy(a->puk, puk, 16);
  a->puk[16] = '\0';
  memcpy(a->last_setup_puk, puk, 16);
  memcpy(a->last_setup_pin1, pin1, 16);
  memcpy(a->last_setup_puk1, puk1, 16);
  a->pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
  a->puk_tries = 1;
  a->pin_valid = 0;
  a->setup_done = 1;
  a->setup_count++;
  return 0;
bad:
  *sw = 0x6A80;
  return 0;
}

static int applet_transmit(void *ctx, const uint8_t *apdu, size_t apdu_len,
                           uint8_t *resp, size_t *resp_len, uint8_t *sw1,
                           uint8_t *sw2) {
  applet_t *a = (applet_t *)ctx;
  uint8_t ins = apdu[1];
  uint8_t p1 = apdu[2];
  uint8_t p2 = apdu[3];
  const uint8_t *data = apdu + 5;
  size_t len = apdu[4];
  size_t out = 0;

  (void)apdu_len;
  a->tx_count++;
  put_sw(sw1, sw2, 0x9000);

  if (ins == 0xA4) { /* SELECT */
    a->pin_valid = 0;
    resp[0] = 0x6F;
    resp[1] = 0x0A;
    resp[2] = 0x84;
    resp[3] = 0x08;
    memcpy(resp + 4, data, 8);
    out = 12;
    goto done;
  }
  if (ins == 0x3C) { /* GET_STATUS: no PIN needed */
    resp[0] = 0x00;
    resp[1] = 0x02;
    resp[2] = 0x00;
    resp[3] = 0x01;
    resp[4] = a->setup_done ? (uint8_t)a->pin_tries : 0;
    resp[5] = a->setup_done ? (uint8_t)a->puk_tries : 0;
    resp[6] = 0;
    resp[7] = 0;
    resp[8] = 0;
    resp[9] = 1;
    resp[10] = a->setup_done;
    resp[11] = 0;
    resp[12] = 0;
    out = 13;
    goto done;
  }
  if (ins == SEEDKEEPER_INS_SETUP) {
    if (p1 != 0 || p2 != 0) {
      put_sw(sw1, sw2, 0x6A86);
      goto done;
    }
    uint16_t sw = 0x9000;
    applet_setup(a, data, len, &sw);
    put_sw(sw1, sw2, sw);
    goto done;
  }
  if (ins == 0x42) { /* VERIFY_PIN */
    if (!a->setup_done) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_SETUP_NOT_DONE);
      goto done;
    }
    if (len < 4 || len > 16) {
      put_sw(sw1, sw2, 0x9C0F);
      goto done;
    }
    if (a->pin_tries <= 0) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_PIN_BLOCKED);
      goto done;
    }
    if (len == strlen(a->pin) && memcmp(data, a->pin, len) == 0) {
      a->pin_valid = 1;
      a->pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
    } else {
      a->pin_valid = 0;
      a->pin_tries--;
      put_sw(sw1, sw2, (uint16_t)(SEEDKEEPER_SW_PIN_FAILED |
                                  (a->pin_tries & 0xF)));
    }
    goto done;
  }
  if (ins == SEEDKEEPER_INS_CHANGE_PIN) { /* INS 0x44 */
    if (p1 != 0 || p2 != 0) {
      put_sw(sw1, sw2, p1 ? 0x9C10 : 0x9C11);
      goto done;
    }
    if (!a->setup_done) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_SETUP_NOT_DONE);
      goto done;
    }
    if (len < 4) {
      put_sw(sw1, sw2, 0x9C0F);
      goto done;
    }
    size_t pos = 0;
    uint8_t old_len = data[pos++];
    if (old_len < 4 || old_len > 16 || pos + old_len + 1 > len) {
      put_sw(sw1, sw2, 0x9C0F);
      goto done;
    }
    const uint8_t *oldp = data + pos;
    pos += old_len;
    uint8_t new_len = data[pos++];
    if (new_len < 4 || new_len > 16 || pos + new_len != len) {
      put_sw(sw1, sw2, 0x9C0F);
      goto done;
    }
    const uint8_t *newp = data + pos;
    if (a->pin_tries <= 0) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_PIN_BLOCKED);
      goto done;
    }
    if (old_len == strlen(a->pin) && memcmp(oldp, a->pin, old_len) == 0) {
      memcpy(a->pin, newp, new_len);
      a->pin[new_len] = '\0';
      a->pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
      a->pin_valid = 1;
      a->change_count++;
    } else {
      a->pin_valid = 0;
      a->pin_tries--;
      put_sw(sw1, sw2, (uint16_t)(SEEDKEEPER_SW_PIN_FAILED |
                                  (a->pin_tries & 0xF)));
    }
    goto done;
  }
  if (ins == SEEDKEEPER_INS_UNBLOCK_PIN) { /* INS 0x46, bare PUK */
    if (p1 != 0 || p2 != 0) {
      put_sw(sw1, sw2, p1 ? 0x9C10 : 0x9C11);
      goto done;
    }
    if (!a->setup_done) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_SETUP_NOT_DONE);
      goto done;
    }
    if (len < 4 || len > 16) {
      put_sw(sw1, sw2, 0x9C0F);
      goto done;
    }
    if (a->pin_tries != 0) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_OPERATION_NOT_ALLOWED);
      goto done;
    }
    if (a->puk_tries <= 0) {
      put_sw(sw1, sw2, SEEDKEEPER_SW_PIN_BLOCKED);
      goto done;
    }
    if (len == strlen(a->puk) && memcmp(data, a->puk, len) == 0) {
      a->pin_tries = SEEDKEEPER_PIN_TRIES_DEFAULT;
      a->pin_valid = 0;
    } else {
      a->puk_tries--;
      if (a->puk_tries <= 0) {
        applet_reset_factory(a);
        put_sw(sw1, sw2, SEEDKEEPER_SW_RESET_TO_FACTORY);
      } else {
        put_sw(sw1, sw2, (uint16_t)(SEEDKEEPER_SW_PIN_FAILED |
                                    (a->puk_tries & 0xF)));
      }
    }
    goto done;
  }
  if (!a->setup_done) {
    put_sw(sw1, sw2, SEEDKEEPER_SW_SETUP_NOT_DONE);
    goto done;
  }
  if (!a->pin_valid) {
    put_sw(sw1, sw2, 0x9C06); /* PIN required */
    goto done;
  }
  switch (ins) {
  case 0xA0: /* GENERATE_MASTERSEED */
    out = applet_generate_seed(a, p1, data, len, resp);
    if (!out)
      put_sw(sw1, sw2, 0x9C01);
    break;

  case 0xA1: { /* IMPORT_SECRET */
    applet_secret_t *s;
    if (p2 == 0x01) {
      size_t label_len = data[12];
      size_t header = 13 + label_len;
      if (len < header + 2) {
        put_sw(sw1, sw2, 0x6A80);
        break;
      }
      a->import_open = 1;
      a->import_len = 0;
      a->import_padded = ((size_t)data[header] << 8) | data[header + 1];
      memcpy(a->import_header, data, 13);
      memcpy(a->import_header + 13, data + 13, label_len);
      a->import_header_len = header;
      s = applet_add(a);
      if (!s) {
        put_sw(sw1, sw2, 0x9C01);
        break;
      }
      memset(s, 0, sizeof(*s));
      s->id = a->next_id++;
      s->type = a->import_header[0];
      s->export_rights = a->import_header[2];
      s->subtype = a->import_header[10];
      memcpy(s->label, a->import_header + 13, label_len);
      s->label[label_len] = '\0';
      /* Keep the new secret aside until the final chunk. */
      a->import_id = s->id;
      break;
    }
    if (!a->import_open) {
      put_sw(sw1, sw2, 0x9CFF);
      break;
    }
    if (p2 == 0x02) {
      size_t chunk = ((size_t)data[0] << 8) | data[1];
      if (chunk > len - 2 || a->import_len + chunk > SECRET_CAP) {
        put_sw(sw1, sw2, 0x6A80);
        break;
      }
      memcpy(a->import_data + a->import_len, data + 2, chunk);
      a->import_len += chunk;
      break;
    }
    if (p2 == 0x03) {
      size_t chunk = ((size_t)data[0] << 8) | data[1];
      applet_secret_t *s;
      if (chunk > len - 2 || a->import_len + chunk > SECRET_CAP) {
        put_sw(sw1, sw2, 0x6A80);
        break;
      }
      memcpy(a->import_data + a->import_len, data + 2, chunk);
      a->import_len += chunk;
      s = applet_find(a, a->import_id);
      if (!s) {
        put_sw(sw1, sw2, 0x9C08);
        break;
      }
      memcpy(s->data, a->import_data, a->import_len);
      s->len = a->import_len;
      a->import_open = 0;
      resp[0] = (uint8_t)(s->id >> 8);
      resp[1] = (uint8_t)(s->id & 0xFF);
      fingerprint(s->data, s->len, resp + 2);
      out = 6;
      break;
    }
    put_sw(sw1, sw2, 0x9C10);
    break;
  }

  case 0xA2: { /* EXPORT_SECRET */
    applet_secret_t *s;
    if (p2 == 0x01) {
      uint16_t id = (uint16_t)((data[0] << 8) | data[1]);
      s = applet_find(a, id);
      if (!s) {
        put_sw(sw1, sw2, 0x9C08);
        break;
      }
      if (s->export_rights != SEEDKEEPER_EXPORT_PLAINTEXT_ALLOWED) {
        put_sw(sw1, sw2, 0x9C31);
        break;
      }
      a->export_open = 1;
      a->export_id = id;
      a->export_offset = 0;
      a->export_total = s->len;
      out = write_header(resp, s);
      break;
    }
    if (!a->export_open) {
      put_sw(sw1, sw2, 0x9CFF);
      break;
    }
    s = applet_find(a, a->export_id);
    if (!s) {
      put_sw(sw1, sw2, 0x9C08);
      break;
    }
    if (a->export_total - a->export_offset > CHUNK) {
      size_t chunk = CHUNK;
      resp[0] = (uint8_t)(chunk >> 8);
      resp[1] = (uint8_t)(chunk & 0xFF);
      memcpy(resp + 2, s->data + a->export_offset, chunk);
      a->export_offset += chunk;
      out = 2 + chunk;
      break;
    }
    {
      size_t chunk = a->export_total - a->export_offset;
      resp[0] = (uint8_t)(chunk >> 8);
      resp[1] = (uint8_t)(chunk & 0xFF);
      memcpy(resp + 2, s->data + a->export_offset, chunk);
      /* The applet appends a signature to the last chunk. */
      memset(resp + 2 + chunk, 0xEE, 64);
      out = 2 + chunk + 2 + 64;
      a->export_open = 0;
    }
    break;
  }

  case 0xA5: { /* RESET_SECRET */
    uint16_t id = (uint16_t)((data[0] << 8) | data[1]);
    for (int i = 0; i < a->count; i++) {
      if (a->secrets[i].id == id) {
        memmove(&a->secrets[i], &a->secrets[i + 1],
                sizeof(applet_secret_t) * (size_t)(a->count - i - 1));
        a->count--;
        goto done;
      }
    }
    put_sw(sw1, sw2, 0x9C08);
    break;
  }

  case 0xA6: { /* LIST_HEADERS */
    if (p2 == 0x01)
      a->list_index = 0;
    if (a->list_index >= a->count) {
      put_sw(sw1, sw2, 0x9C12);
      break;
    }
    out = write_header(resp, &a->secrets[a->list_index]);
    a->list_index++;
    break;
  }

  case 0xA7: { /* SEEDKEEPER_STATUS */
    size_t free = SECRET_CAP * MAX_SECRETS;
    for (int i = 0; i < a->count; i++)
      free -= 15 + strlen(a->secrets[i].label) + a->secrets[i].len;
    resp[0] = (uint8_t)(a->count >> 8);
    resp[1] = (uint8_t)(a->count & 0xFF);
    resp[2] = (uint8_t)((SECRET_CAP * MAX_SECRETS) >> 8);
    resp[3] = (uint8_t)((SECRET_CAP * MAX_SECRETS) & 0xFF);
    resp[4] = (uint8_t)(free >> 8);
    resp[5] = (uint8_t)(free & 0xFF);
    out = 6;
    break;
  }

  default:
    put_sw(sw1, sw2, 0x6D00);
    break;
  }

done:
  *resp_len = out;
  return 0;
}

/* --- the flows ---------------------------------------------------------- */

/* Mirrors step_generate() in seedkeeper_new_seed.c. */
static void test_new_seed_flow(void) {
  applet_t a;
  kern_seedkeeper_t sk;
  uint8_t secret[128];
  size_t secret_len;
  uint8_t entropy[32];
  size_t entropy_len = 0;
  uint8_t payload[256];
  size_t payload_len = 0;
  uint8_t digest[32];
  uint16_t id = 0, bip39_id = 0;
  uint8_t fp[SEEDKEEPER_FINGERPRINT_SIZE];

  applet_reset(&a);
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);

  CHECK(seedkeeper_refresh(&sk) == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);

  /* A0: the card generates a 32-byte secret. */
  CHECK(seedkeeper_generate_masterseed(&sk, 32, "kern-entropy",
                                       SEEDKEEPER_EXPORT_PLAINTEXT_ALLOWED, &id,
                                       fp) == 0);
  CHECK(id != 0);
  CHECK(a.count == 1);
  CHECK(strcmp(a.secrets[0].label, "kern-entropy") == 0);
  CHECK(a.secrets[0].len == 33); /* [size | 32 bytes] */
  CHECK(a.secrets[0].data[0] == 32);

  /* A2: export it and take the bytes after the size byte. */
  secret_len = sizeof(secret);
  CHECK(seedkeeper_export_secret(&sk, id, secret, &secret_len) == 0);
  CHECK(secret_len == 33);
  CHECK(seedkeeper_plain_secret_bytes(secret, secret_len, entropy,
                                      sizeof(entropy), &entropy_len) == 0);
  CHECK(entropy_len == 32);
  CHECK(memcmp(entropy, a.secrets[0].data + 1, 32) == 0);

  /* The device turns the entropy into a mnemonic and its seed. */
  CHECK(seedkeeper_pack_bip39((const uint8_t *)"seed", 4, entropy, 32, "",
                              payload, sizeof(payload), &payload_len) == 0);

  /* A1: store the BIP39 Masterseed. */
  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_MASTERSEED,
                                 SEEDKEEPER_SUBTYPE_BIP39, "kern", payload,
                                 payload_len, &bip39_id, fp) == 0);
  CHECK(bip39_id != id);
  CHECK(a.count == 2);
  CHECK(a.secrets[1].len == payload_len);
  CHECK(memcmp(a.secrets[1].data, payload, payload_len) == 0);
  crypto_sha256(payload, payload_len, digest);
  CHECK(memcmp(fp, digest, 4) == 0);

  /* A5: free the raw entropy secret, leaving one clean secret. */
  CHECK(seedkeeper_reset_secret(&sk, id) == 0);
  CHECK(a.count == 1);
  CHECK(a.secrets[0].id == bip39_id);

  /* The BIP39 secret reads back exactly as written. */
  secret_len = sizeof(secret);
  CHECK(seedkeeper_export_secret(&sk, bip39_id, secret, &secret_len) == 0);
  CHECK(secret_len == payload_len);
  CHECK(memcmp(secret, payload, payload_len) == 0);
}

/* Mirrors the backup step in seedkeeper_backup.c and the load path. */
static void test_backup_flow(void) {
  applet_t a;
  kern_seedkeeper_t sk;
  uint8_t payload[256];
  size_t payload_len = 0;
  uint8_t seed[64];
  uint8_t entropy[32];
  uint8_t out[256];
  size_t out_len;
  uint8_t fp[SEEDKEEPER_FINGERPRINT_SIZE];
  uint16_t id = 0;
  const char *passphrase = "correct horse";

  applet_reset(&a);
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);
  CHECK(seedkeeper_refresh(&sk) == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);

  for (size_t i = 0; i < sizeof(seed); i++)
    seed[i] = (uint8_t)i;
  for (size_t i = 0; i < sizeof(entropy); i++)
    entropy[i] = (uint8_t)(0xF0 - i);

  CHECK(seedkeeper_pack_bip39(seed, sizeof(seed), entropy, sizeof(entropy),
                              passphrase, payload, sizeof(payload),
                              &payload_len) == 0);
  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_MASTERSEED,
                                 SEEDKEEPER_SUBTYPE_BIP39, "cold", payload,
                                 payload_len, &id, fp) == 0);
  CHECK(a.count == 1);

  /* The load path reads the BIP39 fields back, passphrase included. */
  out_len = sizeof(out);
  CHECK(seedkeeper_export_secret(&sk, id, out, &out_len) == 0);
  CHECK(out_len == payload_len);
  {
    uint8_t got_entropy[32];
    size_t got_len = 0;
    char got_pass[64];
    size_t got_pass_len = 0;
    uint8_t got_seed[64];
    size_t got_seed_len = 0;
    CHECK(seedkeeper_unpack_bip39(out, out_len, got_entropy,
                                  sizeof(got_entropy), &got_len, got_pass,
                                  sizeof(got_pass), &got_pass_len) == 0);
    CHECK(got_len == sizeof(entropy));
    CHECK(memcmp(got_entropy, entropy, sizeof(entropy)) == 0);
    CHECK(got_pass_len == strlen(passphrase));
    CHECK(strcmp(got_pass, passphrase) == 0);
    CHECK(seedkeeper_bip39_master_seed(out, out_len, got_seed, sizeof(got_seed),
                                       &got_seed_len) == 0);
    CHECK(got_seed_len == sizeof(seed));
    CHECK(memcmp(got_seed, seed, sizeof(seed)) == 0);
  }
}

/* List, delete and the card status, as the hub page does them. */
static void test_manage_flow(void) {
  applet_t a;
  kern_seedkeeper_t sk;
  kern_seedkeeper_header_t headers[MAX_SECRETS];
  size_t count;
  kern_seedkeeper_card_status_t status;
  kern_seedkeeper_memory_status_t mem;
  uint16_t id = 0;
  uint8_t fp[SEEDKEEPER_FINGERPRINT_SIZE];
  uint8_t blob[4] = {0x00, 0xAA, 0xBB, 0xCC};

  applet_reset(&a);
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);
  CHECK(seedkeeper_refresh(&sk) == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);

  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_DATA, 0, "one", blob,
                                 sizeof(blob), &id, fp) == 0);
  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_DATA, 0, "two", blob,
                                 sizeof(blob), &id, fp) == 0);
  CHECK(a.count == 2);

  count = MAX_SECRETS;
  CHECK(seedkeeper_list_headers(&sk, headers, &count) == 0);
  CHECK(count == 2);
  CHECK(strcmp(headers[0].label, "one") == 0);
  CHECK(strcmp(headers[1].label, "two") == 0);
  CHECK(headers[0].type == SEEDKEEPER_TYPE_DATA);

  CHECK(seedkeeper_card_status(&sk, &status) == 0);
  CHECK(status.setup_done == 1);
  CHECK(status.pin_tries_left == 5);
  CHECK(status.puk_tries_left == 1);

  CHECK(seedkeeper_memory_status(&sk, &mem) == 0);
  CHECK(mem.nb_secrets == 2);

  /* Delete the first one and walk the list again. */
  CHECK(seedkeeper_reset_secret(&sk, headers[0].id) == 0);
  count = MAX_SECRETS;
  CHECK(seedkeeper_list_headers(&sk, headers, &count) == 0);
  CHECK(count == 1);
  CHECK(strcmp(headers[0].label, "two") == 0);

  /* Deleting a secret that is gone reports it, it does not fail. */
  CHECK(seedkeeper_reset_secret(&sk, 0x7777) == 1);
}


/* First-time setup (INS 0x2A) on a blank applet, discarded random PUK,
 * strict payload, local validation and random fail-closed. */
static void test_setup_flow(void) {
  applet_t a;
  kern_seedkeeper_t sk;
  kern_seedkeeper_card_status_t status;
  int tx;

  applet_blank(&a);
  test_rand_fail = 0;
  test_rand_next = 0x10;
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);

  CHECK(seedkeeper_card_status(&sk, &status) == 0);
  CHECK(status.setup_done == 0);
  CHECK(status.pin_tries_left == 0);
  CHECK(status.puk_tries_left == 0);

  tx = a.tx_count;
  CHECK(seedkeeper_setup_card(&sk, "123") == SEEDKEEPER_ERR_ARGUMENT);
  CHECK(seedkeeper_setup_card(&sk, "1234\n") == SEEDKEEPER_ERR_ARGUMENT);
  CHECK(seedkeeper_setup_card(&sk, "12345678901234567") ==
        SEEDKEEPER_ERR_ARGUMENT);
  CHECK(a.tx_count == tx && a.setup_done == 0);

  test_rand_fail = 1;
  CHECK(seedkeeper_setup_card(&sk, "2468") == SEEDKEEPER_ERR_RANDOM);
  CHECK(a.tx_count == tx && a.setup_done == 0 && a.setup_count == 0);
  test_rand_fail = 0;

  test_rand_next = 0x10;
  CHECK(seedkeeper_setup_card(&sk, "2468") == 0);
  CHECK(a.tx_count == tx + 1);
  CHECK(a.setup_count == 1 && a.setup_done == 1);
  CHECK(strcmp(a.pin, "2468") == 0);
  CHECK(a.pin_tries == 5 && a.puk_tries == 1);
  /* Three independent 16-byte random values never shown/stored in sk. */
  for (int i = 0; i < 16; i++) {
    CHECK(a.last_setup_puk[i] == (uint8_t)(0x10 + i));
    CHECK(a.last_setup_pin1[i] == (uint8_t)(0x20 + i));
    CHECK(a.last_setup_puk1[i] == (uint8_t)(0x30 + i));
  }
  CHECK(memcmp(a.puk, a.last_setup_puk, 16) == 0);
  CHECK(sk.pin[0] == '\0' && sk.pin_verified == 0);

  CHECK(seedkeeper_card_status(&sk, &status) == 0);
  CHECK(status.setup_done == 1);
  CHECK(status.pin_tries_left == 5);
  CHECK(status.puk_tries_left == 1);

  /* Second setup is refused by the applet; the session layer checks
   * GET_STATUS before ever calling this. */
  tx = a.tx_count;
  CHECK(seedkeeper_setup_card(&sk, "9999") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_SETUP_ALREADY_DONE);
  CHECK(a.tx_count == tx + 1 && a.setup_count == 1);
  CHECK(strcmp(a.pin, "2468") == 0);

  /* The caller logs in via VERIFY_PIN after setup. */
  CHECK(seedkeeper_verify_pin(&sk, "2468") == 0);
  CHECK(sk.pin_verified == 1);
  CHECK(seedkeeper_verify_pin(&sk, "0000") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == 0x63C4);
  CHECK(seedkeeper_card_status(&sk, &status) == 0);
  CHECK(status.pin_tries_left == 4 && status.puk_tries_left == 1);
}

/* Change PIN (INS 0x44): secrets stay, wrong old burns one try, blocked
 * path surfaces 9C0C, malformed/new==old send no APDU. */
static void test_change_pin_flow(void) {
  applet_t a;
  kern_seedkeeper_t sk;
  uint8_t blob[4] = {0x00, 0xAA, 0xBB, 0xCC};
  uint8_t fp[SEEDKEEPER_FINGERPRINT_SIZE];
  uint8_t out[16];
  size_t out_len;
  uint16_t id = 0;
  int tx;

  applet_reset(&a);
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);
  CHECK(seedkeeper_refresh(&sk) == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);
  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_DATA, 0, "keep", blob,
                                 sizeof(blob), &id, fp) == 0);
  CHECK(a.count == 1);

  tx = a.tx_count;
  CHECK(seedkeeper_change_pin(&sk, "123456", "123456") ==
        SEEDKEEPER_ERR_ARGUMENT);
  CHECK(seedkeeper_change_pin(&sk, "123", "2468") == SEEDKEEPER_ERR_ARGUMENT);
  CHECK(seedkeeper_change_pin(&sk, "123456", "24\n8") ==
        SEEDKEEPER_ERR_ARGUMENT);
  CHECK(a.tx_count == tx && a.change_count == 0);

  /* Wrong current PIN burns exactly one attempt; secrets untouched. */
  CHECK(seedkeeper_change_pin(&sk, "000000", "2468") ==
        SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == 0x63C4);
  CHECK(sk.pin_verified == 0);
  CHECK(a.pin_tries == 4 && a.change_count == 0);
  CHECK(a.count == 1 && strcmp(a.pin, "123456") == 0);

  /* Correct current PIN: new PIN cached, tries reset, secrets kept. */
  CHECK(seedkeeper_change_pin(&sk, "123456", "2468") == 0);
  CHECK(strcmp(sk.pin, "2468") == 0);
  CHECK(sk.pin_verified == 1);
  CHECK(strcmp(a.pin, "2468") == 0);
  CHECK(a.pin_tries == 5 && a.change_count == 1 && a.count == 1);
  out_len = sizeof(out);
  CHECK(seedkeeper_export_secret(&sk, id, out, &out_len) == 0);
  CHECK(out_len == sizeof(blob) && memcmp(out, blob, sizeof(blob)) == 0);

  /* Old PIN is now wrong (burns one); new PIN works. */
  CHECK(seedkeeper_verify_pin(&sk, "123456") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == 0x63C4);
  CHECK(seedkeeper_verify_pin(&sk, "2468") == 0);
  CHECK(a.pin_tries == 5);

  /* Burn the PIN to blocked, then change reports 9C0C without changing. */
  for (int i = 0; i < 5; i++) {
    CHECK(seedkeeper_verify_pin(&sk, "0000") == SEEDKEEPER_ERR_STATUS);
  }
  CHECK(sk.last_sw == 0x63C0);
  CHECK(a.pin_tries == 0);
  CHECK(seedkeeper_verify_pin(&sk, "2468") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_PIN_BLOCKED);
  tx = a.tx_count;
  CHECK(seedkeeper_change_pin(&sk, "2468", "13579") ==
        SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_PIN_BLOCKED);
  CHECK(a.tx_count == tx + 1);
  CHECK(strcmp(a.pin, "2468") == 0 && a.count == 1);
}

/* Unblock PIN (INS 0x46) semantics used by the v0.2 reset burn: correct
 * PUK aborts/unblocks, wrong PUK burns to FF00 and wipes, and setup again
 * reinitializes the card. */
static void test_reset_burn_flow(void) {
  applet_t a;
  kern_seedkeeper_t sk;
  kern_seedkeeper_card_status_t status;
  uint8_t blob[4] = {0x00, 0xAA, 0xBB, 0xCC};
  uint8_t fp[SEEDKEEPER_FINGERPRINT_SIZE];
  uint16_t id = 0;

  /* Correct PUK mid-burn: 9000, PIN unblocked, secrets kept. */
  applet_reset(&a);
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);
  CHECK(seedkeeper_refresh(&sk) == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);
  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_DATA, 0, "keep", blob,
                                 sizeof(blob), &id, fp) == 0);
  /* PIN not blocked: UnblockPIN is refused 9C03, PUK counter intact. */
  CHECK(seedkeeper_unblock_pin(&sk, "testpuk1") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_OPERATION_NOT_ALLOWED);
  CHECK(a.puk_tries == 1 && a.count == 1);
  /* Malformed PUK sends nothing (local policy). */
  int tx = a.tx_count;
  CHECK(seedkeeper_unblock_pin(&sk, "12") == SEEDKEEPER_ERR_ARGUMENT);
  CHECK(a.tx_count == tx);
  for (int i = 0; i < 5; i++)
    CHECK(seedkeeper_verify_pin(&sk, "0000") == SEEDKEEPER_ERR_STATUS);
  CHECK(a.pin_tries == 0 && sk.last_sw == 0x63C0);
  CHECK(seedkeeper_unblock_pin(&sk, "testpuk1") == 0);
  CHECK(a.pin_tries == 5 && sk.pin_verified == 0 && a.puk_tries == 1);
  CHECK(a.count == 1 && strcmp(a.pin, "123456") == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);

  /* Wrong PUK with two PUK tries: continue (63C1), then FF00 wipe. */
  applet_reset(&a);
  a.puk_tries = 2;
  seedkeeper_init(
      &sk, (kern_seedkeeper_transport_t){.transmit = applet_transmit}, &a);
  CHECK(seedkeeper_refresh(&sk) == 0);
  CHECK(seedkeeper_verify_pin(&sk, "123456") == 0);
  CHECK(seedkeeper_import_secret(&sk, SEEDKEEPER_TYPE_DATA, 0, "gone", blob,
                                 sizeof(blob), &id, fp) == 0);
  for (int i = 0; i < 5; i++)
    CHECK(seedkeeper_verify_pin(&sk, "0000") == SEEDKEEPER_ERR_STATUS);
  CHECK(a.pin_tries == 0);
  CHECK(seedkeeper_unblock_pin(&sk, "wrongpuk") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == 0x63C1);
  CHECK(a.puk_tries == 1 && a.setup_done == 1 && a.count == 1);
  CHECK(seedkeeper_unblock_pin(&sk, "wrongpuk") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_RESET_TO_FACTORY);
  CHECK(a.setup_done == 0 && a.count == 0 && a.reset_count == 1);
  CHECK(sk.pin[0] == '\0');
  CHECK(seedkeeper_card_status(&sk, &status) == 0);
  CHECK(status.setup_done == 0);
  CHECK(status.pin_tries_left == 0 && status.puk_tries_left == 0);
  /* Old setup commands are refused until setup again. */
  CHECK(seedkeeper_verify_pin(&sk, "123456") == SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_SETUP_NOT_DONE);
  CHECK(seedkeeper_change_pin(&sk, "123456", "2468") ==
        SEEDKEEPER_ERR_STATUS);
  CHECK(sk.last_sw == SEEDKEEPER_SW_SETUP_NOT_DONE);

  /* The wiped card can be set up again with a new PIN. */
  test_rand_fail = 0;
  test_rand_next = 0x40;
  CHECK(seedkeeper_setup_card(&sk, "2468") == 0);
  CHECK(a.setup_done == 1 && a.setup_count == 1 && a.count == 0);
  CHECK(a.pin_tries == 5 && a.puk_tries == 1);
  CHECK(seedkeeper_verify_pin(&sk, "2468") == 0);
}

int main(void) {
  test_new_seed_flow();
  test_backup_flow();
  test_manage_flow();
  test_setup_flow();
  test_change_pin_flow();
  test_reset_burn_flow();

  if (failures) {
    fprintf(stderr, "seedkeeper flows: %d checks failed\n", failures);
    return 1;
  }
  printf("seedkeeper flows: checks passed\n");
  return 0;
}
