#ifdef __cplusplus
extern "C" {
#endif

#ifndef KERN_NFC_MOCK_H
#define KERN_NFC_MOCK_H

/* goldfish-nexus: in-process virtual SeedKeeper card backend (host only).
 *
 * Implements kern_nfc_reader_ops_t over a small SeedKeeper applet v0.1
 * emulation: SELECT, GET_STATUS, secure channel (INS 0x81/0x82), PIN,
 * list/import/export/generate/reset, with authentikey recovery,
 * export signatures and secure-channel response encryption.  Lets the
 * real SeedKeeper stack and Goldfish's card UI run headlessly without a
 * PC/SC reader or card.
 *
 * Card defaults: PIN "123456" (override GOLDFISH_NFC_MOCK_PIN), two
 * preloaded BIP39 Masterseeds: "Sim seed 12" (all-zero entropy,
 * abandon...about) and "Sim seed 24" (mixed 24-word test seed), 5 PIN
 * tries. */
#include "nfc_backend.h"

#if defined(KERN_NFC_BACKEND_MOCK)
extern const kern_nfc_reader_ops_t kern_nfc_mock_ops;
/* Restore the initial card state (preloaded seed, PIN tries, empties the
 * rest).  Safe to call from host tests and startup. */
void kern_nfc_mock_reset(void);
void kern_nfc_mock_delay(int ms);
void kern_nfc_mock_drop_after_login(int swap);
void kern_nfc_mock_swap(int which);
void kern_nfc_mock_replay(int on);
void kern_nfc_mock_drop_next(int swap);
void kern_nfc_mock_stats(int which, int *pin_sent, int *saves, int *deletes);
#endif

#endif

#ifdef __cplusplus
}
#endif
