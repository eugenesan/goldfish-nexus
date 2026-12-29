# SeedKeeper host provisioning (Ubuntu 26.04)

This page covers **host-side** provisioning of a SeedKeeper v0.2 JavaCard for
use with Goldfish: GlobalPlatform install of the pinned applet CAP over a USB
CCID reader, first-time applet setup with the public default PIN `123456`, then
securing the card on the signer before any real secret is stored.

Host-only: none of this tooling is linked into or shipped on the Nexus 5; the
signer runs no Python. The signer's own card-maintenance UI (Change PIN,
Factory reset, blank-card setup) is documented in
[`components/seedkeeper/README.md`](../components/seedkeeper/README.md).

Everything below assumes an **Ubuntu 26.04** host. The scripts warn on other
releases and may still work best-effort, but the pinned apt packages below are
for 26.04.

## Why the default PIN is not security

Provisioning finishes with applet setup using PIN **`123456`** (the
SeedSigner/Krux/pysatochip test default), `pin_tries=5`, `ublk_tries=1`, and a
random discarded PUK. That means:

* the card is **provisioned, not secured**;
* `123456` is public knowledge — never load a real seed or password before
  changing it on the signer;
* the PUK is random and discarded by design: **there is no PIN recovery**;
* forgetting the user PIN means **factory reset** on the signer (secrets are
  lost, the card becomes blank and reusable); never use reset as a PIN change
  when secrets must survive.

On the signer: **SeedKeeper -> Change PIN** (default `123456` -> your PIN; all
secrets are kept) is the normal securing step. The destructive alternative,
only when you accept losing all secrets, is Factory reset then Set up card;
v0.2 reset burns the PIN tries and the PUK try until the applet answers
`FF00`.

## Requirements and pinned artifact cache

`scripts/seedkeeper-provision-requirements.sh` is the matching host check /
installer. Default is `--check-only` (inspect and report without changing the
host); `--install` is explicit and prints every apt/pip/systemctl command it
runs (prefixing `sudo` when not root; no silent sudo). It does **not** rely on
a side-by-side external artifact checkout: dependencies are fetched by
[`scripts/seedkeeper-provision-downloads.py`](../scripts/seedkeeper-provision-downloads.py)
into the checkout's persistent `artifacts/downloads/seedkeeper/` cache
(override the root with `GOLDFISH_NEXUS_DOWNLOADS`), SHA-256 verified before
use, and only then installed.

The requirements script uses **three independent dependency trees** so a host
only needs the flow it actually runs:

| Tree | Installs | Checks / purpose |
|---|---|---|
| `gp` | apt: `pcscd`, `libpcsclite1`, `pcsc-tools`, `default-jre-headless`; fetches/verifies cached `java/gp.jar` (`GP_JAR` override) | PC/SC daemon/reader, Java runtime, `gp.jar`; manual GlobalPlatformPro operations (list/uninstall/install) |
| `pygp` | apt: `pcscd`, `libpcsclite1`, `pcsc-tools`, `python3`, `python3-pip`, `python3-setuptools`, `python3-pyscard`; downloads+verifies `capfile` and `pygp` artifacts; installs the verified local files with pip `--no-index` | PC/SC daemon/reader; pinned cache hashes; imports `smartcard`, `pysatochip`, pinned `pygp` (`install_capfile`/`delete_package` API), `Cryptodome`; full `seedkeeper-provision.py` flow |
| `cap` | apt: `default-jdk-headless`, `ant`; fetches/verifies cached `java/ant-javacard.jar`, `java/jc304_kit` and `src/Seedkeeper-Applet` (`ANT_JAVACARD_JAR`/`JC304_KIT`/`SEEDKEEPER_APPLET_SRC` overrides) | `java`, `javac`, `ant`, cached CAP build inputs; optional `--build-cap` flow (best effort) |

The `pygp` tree's Python packages are pinned to exact versions validated on
Ubuntu 26.04/Python 3.14 (2026-12-29): direct `pycryptodomex==3.23.0`, pinned
`pygp` and `pysatochip` archives, plus transitive `cryptography==51.0.1`,
`pyopenssl==26.5.1`, `ecdsa==0.19.2`, `pyaes==1.6.1`, `cffi==2.1.1`,
`pycparser==3.12`, `six==1.17.0`, `certifi==2026.1.4`; `pyscard` comes from
Ubuntu's `python3-pyscard` 2.3.1 (matching SeedSigner's `pyscard==2.3.1`).
Note: `pygp` uses legacy 2-key TripleDES for SCP02 through `cryptography`;
cryptography 51 emits a `CryptographyDeprecationWarning` for that call.
`seedkeeper-provision.py` suppresses that specific warning (SCP02 requires
legacy 3DES) and the pinned `cryptography` keeps the tested behavior stable.

### Explicit download -> verify -> local install (no PIP URLs)

Python/artifact acquisition is split into three explicit steps; the
requirements script never hands a network URL to pip:

1. **Download and verify:** the downloader fetches each pinned HTTPS URL into
   a temporary `.part` file, checks the SHA-256 over the downloaded bytes,
   deletes the temporary file on mismatch, and only then moves the verified
   file into `artifacts/downloads/seedkeeper/`. A cached file is re-verified
   on every use; a corrupted cached file fails closed (it is not silently
   overwritten — remove it and re-fetch).
2. **List verified local inputs:** `--paths pygp` re-verifies the cache and
   prints only the local verified file paths.
3. **Local install:** `pip install --user --break-system-packages --no-index
   --no-deps --no-build-isolation --no-cache-dir <local files>` installs those
   verified local archives/wheels without a package index or build isolation.
   `python3-setuptools` is part of the apt prereqs for the `pyaes` source
   archive.

Pinned identities (full URL/SHA-256 manifest:
`python3 scripts/seedkeeper-provision-downloads.py --list`):

* prebuilt SeedKeeper CAP `SeedKeeper-0.2-official.cap` from the SeedSigner
  fork commit `3e87710066b7aa65ef4e46965605ede9e7202c00`, SHA-256
  `28dbae3c7c130a6f7d0e6d05f41386ffd93976fd290eaa5d8db708b9903dabcd`;
* `pygp` fork commit `e316f6b427b7d1020cf24d082f28bd7be7d3874c` and
  `pysatochip` fork commit `d77e311e0cd39193c9b2c03a1ab5f69421b8f4d5`
  (plus the exact Python package pins above from PyPI files);
* Java GlobalPlatformPro `gp.jar` v25.10.20 and `ant-javacard.jar` v23.08.29;
* Oracle Java Card SDK archive `martinpaljak/oracle_javacard_sdks` commit
  `b8a59c0e76454a0c8542dc49cd8b442fa6fd100c` and Seedkeeper-Applet source
  commit `2e59f0653c5dd39f6793ee5c41ee7344ffdeb48f`.

No APT package caching is used: the apt step is a normal
`apt-get update` / `apt-get install`; only the explicitly pinned artifacts
above are cached under `artifacts/downloads/seedkeeper/`.

Host-script tests cover the self-fetching workflow and failure behavior
without the network via mocked/local file URLs: fetch + cache hit re-verify,
checksum mismatch deletes the bad download, corrupt cached file fails closed
without re-fetching, archive extraction path safety, CLI `--fetch`/`--check`/
`--paths`, plus a real `pip --no-index` install of a fetched/verified local
wheel into a temporary target. Run them with
`python3 scripts/test_seedkeeper_provision.py` (also part of
`scripts/run-tests.sh`).

CAP-build tree caveat: the fork's ant template and Oracle `jc304_kit`
converter target the JDK 8 era, and SeedKeeper-Applet's Gradle wrapper is
Gradle 4.10; modern JDKs (21/25) may be refused by the old tooling. Treat the
build tree as **best effort on Ubuntu 26.04** and use the pinned prebuilt CAP
by default; do not assume a reproducible build on 26.04 without verifying it.

Defaults and messages:

* `--check-only` (default) reports all three trees unless `--tree NAMES` is
  given; `--strict` exits non-zero when the checked tree(s) are incomplete
  (without `--tree`, strict applies to the default `pygp` tree).  Each check
  prints what it is about to inspect before running it.
* `--install` defaults to the `pygp` tree; `--tree gp`, `--tree pygp`,
  `--tree cap`, `--tree all` (repeatable/comma-separated) select trees.
  `--with-gp-java` and `--with-build-tools` remain aliases that add the `gp`
  or `cap` tree.  Before each system/Python command the script prints what it
  is installing (system packages per tree, pinned cache fetch/verify, local
  Python packages into the user environment) and prints completion lines
  afterward.
* `--install` prints the exact `sudo apt-get`, `systemctl`, downloader, and
  `python3 -m pip` commands; it never invokes sudo silently.
* `seedkeeper-provision.py` prints at runtime which flow/dependencies it
  selected: CAP source (pinned prebuilt file from the artifact cache vs
  `--build-cap`), dependency availability (`pyscard`, `pygp`, `pysatochip`,
  `pycryptodomex`, optional Java/CAP tools), GP backend (`pygp`), applet setup
  backend (`pysatochip`), and the card flow. Missing `pygp`-tree dependencies
  are reported before any card access with the exact `--install --tree pygp`
  command to run.

See [`scripts/README.md`](../scripts/README.md) for the full script list.

## Pinned artifact cache

`scripts/seedkeeper-provision-downloads.py` is host-only (stdlib Python) and
uses exact URL + SHA-256 entries for every artifact group:

| Group | Contents |
|---|---|
| `capfile` | pinned prebuilt `SeedKeeper-0.2-official.cap` |
| `pygp` | pinned `pygp`/`pysatochip` source archives and Python wheels/sdists |
| `gp` | GlobalPlatformPro `gp.jar` (manual GP tree) |
| `cap` | `ant-javacard.jar`, Oracle `jc304_kit` (extracted from the pinned SDK archive) and Seedkeeper-Applet source (extracted from the pinned GitHub archive) |

```sh
python3 scripts/seedkeeper-provision-downloads.py --list          # groups, URLs, SHA-256s
python3 scripts/seedkeeper-provision-downloads.py --fetch capfile  # prebuilt CAP only
python3 scripts/seedkeeper-provision-downloads.py --fetch capfile,pygp
python3 scripts/seedkeeper-provision-downloads.py --check all      # verify cache/extractions
python3 scripts/seedkeeper-provision-downloads.py --paths pygp     # verified local pip inputs
```

Cache location defaults to `artifacts/downloads/seedkeeper/` (ignored by git);
`GOLDFISH_NEXUS_DOWNLOADS` or `--cache-dir` override it. Downloads are
HTTP(S) only (`https://` pinned URLs), never executed before hash
verification, and archive extraction rejects absolute/`..` paths.

## Provisioning workflow

Run from the repository checkout:

```sh
# 1. Inspect (no changes). Install only the tree you need:
bash scripts/seedkeeper-provision-requirements.sh --check-only
bash scripts/seedkeeper-provision-requirements.sh --install --tree pygp
# GP-only manual work: --install --tree gp
# Optional CAP build tools: --install --tree cap

# 2. Verify the cached CAP hash and plan (no card operations):
python3 scripts/seedkeeper-provision.py --dry-run

# 3. Provision a virgin card (add --force-reinstall only to wipe an existing one):
python3 scripts/seedkeeper-provision.py
```

Default CAP lookup is `$SEEDKEEPER_CAP`, then the cached
`artifacts/downloads/seedkeeper/cap/SeedKeeper-0.2-official.cap`, then
`javacard-cap/SeedKeeper-0.2-official.cap`. The pinned
`SeedKeeper-0.2-official.cap` has SHA-256:

```
28dbae3c7c130a6f7d0e6d05f41386ffd93976fd290eaa5d8db708b9903dabcd  SeedKeeper-0.2-official.cap
```

The script **fails closed** if the CAP hash differs; `--allow-unverified-cap`
overrides loudly with a red warning. It also requires a virgin card: it sends
`SELECT` for the SeedKeeper AID and refuses unless that returns `6A82`
(no applet); any other read failure fails closed. `--force-reinstall` first
deletes the existing package (with a red wipe warning); partial
`install_capfile` failures attempt `delete_package` rollback.

GlobalPlatform keys default to the well-known development key
`404142434445464748494A4B4C4D4E4F`; pass one key with `--gp-key HEX` or an
environment variable holding one key or `enc:mac:dek` with `--gp-keys-env VAR`.
Authentication failure aborts before any delete/install (unlike the SeedSigner
fork, which logs and continues). Storage defaults to 8 KB
(`application_specific_parameters="1FFF"`); `--storage 4K|8K|16K|32K|64K`
selects `0FFF/1FFF/3FFF/7FFF/FFFF`.

After GP install the script runs applet setup (`INS 0x2A`) with PIN `123456`,
`pin_tries=5`, `ublk_tries=1` and three independent random 16-byte values
(PUK0, dummy PIN1, dummy PUK1) that are never printed or stored. It then
`VERIFY_PIN`s and `GET_STATUS`s and prints `setup_done` and available tries,
followed by the red warning to **secure the card on the signer (Change PIN)
before loading any real secret**.

### Readers

Use a **contact USB CCID reader** for GlobalPlatform applet loading. Some
contactless/NFC readers are less reliable for flashing applets; if an install
fails, try a contact reader. The ACS ACR 122U is known to be unreliable for
flashing applets (it is fine for normal card use afterwards).

### Recovery if GP load is interrupted

The script tries `pygp.delete_package` rollback on a failed
`install_capfile`. If the process/reader/connection is interrupted mid-load,
the card may contain a partial package: delete the leftover package (for
example with the same script's `--force-reinstall` on a re-run, or via
GlobalPlatformPro `gp.jar`/another pygp session), then retry the install. This
is destructive to any secrets already on the card; provision only virgin cards
or cards you intend to wipe.

### `--build-cap` (optional)

`python3 scripts/seedkeeper-provision.py --build-cap` builds SeedKeeper v0.2
from the cached Seedkeeper-Applet source
(`artifacts/downloads/seedkeeper/src/Seedkeeper-Applet`, Toporin commit
`2e59f0653c5dd39f6793ee5c41ee7344ffdeb48f`; override with
`SEEDKEEPER_APPLET_SRC`) using a **generated** ANT XML from trusted hard-coded
constants (package/applet AID, version 0.2,
`org.seedkeeper.applet.SeedKeeper`, cached `ant-javacard.jar` and cached
`jc304_kit`). It never reads or executes a build file from removable media.
The built CAP is still SHA-256 checked against the pinned hash unless
`--allow-unverified-cap` is given; use the pinned prebuilt CAP unless you are
actively validating that build tier. Fetch the build inputs with
`bash scripts/seedkeeper-provision-requirements.sh --install --tree cap` (or
`python3 scripts/seedkeeper-provision-downloads.py --fetch cap`).

Why `jc304_kit` is fetched rather than vendored: it is the Oracle Java Card
3.0.4 Development Kit (`lib/tools.jar`/converter), not open-source software;
its `legal/Distribution_ReadME.txt` imposes Oracle redistribution
conditions, so it should not be committed into this repository. It is still
available from the maintained `martinpaljak/oracle_javacard_sdks` mirror
(commit `b8a59c0e76454a0c8542dc49cd8b442fa6fd100c`). The downloader fetches
that commit archive (SHA-256
`12564bd65868b0edbaf6fba04a0e138a56d71a6870a36e51a82c27fab2f6765f`) into the
ignored cache and extracts only `jc304_kit/`. It is required **only** for the
optional `--build-cap` flow because `ant-javacard` invokes the SDK converter
to produce a CAP; normal provisioning uses the pinned prebuilt CAP and needs
no Java, `ant-javacard` or `jc304_kit`.

### Optional polkit rule (local policy weakening)

If PC/SC access fails with a polkit denial, a root-owned optional rule can
allow local users to access pcscd. This is **not installed silently** and is
a security trade-off: it lets any local user on the host talk to the card
reader (including reading/provisioning cards while you use it). Use it only
on a dedicated provisioning host.

```sh
sudo install -o root -g root -m 0644 /dev/stdin \
  /etc/polkit-1/rules.d/99-pcscd.rules <<'EOF'
polkit.addRule(function(action, subject) {
    if (action.id == "org.debian.pcsc-lite.access_card") {
        return polkit.Result.YES;
    }
});
polkit.addRule(function(action, subject) {
    if (action.id == "org.debian.pcsc-lite.access_pcsc") {
        return polkit.Result.YES;
    }
});
EOF
sudo systemctl restart pcscd
```

## Official pysatochip CLI (supported manual alternative)

For ad-hoc manual setup/reset/inspection by a developer who already has a card
and a CCID reader, the supported alternative is `Toporin/pysatochip`'s CLI:

* upstream CLI docs: <https://github.com/Toporin/pysatochip/blob/master/README-CLI.md>
* upstream CLI script: <https://github.com/Toporin/pysatochip/blob/master/tools/satochip_cli.py>
* upstream applet test harness: <https://github.com/Toporin/pysatochip/blob/master/test_seedkeeper.py>

Install it with `pip install "pysatochip[CLI]"` (or from a source checkout),
then with a CCID reader attached:

```sh
# Setup a virgin card (prompts for the PIN; PUK is random + discarded with
# ublk_tries=1; --label sets a card label where supported):
python3 satochip_cli.py common-initial-setup

# Destructive factory reset (dispatches by card version; see below):
python3 satochip_cli.py common-reset-factory

# Sanity checks:
python3 satochip_cli.py seedkeeper-list-secret-headers
python3 satochip_cli.py --help
python3 satochip_cli.py <command> --help
```

`common-reset-factory` dispatches by card version and is destructive on all:

* **v0.1 (legacy `0xFF`):** reset is triggered by sending the legacy
  reset instruction and removing/reinserting the card a fixed number of times
  without another command in between. Our device firmware does not implement
  this legacy removal sequence; the file is future work there.
* **v0.2 (burn):** wrong PIN entries burn the PIN counter to blocked, then
  wrong PUK entries burn the PUK counter; at zero PUK tries the applet calls
  `resetToFactory()` and answers `FF00` (all secrets, label/NFC policy and
  setup state are wiped; logs and authentikey survive). With a random
  discarded PUK, the first PUK-stage entry completes the wipe.
* **v3 (newer flow):** the CLI uses the card/applet version-specific reset
  path for newer applets. Treat it as destructive all the same: verify with
  `seedkeeper-list-secret-headers` and re-run card setup afterwards.

`python3 -m unittest -v test_seedkeeper.py` is the upstream **test-harness
reference, not a provisioning tool**: it assumes PIN `123456` and says
"ideally non-initialized card"; upstream TODOs leave factory reset and
block/unblock paths untested. Do not use it to provision production cards.

When to use which: use the **official CLI** for ad-hoc manual setup, reset or
inspection of an existing card/reader; use
[`scripts/seedkeeper-provision.py`](../scripts/seedkeeper-provision.py) for
repeatable virgin-card batches (pinned CAP check + GP install + default-PIN
handover). Both end at the same on-signer rule: **secure with Change PIN
before loading real secrets**.
