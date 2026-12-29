#!/usr/bin/env python3
"""Host-only SeedKeeper card provisioning over a USB CCID reader.

Workflow:
  1. verify a CAP by SHA-256 against the pinned SeedKeeper v0.2 manifest hash
     (or build it from source with --build-cap; still hash-verified unless
     --allow-unverified-cap is passed loudly),
  2. require a virgin card (SELECT shows no SeedKeeper applet; or delete the
     existing package first with --force-reinstall, which wipes its secrets),
  3. GP-load the applet through pygp (SCP02 over PC/SC; auth failure is fatal,
     install failure rolls back the package),
  4. run SeedKeeper INS 0x2A setup with the public default PIN 123456,
     pin_tries=5, ublk_tries=1, random discarded PUK/PIN1/PUK1,
  5. VERIFY_PIN and GET_STATUS, print a summary and the red "secure before
     loading real secrets" warning.

This file is host-only Python tooling: it is never linked into or shipped on
the signer and no Python runs on the target.  The signer's own Change PIN /
Factory reset flows live in components/seedkeeper + firmware/src/app/.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.metadata
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import warnings
from pathlib import Path
from xml.sax.saxutils import quoteattr

# pygp's SCP02 implementation uses legacy 2-key TripleDES through cryptography;
# modern cryptography emits a deprecation warning for that algorithm.  It is
# expected for SCP02 (and pinned/tested here), so suppress only that message.
warnings.filterwarnings("ignore", message=r".*TripleDES.*deprecated.*")

ROOT = Path(__file__).resolve().parent.parent

# Pinned SeedKeeper-0.2-official.cap from the SeedSigner fork's
# javacard-cap/javacard-cap.sha256.  Fetched and hash-verified into the
# checkout's artifacts/downloads/seedkeeper cache by
# scripts/seedkeeper-provision-downloads.py.
PINNED_CAP_SHA256 = "28dbae3c7c130a6f7d0e6d05f41386ffd93976fd290eaa5d8db708b9903dabcd"
PINNED_CAP_NAME = "SeedKeeper-0.2-official.cap"
DOWNLOADER_HINT = "python3 scripts/seedkeeper-provision-downloads.py"

DEFAULT_PIN = "123456"
PIN_TRIES = 5
PUK_TRIES = 1
DEFAULT_GP_KEY = "404142434445464748494A4B4C4D4E4F"
SEEDKEEPER_AID_HEX = "536565644B6565706572"
STORAGE_PARAMS = {
    "4K": "0FFF",
    "8K": "1FFF",
    "16K": "3FFF",
    "32K": "7FFF",
    "64K": "FFFF",
}
DEFAULT_STORAGE = "1FFF"

# Trusted CAP build constants (SeedKeeper-Applet) -- never read from media XML.
CAP_BUILD_APPLET_CLASS = "org.seedkeeper.applet.SeedKeeper"
CAP_BUILD_PACKAGE_AID = "536565644B6565706572"
CAP_BUILD_INSTANCE_AID = CAP_BUILD_PACKAGE_AID + "00"
CAP_BUILD_VERSION = "0.2"
CAP_BUILD_SOURCES_REL = Path("src/main/java/org/seedkeeper/applet")


class ProvisionError(RuntimeError):
    pass


def red(text: str) -> str:
    if sys.stdout.isatty():
        return f"\033[31m{text}\033[0m"
    return text


def _module_available(name: str) -> bool:
    if sys.modules.get(name) is not None:
        return True
    try:
        return importlib.util.find_spec(name) is not None
    except Exception:
        return False


def _module_version(dist_name: str) -> str:
    try:
        return importlib.metadata.version(dist_name)
    except Exception:
        return ""


def _dep_desc(module_name: str, dist_name: str | None = None) -> str:
    if not _module_available(module_name):
        return "MISSING"
    ver = _module_version(dist_name or module_name)
    return f"available ({ver})" if ver else "available"


def _download_root() -> Path:
    env = os.environ.get("GOLDFISH_NEXUS_DOWNLOADS")
    return Path(env).expanduser() if env else ROOT / "artifacts" / "downloads"


def _sk_cache_dir(*parts: str) -> Path:
    return _download_root() / "seedkeeper" / Path(*parts)


def _existing_tool(env_name: str, candidates) -> Path | None:
    val = os.environ.get(env_name)
    if val:
        p = Path(val).expanduser()
        return p if p.exists() else None
    for p in candidates:
        if p.exists():
            return p
    return None


def _gp_jar_candidates():
    return [_sk_cache_dir("java", "gp.jar")]


def _ant_javacard_candidates():
    return [_sk_cache_dir("java", "ant-javacard.jar")]


def _jc304_kit_candidates():
    return [_sk_cache_dir("java", "jc304_kit")]


def _applet_src_candidates():
    return [_sk_cache_dir("src", "Seedkeeper-Applet")]


def _pinned_cap_candidates():
    return [
        _sk_cache_dir("cap", PINNED_CAP_NAME),
        ROOT / "javacard-cap" / PINNED_CAP_NAME,
        Path.cwd() / "javacard-cap" / PINNED_CAP_NAME,
    ]


def _print_dependency_flow(args, cap_path: Path, cap_built: bool) -> list[str]:
    """Print the chosen dependency flow and return missing required pieces."""
    print("Flow dependencies:")
    print(f"  pyscard (smartcard): {_dep_desc('smartcard', 'pyscard')}")
    print(f"  pygp: {_dep_desc('pygp')}")
    print(f"  pysatochip: {_dep_desc('pysatochip')}")
    print(f"  pycryptodomex (Cryptodome): {_dep_desc('Cryptodome', 'pycryptodomex')}")
    java = shutil.which("java")
    gp_jar = _existing_tool("GP_JAR", _gp_jar_candidates())
    gp_manual = "available" if (java and gp_jar) else "not available"
    print(f"  Java GP tree (manual gp.jar): {gp_manual}"
          + (f" [java={java}, gp.jar={gp_jar}]" if gp_manual == "available" else ""))
    cap_tools = []
    for tool in ("java", "javac", "ant"):
        cap_tools.append(f"{tool}={'available' if shutil.which(tool) else 'MISSING'}")
    ant_jar = _existing_tool("ANT_JAVACARD_JAR", _ant_javacard_candidates())
    jckit = _existing_tool("JC304_KIT", _jc304_kit_candidates())
    cap_tools.append(f"ant-javacard.jar={'available' if ant_jar else 'MISSING'}")
    cap_tools.append(f"jc304_kit={'available' if jckit else 'MISSING'}")
    print("  CAP build tools (for --build-cap): " + ", ".join(cap_tools))

    missing = []
    for label, module in (("pyscard (smartcard)", "smartcard"),
                          ("pygp", "pygp"),
                          ("pysatochip", "pysatochip"),
                          ("pycryptodomex (Cryptodome)", "Cryptodome")):
        if not _module_available(module):
            missing.append(label)

    print("Chosen flow:")
    if cap_built:
        print("  CAP: build from source with --build-cap -> pinned SHA-256 verification")
    else:
        print(f"  CAP: pinned prebuilt file {cap_path} -> SHA-256 verification")
    if _module_available("pygp"):
        print("  GP: pygp (Python SCP02; fail-closed auth + rollback)")
    else:
        print("  GP: pygp required but MISSING" + (
            " (Java gp.jar is present for manual GP-only tasks, not used by this script)"
            if (java and gp_jar) else ""))
    if _module_available("pysatochip"):
        print("  Applet setup: pysatochip CardConnector.card_setup (INS 0x2A) + VERIFY_PIN/GET_STATUS")
    else:
        print("  Applet setup: pysatochip required but MISSING")
    if args.force_reinstall:
        print("  Virgin check: SELECT SeedKeeper (pyscard); then pygp delete_package (WIPES secrets) before install")
    else:
        print("  Virgin check: SELECT SeedKeeper (pyscard); refuse if present")
    print(f"  Card flow: virgin check -> GP install ({STORAGE_PARAMS.get(args.storage, args.storage)})"
          " -> INS 0x2A setup PIN 123456 -> host VERIFY_PIN/GET_STATUS")
    return missing


def _cap_build_dependency_summary() -> None:
    print("CAP build dependencies for --build-cap:")
    print(f"  java: {'available' if shutil.which('java') else 'MISSING'}, "
          f"javac: {'available' if shutil.which('javac') else 'MISSING'}, "
          f"ant: {'available' if shutil.which('ant') else 'MISSING'}")
    ant_jar = _existing_tool("ANT_JAVACARD_JAR", _ant_javacard_candidates())
    jckit = _existing_tool("JC304_KIT", _jc304_kit_candidates())
    print(f"  ant-javacard.jar: {ant_jar if ant_jar else 'MISSING'} "
          "(ANT_JAVACARD_JAR or cached java/ant-javacard.jar); "
          f"jc304_kit: {jckit if jckit else 'MISSING'} "
          "(JC304_KIT or cached java/jc304_kit)")
    print("  Fetch/verify cached CAP build inputs with: "
          "bash scripts/seedkeeper-provision-requirements.sh --install --tree cap")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def resolve_cap(args) -> Path:
    if args.build_cap:
        return build_cap()
    if args.cap:
        p = Path(args.cap).expanduser()
        if not p.is_file():
            raise ProvisionError(f"CAP file not found: {p}")
        return p
    env_cap = os.environ.get("SEEDKEEPER_CAP")
    if env_cap:
        p = Path(env_cap).expanduser()
        if not p.is_file():
            raise ProvisionError(f"SEEDKEEPER_CAP does not exist: {p}")
        return p
    for p in _pinned_cap_candidates():
        if p.is_file():
            return p
    raise ProvisionError(
        "SeedKeeper CAP not found. Fetch and SHA-256 verify the pinned CAP with "
        f"`{DOWNLOADER_HINT} --fetch capfile`, or pass --cap PATH (SHA-256 "
        f"{PINNED_CAP_SHA256}) or use --build-cap."
    )


def verify_cap(cap_path: Path, allow_unverified: bool) -> str:
    digest = sha256_file(cap_path)
    if digest != PINNED_CAP_SHA256:
        msg = (
            f"CAP SHA-256 mismatch for {cap_path}: got {digest}, "
            f"pinned {PINNED_CAP_SHA256} ({PINNED_CAP_NAME})"
        )
        if not allow_unverified:
            raise ProvisionError(msg + ". Refusing; pass --allow-unverified-cap to override loudly.")
        print(red("WARNING: " + msg + " -- continuing because --allow-unverified-cap was given."))
    else:
        print(f"CAP verified: {cap_path} sha256={digest}")
    return digest


def _find_build_tool(env_name: str, candidates) -> Path:
    val = os.environ.get(env_name)
    if val:
        p = Path(val).expanduser()
        if p.exists():
            return p
        raise ProvisionError(f"{env_name} does not exist: {p}")
    for p in candidates:
        if p.exists():
            return p
    raise ProvisionError(
        f"{env_name} not found (checked {', '.join(str(p) for p in candidates)}); "
        "fetch the pinned CAP build inputs with "
        "`bash scripts/seedkeeper-provision-requirements.sh --install --tree cap` "
        "or set the variable; see docs/seedkeeper-provisioning.md CAP build tier."
    )


def build_cap() -> Path:
    """Build SeedKeeper-0.2 from the cached Seedkeeper-Applet sources with a
    generated ANT file from trusted constants (never execute a build XML from
    removable media).  The output is still SHA-256 verified by the caller."""
    ant = shutil.which("ant")
    if not ant:
        raise ProvisionError("--build-cap requires ant (default-jdk-headless + ant; best effort on Ubuntu 26.04)")
    if not shutil.which("javac"):
        raise ProvisionError("--build-cap requires a JDK (javac not found); use the pinned prebuilt CAP by default")
    src_env = os.environ.get("SEEDKEEPER_APPLET_SRC")
    src_root = (Path(src_env).expanduser() if src_env else _applet_src_candidates()[0])
    src_dir = src_root / CAP_BUILD_SOURCES_REL
    if not src_dir.is_dir():
        raise ProvisionError(
            f"SeedKeeper applet sources not found: {src_dir}; fetch the pinned CAP "
            "build inputs with `bash scripts/seedkeeper-provision-requirements.sh "
            "--install --tree cap` or set SEEDKEEPER_APPLET_SRC."
        )
    ant_jar = _find_build_tool("ANT_JAVACARD_JAR", _ant_javacard_candidates())
    jckit = _find_build_tool("JC304_KIT", _jc304_kit_candidates())
    out_dir = Path(tempfile.mkdtemp(prefix="goldfish-seedkeeper-cap-"))
    out_cap = out_dir / "SeedKeeper-built-0.2.cap"
    xml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<project name="SeedKeeper-Build" default="build" basedir=".">\n'
        "  <description>Trusted generated SeedKeeper CAP build.</description>\n"
        f'  <taskdef name="javacard" classname="pro.javacard.ant.JavaCard" classpath={quoteattr(str(ant_jar))}/>\n'
        '  <target name="build">\n'
        "    <javacard>\n"
        f'      <cap jckit={quoteattr(str(jckit))} aid="{CAP_BUILD_PACKAGE_AID}" '
        f'version="{CAP_BUILD_VERSION}" output={quoteattr(str(out_cap))} '
        f'sources={quoteattr(str(src_dir))}>\n'
        f'        <applet class="{CAP_BUILD_APPLET_CLASS}" aid="{CAP_BUILD_INSTANCE_AID}"/>\n'
        "      </cap>\n"
        "    </javacard>\n"
        "  </target>\n"
        "</project>\n"
    )
    xml_path = out_dir / "seedkeeper-build.xml"
    xml_path.write_text(xml, encoding="utf-8")
    print(f"Building SeedKeeper CAP from {src_dir} with {ant} (no sudo)...")
    proc = subprocess.run([ant, "-f", str(xml_path)], capture_output=True, text=True)
    if proc.returncode != 0 or "BUILD SUCCESSFUL" not in proc.stdout:
        tail = (proc.stdout + "\n" + proc.stderr).strip().splitlines()[-12:]
        raise ProvisionError("CAP build failed:\n" + "\n".join(tail))
    if not out_cap.is_file():
        raise ProvisionError(f"CAP build reported success but {out_cap} was not created")
    return out_cap


def parse_gp_keys(args) -> tuple[str, str, str]:
    def validate(key: str, label: str) -> str:
        key = key.strip()
        if key.lower().startswith("0x"):
            key = key[2:]
        if not re.fullmatch(r"[0-9a-fA-F]{32}", key):
            raise ProvisionError(f"{label} must be a 16-byte hex key (32 hex characters)")
        return key.upper()

    if args.gp_key and args.gp_keys_env:
        raise ProvisionError("use either --gp-key or --gp-keys-env, not both")
    if args.gp_keys_env:
        raw = os.environ.get(args.gp_keys_env)
        if not raw:
            raise ProvisionError(f"environment variable {args.gp_keys_env} is empty or unset")
        parts = [p for p in re.split(r"[:,]", raw) if p.strip()]
        if len(parts) == 1:
            key = validate(parts[0], args.gp_keys_env)
            return key, key, key
        if len(parts) != 3:
            raise ProvisionError(f"{args.gp_keys_env} must hold one key or enc:mac:dek")
        return tuple(validate(p, args.gp_keys_env) for p in parts)  # type: ignore[return-value]
    key = validate(args.gp_key or DEFAULT_GP_KEY, "GlobalPlatform key")
    return key, key, key


def seedkeeper_applet_present() -> bool:
    """Return True if SELECT by the SeedKeeper AID answers 9000.  6A82 means no
    applet (virgin).  Any other read failure fails closed."""
    try:
        from smartcard.System import readers
    except Exception as exc:
        raise ProvisionError(f"pyscard/smartcard is not available: {exc}") from exc
    try:
        rs = list(readers())
    except Exception as exc:
        raise ProvisionError(f"could not enumerate PC/SC readers: {exc}") from exc
    if not rs:
        raise ProvisionError("no PC/SC reader found (pcscd running and a reader attached?)")
    apdu = [0x00, 0xA4, 0x04, 0x00, 0x0A] + list(bytes.fromhex(SEEDKEEPER_AID_HEX))
    last_err = None
    for reader in rs:
        conn = None
        try:
            conn = reader.createConnection()
            conn.connect()
            _data, sw1, sw2 = conn.transmit(apdu)
            sw = (int(sw1) << 8) | int(sw2)
            if sw == 0x9000:
                return True
            if sw == 0x6A82:
                return False
            raise ProvisionError(
                f"could not verify virgin card on {reader}: SELECT SeedKeeper returned {sw:04X}"
            )
        except ProvisionError:
            raise
        except Exception as exc:
            last_err = exc
            continue
        finally:
            if conn is not None:
                try:
                    conn.disconnect()
                except Exception:
                    pass
    raise ProvisionError(f"could not read a card on any PC/SC reader: {last_err}")


def _cap_info_aid(info):
    if hasattr(info, "get_aid"):
        return info.get_aid()
    if isinstance(info, dict):
        for key in ("aid", "AID", "package_aid"):
            if key in info:
                return info[key]
    return info


def _gp_close(pygp) -> None:
    close = getattr(pygp, "close", None)
    if callable(close):
        try:
            close()
        except BaseException:
            pass


def gp_install_cap(cap_path: Path, keys: tuple[str, str, str], present: bool,
                   force_reinstall: bool, storage_param: str, pygp=None) -> None:
    if pygp is None:
        try:
            import pygp  # type: ignore
        except Exception as exc:
            raise ProvisionError(f"pinned pygp is not installed: {exc}") from exc
    enc_key, mac_key, dek_key = keys
    try:
        try:
            pygp.terminal()
            pygp.card()
        except BaseException as exc:
            if isinstance(exc, (KeyboardInterrupt, SystemExit)):
                raise
            raise ProvisionError(f"GlobalPlatform card connection failed: {exc}") from exc
        try:
            pygp.auth(enc_key=enc_key, mac_key=mac_key, dek_key=dek_key,
                      keysetversion="00", securitylevel=pygp.SECURITY_LEVEL_C_MAC)
        except BaseException as exc:
            if isinstance(exc, (KeyboardInterrupt, SystemExit)):
                raise
            # Hardening vs the SeedSigner fork: never attempt install after auth failure.
            raise ProvisionError(f"GlobalPlatform authentication failed (nothing installed): {exc}") from exc

        if present and force_reinstall:
            print(red("WARNING: --force-reinstall will DELETE the existing SeedKeeper package and WIPE all secrets on this card."))
            try:
                info = pygp.get_cap_info(str(cap_path))
                aid = _cap_info_aid(info)
                pygp.delete_package(aid)
            except BaseException as exc:
                if isinstance(exc, (KeyboardInterrupt, SystemExit)):
                    raise
                raise ProvisionError(f"could not delete existing SeedKeeper package: {exc}") from exc

        try:
            pygp.install_capfile(str(cap_path), application_specific_parameters=storage_param)
        except BaseException as exc:
            if isinstance(exc, (KeyboardInterrupt, SystemExit)):
                raise
            rollback = "not attempted"
            try:
                info = pygp.get_cap_info(str(cap_path))
                aid = _cap_info_aid(info)
                pygp.delete_package(aid)
                rollback = "succeeded"
            except BaseException as rb_exc:
                if isinstance(rb_exc, (KeyboardInterrupt, SystemExit)):
                    raise
                rollback = f"failed: {rb_exc}"
            raise ProvisionError(f"install_capfile failed: {exc}; rollback {rollback}") from exc
    finally:
        _gp_close(pygp)


def _status_dict(result) -> dict:
    if isinstance(result, dict):
        return result
    if isinstance(result, (tuple, list)) and result:
        last = result[-1]
        if isinstance(last, dict):
            return last
    return {}


def _tries_from_status(status: dict) -> dict:
    out = {}
    aliases = {
        "pin": ("PIN0_remaining_tries", "pin_remaining_tries", "pin_tries_left"),
        "puk": ("PUK0_remaining_tries", "UBLK0_remaining_tries",
                "ublk0_remaining_tries", "puk_remaining_tries"),
    }
    for label, names in aliases.items():
        for name in names:
            if isinstance(status.get(name), int):
                out[label] = status[name]
                break
    if not out:
        for key, val in status.items():
            low = key.lower()
            if isinstance(val, int) and ("tries" in low or "remaining" in low):
                out[key] = val
    return out


def provision_applet_setup(connector=None) -> tuple[dict, dict]:
    """SETUP a virgin SeedKeeper applet with PIN 123456, then VERIFY_PIN and
    GET_STATUS.  Never prints or returns random PUK/PIN1/PUK1 values."""
    if connector is None:
        try:
            from pysatochip.CardConnector import CardConnector  # type: ignore
        except Exception as exc:
            raise ProvisionError(f"pysatochip is not installed: {exc}") from exc
        connector = CardConnector(card_filter=["seedkeeper"])
    status = {}
    try:
        # Let pysatochip's observer/thread connect, as SeedSigner does.
        time.sleep(0.6)
        last_exc = None
        for _ in range(10):
            try:
                result = connector.card_get_status()
                status = _status_dict(result)
                if status:
                    break
            except Exception as exc:
                last_exc = exc
                status = {}
            time.sleep(0.5)
        if not status:
            raise ProvisionError(f"could not connect to SeedKeeper applet: {last_exc or 'no status'}")
        if getattr(connector, "needs_secure_channel", False):
            try:
                connector.card_initiate_secure_channel()
            except Exception as exc:
                raise ProvisionError(f"secure-channel init failed: {exc}") from exc
        if status.get("setup_done"):
            raise ProvisionError(
                "Card is already set up; refusing to overwrite its PIN. "
                "Secure/change it on the signer (Change PIN), or use Factory reset there."
            )
        pin_list = list(DEFAULT_PIN.encode("utf-8"))
        puk0 = list(os.urandom(16))
        pin1 = list(os.urandom(16))
        puk1 = list(os.urandom(16))
        try:
            response, sw1, sw2 = connector.card_setup(
                PIN_TRIES, PUK_TRIES, pin_list, puk0,
                1, 1, pin1, puk1,
                32, 0x0000, 0x01, 0x01, 0x01,
                option_flags=0, hmacsha160_key=None, amount_limit=0,
            )
        finally:
            for secret_list in (puk0, pin1, puk1):
                secret_list[:] = [0] * len(secret_list)
        if (int(sw1), int(sw2)) != (0x90, 0x00):
            raise ProvisionError(f"card_setup failed: SW={int(sw1):02X}{int(sw2):02X}")
        connector.set_pin(0, pin_list)
        response, sw1, sw2 = connector.card_verify_PIN()
        if (int(sw1), int(sw2)) != (0x90, 0x00):
            raise ProvisionError(f"VERIFY_PIN failed after setup: SW={int(sw1):02X}{int(sw2):02X}")
        status = _status_dict(connector.card_get_status())
        if not status.get("setup_done"):
            raise ProvisionError("GET_STATUS did not report setup_done after setup")
        return status, _tries_from_status(status)
    except ProvisionError:
        raise
    except BaseException as exc:
        if isinstance(exc, (KeyboardInterrupt, SystemExit)):
            raise
        raise ProvisionError(f"SeedKeeper applet setup failed: {exc}") from exc
    finally:
        try:
            connector.card_disconnect()
        except Exception:
            pass


def print_provisioned_summary(status: dict, tries: dict) -> None:
    print("\nSeedKeeper card provisioned:")
    print(f"  setup_done: {bool(status.get('setup_done'))}")
    if "pin" in tries:
        print(f"  PIN tries left: {tries['pin']}")
    if "puk" in tries:
        print(f"  PUK tries left: {tries['puk']}")
    if not tries:
        print("  tries: not reported by pysatochip GET_STATUS")
    print(red(
        "WARNING: the default PIN is public knowledge (123456) — "
        "secure the card on the signer (SeedKeeper -> Change PIN) before loading any real secret."
    ))


def run_provision(args) -> int:
    if args.build_cap:
        print("Flow selection: CAP = build from source (--build-cap).")
        _cap_build_dependency_summary()
        cap_path = resolve_cap(args)
        cap_built = True
    else:
        cap_path = resolve_cap(args)
        print(f"Flow selection: CAP = pinned prebuilt file ({cap_path}); no Java/CAP build needed.")
        cap_built = False
    verify_cap(cap_path, args.allow_unverified_cap)
    keys = parse_gp_keys(args)
    storage_param = STORAGE_PARAMS.get(args.storage, args.storage)
    if storage_param not in STORAGE_PARAMS.values():
        raise ProvisionError(f"invalid storage parameter: {args.storage} (use 4K/8K/16K/32K/64K)")

    missing = _print_dependency_flow(args, cap_path, cap_built)
    if args.dry_run:
        print("Dry run (no card operations):")
        print(f"  CAP: {cap_path}")
        print(f"  GP storage parameter: {storage_param}")
        if missing:
            print("  Missing dependencies (not enforced for --dry-run): " + ", ".join(missing))
        print("  Would run the card flow above.")
        return 0

    if missing:
        msg = (
            "missing Python dependency for the pygp provisioning flow: "
            + ", ".join(missing)
            + ". Install the pygp dependency tree with: "
            "bash scripts/seedkeeper-provision-requirements.sh --install --tree pygp"
        )
        raise ProvisionError(msg)

    present = seedkeeper_applet_present()
    if present and not args.force_reinstall:
        raise ProvisionError(
            "SeedKeeper applet is already present on the card; refusing to run on a non-virgin card "
            "(use --force-reinstall to delete the package and wipe its secrets)."
        )
    gp_install_cap(cap_path, keys, present, args.force_reinstall, storage_param)
    # GP connection is closed in gp_install_cap; open a fresh client for setup.
    try:
        status, tries = provision_applet_setup()
    except ProvisionError:
        raise
    print_provisioned_summary(status, tries)
    return 0


def parse_args(argv=None):
    p = argparse.ArgumentParser(
        description="Host-only SeedKeeper v0.2 card provisioning (Ubuntu 26.04; no Java needed for the prebuilt CAP).",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Default CAP search: $SEEDKEEPER_CAP, "
            f"cached artifacts/downloads/seedkeeper/cap/{PINNED_CAP_NAME}, "
            f"javacard-cap/{PINNED_CAP_NAME}. Fetch the pinned CAP with: "
            f"{DOWNLOADER_HINT} --fetch capfile. Pinned SHA-256: {PINNED_CAP_SHA256}."
        ),
    )
    p.add_argument("--cap", metavar="PATH", help="CAP file to install (must match the pinned SHA-256 unless overridden)")
    p.add_argument("--allow-unverified-cap", action="store_true",
                   help="allow a CAP with a different SHA-256 (prints a loud warning)")
    p.add_argument("--build-cap", action="store_true",
                   help="build SeedKeeper-0.2 from cached Seedkeeper-Applet sources (requires JDK+ant+cached ant-javacard/jc304_kit)")
    p.add_argument("--gp-key", metavar="HEX", help="single 16-byte GlobalPlatform key (default dev key 404142...4F)")
    p.add_argument("--gp-keys-env", metavar="VAR",
                   help="read one key or enc:mac:dek 16-byte hex keys from environment variable VAR")
    p.add_argument("--force-reinstall", action="store_true",
                   help="delete an existing SeedKeeper package first (WIPES all secrets) and install fresh")
    p.add_argument("--storage", choices=sorted(STORAGE_PARAMS.keys()), default="8K",
                   help="SeedKeeper applet instance storage parameter (default 8K = 1FFF)")
    p.add_argument("--dry-run", action="store_true",
                   help="verify CAP/arguments and print the plan without touching a card")
    return p.parse_args(argv)


def main(argv=None) -> int:
    args = parse_args(argv)
    try:
        return run_provision(args)
    except ProvisionError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("interrupted", file=sys.stderr)
        return 130
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
