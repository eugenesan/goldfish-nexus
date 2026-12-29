#!/usr/bin/env python3
"""Host-only pinned artifact cache for SeedKeeper provisioning.

Fetches exact URL + SHA-256 pinned archives into the checkout's persistent
artifacts/downloads/seedkeeper/ cache and verifies every cached file before
use.  Nothing is installed from a network URL directly: pip installs only
from local verified files produced here.

Groups:
  capfile  pinned SeedKeeper v0.2 CAP (SeedSigner fork)
  pygp     pinned Python stack (wheels/sdists + pygp/pysatochip archives)
  gp       GlobalPlatformPro gp.jar (optional manual GP tree)
  cap      ant-javacard.jar + Oracle jc304_kit + Seedkeeper-Applet source
           (optional --build-cap tree)
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import sys
import tempfile
import urllib.request
import zipfile
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CACHE_ROOT = ROOT / "artifacts" / "downloads"


class DownloadError(RuntimeError):
    pass


@dataclass(frozen=True)
class Artifact:
    name: str
    group: str
    url: str
    sha256: str
    dest: str
    extract_to: str | None = None
    extract_prefix: str | None = None
    marker: str | None = None


# Pinned URLs and hashes.  Python wheels target Ubuntu 26.04 x86_64/Python 3.14
# (abi3/cp314 wheels plus pure-Python wheels/sdists).  Do not "update" a URL
# without updating its SHA-256 and re-testing the offline install.
PY_GROUP = (
    Artifact(
        "pygp archive", "pygp",
        "https://github.com/3rdIteration/pygp/archive/e316f6b427b7d1020cf24d082f28bd7be7d3874c.zip",
        "d16fd216e92fa29b6b04dc21f348ef1323e0ab962a7e55534dcb81686a968955",
        "python/pygp-e316f6b427b7d1020cf24d082f28bd7be7d3874c.zip"),
    Artifact(
        "pysatochip archive", "pygp",
        "https://github.com/3rdIteration/pysatochip/archive/d77e311e0cd39193c9b2c03a1ab5f69421b8f4d5.zip",
        "5f5e1e184a05c584990ce8b0b8b262bb2cb3145b97d2ffa00b8d4404c6a3a785",
        "python/pysatochip-d77e311e0cd39193c9b2c03a1ab5f69421b8f4d5.zip"),
    Artifact(
        "pycryptodomex", "pygp",
        "https://files.pythonhosted.org/packages/c8/a9/8862616a85cf450d2822dbd4fff1fcaba90877907a6ff5bc2672cafe42f8/pycryptodomex-3.23.0-cp37-abi3-manylinux_2_17_x86_64.manylinux2014_x86_64.whl",
        "f489c4765093fb60e2edafdf223397bc716491b2b69fe74367b70d6999257a5c",
        "python/pycryptodomex-3.23.0-cp37-abi3-manylinux_2_17_x86_64.manylinux2014_x86_64.whl"),
    Artifact(
        "cryptography", "pygp",
        "https://files.pythonhosted.org/packages/58/f5/f32332f6ed7c4938c234a69c8a67bb6392fc9923374a7ebc05a405f96d4b/cryptography-51.0.1-cp311-abi3-manylinux2014_x86_64.manylinux_2_17_x86_64.whl",
        "aed7bd2c5880af4e8dca50e56433c2f796a024fd6320f6eec904e228fccecae9",
        "python/cryptography-51.0.1-cp311-abi3-manylinux2014_x86_64.manylinux_2_17_x86_64.whl"),
    Artifact(
        "pyopenssl", "pygp",
        "https://files.pythonhosted.org/packages/7b/8e/39d2bdd0bf6fb2c454cecacfeeb593f38e3f082d6516d41de72f10b05f37/pyopenssl-26.5.1-py3-none-any.whl",
        "4bac4bdf7c4a8004318afbf6291b0a67da0ac5c83c70a277215cd7a846f5df1c",
        "python/pyopenssl-26.5.1-py3-none-any.whl"),
    Artifact(
        "ecdsa", "pygp",
        "https://files.pythonhosted.org/packages/51/79/119091c98e2bf49e24ed9f3ae69f816d715d2904aefa6a2baa039a2ba0b0/ecdsa-0.19.2-py2.py3-none-any.whl",
        "840f5dc5e375c68f36c1a7a5b9caad28f95daa65185c9253c0c08dd952bb7399",
        "python/ecdsa-0.19.2-py2.py3-none-any.whl"),
    Artifact(
        "pyaes", "pygp",
        "https://files.pythonhosted.org/packages/44/66/2c17bae31c906613795711fc78045c285048168919ace2220daa372c7d72/pyaes-1.6.1.tar.gz",
        "02c1b1405c38d3c370b085fb952dd8bea3fadcee6411ad99f312cc129c536d8f",
        "python/pyaes-1.6.1.tar.gz"),
    Artifact(
        "cffi", "pygp",
        "https://files.pythonhosted.org/packages/e9/02/4e7d553a7ac4b4238b38b3c1b80d486e9d4436f8d2acbf87a0997fe3f402/cffi-2.1.1-cp314-cp314-manylinux2014_x86_64.manylinux_2_17_x86_64.whl",
        "b0431303acaea1089ad4b3e9ce4e6518193def1118d4073ca848635ee4ea2e96",
        "python/cffi-2.1.1-cp314-cp314-manylinux2014_x86_64.manylinux_2_17_x86_64.whl"),
    Artifact(
        "pycparser", "pygp",
        "https://files.pythonhosted.org/packages/b6/ae/315bbeee126a769cbde43cf4908acb4b40408d8bf8bbf334dd7368d8dadf/pycparser-3.12-py3-none-any.whl",
        "a076f3f489b39b43ed13563a1dafe42447445bec2e294154ec5c57fcdda4c85e",
        "python/pycparser-3.12-py3-none-any.whl"),
    Artifact(
        "six", "pygp",
        "https://files.pythonhosted.org/packages/b7/ce/149a00dd41f10bc29e5921b496af8b574d8413afcd5e30dfa0ed46c2cc5e/six-1.17.0-py2.py3-none-any.whl",
        "4721f391ed90541fddacab5acf947aa0d3dc7d27b2e1e8eda2be8970586c3274",
        "python/six-1.17.0-py2.py3-none-any.whl"),
    Artifact(
        "certifi", "pygp",
        "https://files.pythonhosted.org/packages/e6/ad/3cc14f097111b4de0040c83a525973216457bbeeb63739ef1ed275c1c021/certifi-2026.1.4-py3-none-any.whl",
        "9943707519e4add1115f44c2bc244f782c0249876bf51b6599fee1ffbedd685c",
        "python/certifi-2026.1.4-py3-none-any.whl"),
)

GROUPS = {
    "capfile": (
        Artifact(
            "SeedKeeper CAP", "capfile",
            "https://raw.githubusercontent.com/3rdIteration/seedsigner/3e87710066b7aa65ef4e46965605ede9e7202c00/javacard-cap/SeedKeeper-0.2-official.cap",
            "28dbae3c7c130a6f7d0e6d05f41386ffd93976fd290eaa5d8db708b9903dabcd",
            "cap/SeedKeeper-0.2-official.cap"),
    ),
    "pygp": PY_GROUP,
    "gp": (
        Artifact(
            "GlobalPlatformPro gp.jar", "gp",
            "https://github.com/martinpaljak/GlobalPlatformPro/releases/download/v25.10.20/gp.jar",
            "c88e0c5093032ec4571571f5397b6174e56bf632667950fa5bb716338534b122",
            "java/gp.jar"),
    ),
    "cap": (
        Artifact(
            "ant-javacard.jar", "cap",
            "https://github.com/martinpaljak/ant-javacard/releases/download/v23.08.29/ant-javacard.jar",
            "b4db82d9d9cbf2593f9eb4eb044953de1f0682dba5ce93e825a1aa26f294e0f2",
            "java/ant-javacard.jar"),
        Artifact(
            "Oracle jc304_kit archive", "cap",
            "https://github.com/martinpaljak/oracle_javacard_sdks/archive/b8a59c0e76454a0c8542dc49cd8b442fa6fd100c.zip",
            "12564bd65868b0edbaf6fba04a0e138a56d71a6870a36e51a82c27fab2f6765f",
            "java/jc304repo.zip",
            extract_to="java/jc304_kit",
            extract_prefix="oracle_javacard_sdks-b8a59c0e76454a0c8542dc49cd8b442fa6fd100c/jc304_kit/",
            marker="lib/tools.jar"),
        Artifact(
            "Seedkeeper-Applet source", "cap",
            "https://github.com/Toporin/Seedkeeper-Applet/archive/2e59f0653c5dd39f6793ee5c41ee7344ffdeb48f.zip",
            "f47c56a0ca9c1c91181fd698cbca95af2eecdb21bb84fb95e92284d83c04186e",
            "src/seedkeeper-applet.zip",
            extract_to="src/Seedkeeper-Applet",
            extract_prefix="Seedkeeper-Applet-2e59f0653c5dd39f6793ee5c41ee7344ffdeb48f/",
            marker="src/main/java/org/seedkeeper/applet/SeedKeeper.java"),
    ),
}


def cache_root(override: str | None = None) -> Path:
    if override:
        return Path(override).expanduser()
    env = os.environ.get("GOLDFISH_NEXUS_DOWNLOADS")
    return (Path(env).expanduser() if env else DEFAULT_CACHE_ROOT) / "seedkeeper"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_cached(path: Path, expected: str) -> None:
    if not path.is_file():
        raise DownloadError(f"missing pinned artifact: {path}")
    actual = sha256_file(path)
    if actual != expected:
        raise DownloadError(
            f"cached artifact hash mismatch: {path}\n  expected {expected}\n  actual   {actual}\n"
            "  refusing to use it; remove the file to fetch a fresh verified copy"
        )


def _download(url: str, dest: Path, expected_sha256: str) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=dest.name + ".", suffix=".part", dir=str(dest.parent))
    tmp = Path(tmp_name)
    try:
        req = urllib.request.Request(url, headers={"User-Agent": "goldfish-nexus-seedkeeper-provision"})
        with os.fdopen(fd, "wb") as out, urllib.request.urlopen(req, timeout=120) as resp:
            while True:
                chunk = resp.read(65536)
                if not chunk:
                    break
                out.write(chunk)
        actual = sha256_file(tmp)
        if actual != expected_sha256:
            raise DownloadError(
                f"downloaded artifact hash mismatch for {dest.name}\n"
                f"  expected {expected_sha256}\n  actual   {actual}\n"
                "  refusing to cache or use it"
            )
        os.replace(tmp, dest)
    finally:
        try:
            tmp.unlink()
        except FileNotFoundError:
            pass


def _safe_member_path(base: Path, rel: str) -> Path:
    rel_path = Path(rel)
    if rel_path.is_absolute() or ".." in rel_path.parts:
        raise DownloadError(f"refusing unsafe archive path: {rel}")
    return base / rel_path


def extract_artifact(art: Artifact, cache: Path) -> None:
    if not art.extract_to or not art.extract_prefix or not art.marker:
        return
    target = cache / art.extract_to
    if (target / art.marker).exists():
        return
    archive = cache / art.dest
    tmp_parent = target.parent
    tmp_parent.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix=target.name + ".", dir=str(tmp_parent)))
    try:
        with zipfile.ZipFile(archive) as zf:
            for info in zf.infolist():
                if not info.filename.startswith(art.extract_prefix):
                    continue
                rel = info.filename[len(art.extract_prefix):]
                if not rel or info.is_dir():
                    continue
                out = _safe_member_path(tmp, rel)
                out.parent.mkdir(parents=True, exist_ok=True)
                with zf.open(info) as src, out.open("wb") as dst:
                    shutil.copyfileobj(src, dst)
        if not (tmp / art.marker).exists():
            raise DownloadError(f"archive {archive} did not contain expected {art.extract_prefix}{art.marker}")
        if target.exists():
            shutil.rmtree(target)
        os.replace(tmp, target)
    finally:
        if tmp.exists():
            shutil.rmtree(tmp, ignore_errors=True)


def fetch_artifact(art: Artifact, cache: Path) -> Path:
    path = cache / art.dest
    if path.exists():
        verify_cached(path, art.sha256)
        print(f"Cached {art.name}: {path} (sha256 verified)")
    else:
        print(f"Fetching {art.name} from {art.url}")
        try:
            _download(art.url, path, art.sha256)
        except DownloadError:
            raise
        except Exception as exc:
            raise DownloadError(f"failed to fetch {art.name}: {exc}") from exc
        print(f"Verified {art.name}: {path} (sha256 {art.sha256})")
    extract_artifact(art, cache)
    return path


def selected_artifacts(groups_arg: str) -> list[Artifact]:
    out: list[Artifact] = []
    names = [g.strip() for g in groups_arg.split(",") if g.strip()]
    if not names:
        raise DownloadError("no artifact group selected")
    for name in names:
        if name == "all":
            for g in ("capfile", "pygp", "gp", "cap"):
                out.extend(GROUPS[g])
        elif name in GROUPS:
            out.extend(GROUPS[name])
        else:
            raise DownloadError(f"unknown artifact group '{name}' (use capfile, pygp, gp, cap or all)")
    seen = set()
    uniq = []
    for a in out:
        if a.name not in seen:
            seen.add(a.name)
            uniq.append(a)
    return uniq


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--cache-dir", help="cache directory (default: $GOLDFISH_NEXUS_DOWNLOADS/seedkeeper or artifacts/downloads/seedkeeper)")
    p.add_argument("--fetch", metavar="GROUPS", help="fetch and verify groups (capfile, pygp, gp, cap, all)")
    p.add_argument("--paths", metavar="GROUPS", help="print verified local file paths for groups (no fetch)")
    p.add_argument("--check", metavar="GROUPS", help="check cached artifacts/hashes/extractions for groups")
    p.add_argument("--list", action="store_true", help="list groups and pinned artifacts")
    args = p.parse_args(argv)
    cache = cache_root(args.cache_dir)
    try:
        if args.list:
            for g, arts in GROUPS.items():
                print(f"{g}:")
                for a in arts:
                    print(f"  {a.name}: {a.dest} sha256={a.sha256} url={a.url}")
            return 0
        if args.fetch:
            for art in selected_artifacts(args.fetch):
                fetch_artifact(art, cache)
            return 0
        if args.paths:
            for art in selected_artifacts(args.paths):
                path = cache / art.dest
                verify_cached(path, art.sha256)
                if art.extract_to:
                    marker = cache / art.extract_to / (art.marker or "")
                    if not marker.exists():
                        raise DownloadError(f"missing extracted artifact: {marker}")
                    print(cache / art.extract_to)
                else:
                    print(path)
            return 0
        if args.check:
            missing = 0
            for art in selected_artifacts(args.check):
                path = cache / art.dest
                status = "OK"
                detail = str(path)
                try:
                    verify_cached(path, art.sha256)
                    if art.extract_to:
                        marker = cache / art.extract_to / (art.marker or "")
                        if not marker.exists():
                            raise DownloadError(f"missing extracted marker {marker}")
                except DownloadError as exc:
                    status = "MISS"
                    detail = str(exc).splitlines()[0]
                    missing = 1
                print(f"[{status}] {art.name}: {detail}")
            return missing
        p.print_help()
        return 2
    except DownloadError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
