# components/nfc

NFC reader dispatcher for the SeedKeeper card stack. The pages see one
interface (`nfc.h`): open a reader, bring up one ISO-DEP card, exchange
APDUs. Which chip does that is a build-time backend choice behind
`kern_nfc_reader_ops_t` (`nfc_backend.h`); exactly one backend is linked,
selected by `KERN_NFC_BACKEND_*` (Kconfig/CMakeLists wire it for ESP-IDF).

This component is fork-only: upstream declined NFC integration
(external-device policy), so there is no ESP-IDF/PN532 backend.
The BCM2079x backend is Nexus 5-specific: the kernel driver
provides framed packet transport over `/dev/bcm2079x` (CONFIG_NFC
is off; there is no kernel NCI core), and the NCI protocol —
discover/activate/ISO-DEP APDU exchange — lives in `nfc_nci.c`.

Backends:

* `nfc_pcsc.c` — host PC/SC backend (simulator only): lets the
  simulator run the pages against a real card in any CCID reader via
  pcscd. In goldfish-nexus sim builds, link it with
  `scripts/build-sim.sh --pcsc` (`GOLDFISH_NEXUS_PCSC=1`) and select
  it at runtime with `GOLDFISH_NFC_PCSC=1`.
* No backend (`KERN_NFC_BACKEND_NONE`) — dispatcher only; card
  operations fail cleanly so the pages stay usable for identification
  of the failure.

Backend contract notes:

* `prepare`/`wait_card` split `bring_up` so the UI can show the
  "tap now" prompt between powering the field and discovering the
  card; backends without the split fall back (`prepare` no-op,
  `wait_card` = `bring_up`).
* `reactivate` is an optional light-touch rediscover for handshake
  retries while the card stays in the field; `-1` means unsupported
  and callers fall back to a full prepare+wait.
* `cancel` must make a blocking bring-up/wait/transceive stop at its
  next step; the request is sticky until `reset_cancel`.

## goldfish-nexus port
Copied from kern-nexus `0da2c36`; see `docs/design.md`.  Simulator builds
use `KERN_NFC_BACKEND_MOCK` by default (`nfc_mock.c`, in-memory virtual
card, PIN `123456`) preloaded with two BIP39 masterseeds, `Sim seed 12`
(12 words) and `Sim seed 24` (24 words), so SeedKeeper load and every backup
flow can be tested without typing a seed; optional live PC/SC (build with
`scripts/build-sim.sh --pcsc`, then `GOLDFISH_NFC_PCSC=1` at runtime);
the Nexus 5 device build uses `KERN_NFC_BACKEND_BCM2079X=1` over
`/dev/bcm2079x`.
