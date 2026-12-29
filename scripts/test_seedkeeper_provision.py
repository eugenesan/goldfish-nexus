#!/usr/bin/env python3
"""Host-only unit tests for scripts/seedkeeper-provision.py (no card/reader).

Uses fake pygp/pysatochip/smartcard modules; run:
    python3 scripts/test_seedkeeper_provision.py
"""
import hashlib
import importlib.util
import io
import os
import subprocess
import sys
import tempfile
import types
import unittest
import zipfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent


def load_provision():
    spec = importlib.util.spec_from_file_location(
        "seedkeeper_provision_under_test", HERE / "seedkeeper-provision.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def load_downloader():
    name = "seedkeeper_downloads_under_test"
    spec = importlib.util.spec_from_file_location(
        name, HERE / "seedkeeper-provision-downloads.py")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


class FakeConn:
    def __init__(self, log, status=None):
        self.log = log
        self.status = status or {}
        self.needs_secure_channel = False

    def connect(self):
        self.log.append("connect")

    def disconnect(self):
        self.log.append("disconnect")

    def transmit(self, apdu):
        self.log.append(("transmit", list(apdu)))
        return [], self.sw1, self.sw2


class FakeReader:
    def __init__(self, log, sw1=0x6A, sw2=0x82):
        self.log = log
        self.sw1 = sw1
        self.sw2 = sw2

    def createConnection(self):
        c = FakeConn(self.log)
        c.sw1, c.sw2 = self.sw1, self.sw2
        return c


def fake_smartcard_modules(reader_list):
    smartcard = types.ModuleType("smartcard")
    system = types.ModuleType("smartcard.System")
    system.readers = lambda: reader_list
    smartcard.System = system
    return {"smartcard": smartcard, "smartcard.System": system}


class FakePyGP(types.ModuleType):
    SECURITY_LEVEL_C_MAC = 1

    def __init__(self):
        super().__init__("pygp")
        self.calls = []
        self.fail_auth = False
        self.fail_install = False
        self.fail_delete = False

    def terminal(self):
        self.calls.append("terminal")

    def card(self):
        self.calls.append("card")

    def auth(self, **kw):
        self.calls.append(("auth", kw))
        if self.fail_auth:
            raise RuntimeError("bad key")

    def get_cap_info(self, cap_path):
        self.calls.append(("get_cap_info", cap_path))
        return types.SimpleNamespace(get_aid=lambda: "536565644B6565706572")

    def delete_package(self, aid):
        self.calls.append(("delete_package", aid))
        if self.fail_delete:
            raise RuntimeError("delete failed")

    def install_capfile(self, cap_path, **kw):
        self.calls.append(("install_capfile", cap_path, kw))
        if self.fail_install:
            raise RuntimeError("install exploded")
        return {"ok": True}

    def close(self):
        self.calls.append("close")


class FakePysatochipConnector:
    def __init__(self, log, status=None, fail_verify=False):
        self.log = log
        self.status = dict(status or {"setup_done": False})
        self.fail_verify = fail_verify
        self.needs_secure_channel = False
        self.setup_args = None
        self.setup_kwargs = None
        self.pin = None

    def card_get_status(self):
        self.log.append("card_get_status")
        return (None, 0x90, 0x00, dict(self.status))

    def card_initiate_secure_channel(self):
        self.log.append("sc_init")

    def card_setup(self, *args, **kwargs):
        self.log.append("card_setup")
        self.setup_args = args
        self.setup_kwargs = kwargs
        self.setup_snapshot = {
            "pin_tries": args[0], "puk_tries": args[1],
            "pin": list(args[2]), "puk0": bytes(args[3]),
            "pin1": bytes(args[6]), "puk1": bytes(args[7]),
        }
        # A real SETUP flips setup_done; tests then verify with PIN.
        self.status = dict(self.status, setup_done=True,
                           PIN0_remaining_tries=5, PUK0_remaining_tries=1)
        return (b"", 0x90, 0x00)

    def set_pin(self, nbr, pin):
        self.log.append(("set_pin", nbr, list(pin)))
        self.pin = list(pin)

    def card_verify_PIN(self):
        self.log.append("card_verify_PIN")
        if self.fail_verify:
            return (b"", 0x63, 0xC4)
        return (b"", 0x90, 0x00)

    def card_disconnect(self):
        self.log.append("card_disconnect")


class ProvisionTests(unittest.TestCase):
    def setUp(self):
        self.mod = load_provision()
        self.mod.time = types.SimpleNamespace(sleep=lambda _s: None)

    def args(self, *extra):
        return self.mod.parse_args(list(extra))

    def test_verify_cap_fails_closed_and_override_is_loud(self):
        with tempfile.NamedTemporaryFile() as fh:
            fh.write(b"not the pinned cap")
            fh.flush()
            with self.assertRaises(self.mod.ProvisionError) as cm:
                self.mod.verify_cap(Path(fh.name), allow_unverified=False)
            self.assertIn("SHA-256 mismatch", str(cm.exception))
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.mod.verify_cap(Path(fh.name), allow_unverified=True)
            self.assertIn("WARNING", buf.getvalue())
            self.assertIn("--allow-unverified-cap", buf.getvalue())

    def test_verify_cap_accepts_pinned_cached_cap(self):
        cap = self.mod._sk_cache_dir("cap", self.mod.PINNED_CAP_NAME)
        if not cap.is_file():
            self.skipTest("pinned CAP cache not present (run downloader --fetch capfile)")
        buf = io.StringIO()
        with redirect_stdout(buf):
            self.assertEqual(self.mod.verify_cap(cap, False), self.mod.PINNED_CAP_SHA256)
        self.assertIn("CAP verified", buf.getvalue())

    def test_resolve_cap_uses_cache_and_explains_fetch(self):
        with tempfile.TemporaryDirectory() as td,                 mock.patch.dict(os.environ, {"GOLDFISH_NEXUS_DOWNLOADS": td}):
            os.environ.pop("SEEDKEEPER_CAP", None)
            with self.assertRaises(self.mod.ProvisionError) as cm:
                self.mod.resolve_cap(self.args())
            msg = str(cm.exception)
            self.assertIn("--fetch capfile", msg)
            self.assertNotIn("../" + "sc", msg)
            cap = Path(td) / "seedkeeper" / "cap" / self.mod.PINNED_CAP_NAME
            cap.parent.mkdir(parents=True)
            cap.write_bytes(b"placeholder")
            self.assertEqual(self.mod.resolve_cap(self.args()), cap)
            self.assertEqual(self.mod._gp_jar_candidates(),
                             [Path(td) / "seedkeeper" / "java" / "gp.jar"])
            self.assertEqual(self.mod._ant_javacard_candidates(),
                             [Path(td) / "seedkeeper" / "java" / "ant-javacard.jar"])
            self.assertEqual(self.mod._jc304_kit_candidates(),
                             [Path(td) / "seedkeeper" / "java" / "jc304_kit"])
            self.assertEqual(self.mod._applet_src_candidates(),
                             [Path(td) / "seedkeeper" / "src" / "Seedkeeper-Applet"])

    def test_provision_scripts_have_no_sc_tree_dependency(self):
        for name in ("seedkeeper-provision.py",
                     "seedkeeper-provision-requirements.sh",
                     "seedkeeper-provision-downloads.py"):
            text = (HERE / name).read_text()
            self.assertNotIn("../" + "sc", text, name)
            self.assertNotIn("Satochip-DIY", text, name)
            self.assertNotIn("SeedKeeper-v0.2-0.1.cap", text, name)
        req = (HERE / "seedkeeper-provision-requirements.sh").read_text()
        self.assertIn("--fetch capfile,pygp", req)
        self.assertIn("--no-index --no-deps", req)

    def test_parse_gp_keys(self):
        self.assertEqual(self.mod.parse_gp_keys(self.args()),
                         (self.mod.DEFAULT_GP_KEY,) * 3)
        with self.assertRaises(self.mod.ProvisionError):
            self.mod.parse_gp_keys(self.args("--gp-key", "00"))
        with self.assertRaises(self.mod.ProvisionError):
            self.mod.parse_gp_keys(self.args("--gp-key", "00" * 16,
                                             "--gp-keys-env", "X"))
        env = "11" * 16 + ":" + "22" * 16 + ":" + "33" * 16
        with mock.patch.dict(os.environ, {"SK_KEYS": env}):
            enc, mac, dek = self.mod.parse_gp_keys(self.args("--gp-keys-env", "SK_KEYS"))
        self.assertEqual((enc, mac, dek), ("11" * 16, "22" * 16, "33" * 16))

    def test_virgin_check_select_status(self):
        log = []
        with mock.patch.dict(sys.modules, fake_smartcard_modules([FakeReader(log, 0x6A, 0x82)])):
            self.assertFalse(self.mod.seedkeeper_applet_present())
            self.assertTrue(any(isinstance(x, tuple) and x[0] == "transmit"
                                for x in log))
        log = []
        with mock.patch.dict(sys.modules, fake_smartcard_modules([FakeReader(log, 0x90, 0x00)])):
            self.assertTrue(self.mod.seedkeeper_applet_present())
        with mock.patch.dict(sys.modules, fake_smartcard_modules([])):
            with self.assertRaises(self.mod.ProvisionError):
                self.mod.seedkeeper_applet_present()
        with mock.patch.dict(sys.modules, fake_smartcard_modules([FakeReader([], 0x69, 0x85)])):
            with self.assertRaises(self.mod.ProvisionError) as cm:
                self.mod.seedkeeper_applet_present()
            self.assertIn("could not verify virgin", str(cm.exception))

    def test_gp_auth_failure_never_installs(self):
        gp = FakePyGP()
        gp.fail_auth = True
        with self.assertRaises(self.mod.ProvisionError):
            self.mod.gp_install_cap(Path("x.cap"), (self.mod.DEFAULT_GP_KEY,) * 3,
                                    present=False, force_reinstall=False,
                                    storage_param="1FFF", pygp=gp)
        self.assertFalse(any(isinstance(c, tuple) and c[0] == "install_capfile"
                             for c in gp.calls))
        self.assertFalse(any(isinstance(c, tuple) and c[0] == "delete_package"
                             for c in gp.calls))

    def test_gp_success_sequence_and_rollback(self):
        gp = FakePyGP()
        self.mod.gp_install_cap(Path("x.cap"), (self.mod.DEFAULT_GP_KEY,) * 3,
                                present=False, force_reinstall=False,
                                storage_param="1FFF", pygp=gp)
        self.assertEqual(gp.calls[0:2], ["terminal", "card"])
        install = [c for c in gp.calls if isinstance(c, tuple) and c[0] == "install_capfile"]
        self.assertEqual(len(install), 1)
        self.assertEqual(install[0][2], {"application_specific_parameters": "1FFF"})
        self.assertEqual(gp.calls[-1], "close")

        gp = FakePyGP()
        gp.fail_install = True
        with self.assertRaises(self.mod.ProvisionError) as cm:
            self.mod.gp_install_cap(Path("x.cap"), (self.mod.DEFAULT_GP_KEY,) * 3,
                                    present=False, force_reinstall=False,
                                    storage_param="1FFF", pygp=gp)
        self.assertIn("rollback succeeded", str(cm.exception))
        self.assertTrue(any(isinstance(c, tuple) and c[0] == "delete_package"
                            for c in gp.calls))

        gp = FakePyGP()
        gp.fail_install = True
        gp.fail_delete = True
        with self.assertRaises(self.mod.ProvisionError) as cm:
            self.mod.gp_install_cap(Path("x.cap"), (self.mod.DEFAULT_GP_KEY,) * 3,
                                    present=False, force_reinstall=False,
                                    storage_param="1FFF", pygp=gp)
        self.assertIn("rollback failed", str(cm.exception))

    def test_setup_uses_default_pin_and_discarded_random_material(self):
        log = []
        conn = FakePysatochipConnector(log)
        status, tries = self.mod.provision_applet_setup(connector=conn)
        buf = io.StringIO()
        with redirect_stdout(buf):
            self.mod.print_provisioned_summary(status, tries)
        self.assertTrue(status["setup_done"])
        self.assertEqual(tries.get("pin"), 5)
        self.assertEqual(tries.get("puk"), 1)
        snap = conn.setup_snapshot
        self.assertEqual((snap["pin_tries"], snap["puk_tries"]), (5, 1))
        self.assertEqual(snap["pin"], list(b"123456"))
        self.assertEqual(conn.setup_args[4:6], (1, 1))
        # PUK0, PIN1, PUK1 are independent 16-byte values.
        vals = [snap["puk0"], snap["pin1"], snap["puk1"]]
        self.assertEqual([len(v) for v in vals], [16, 16, 16])
        self.assertEqual(len(set(vals)), 3)
        # The local random lists were scrubbed after the call.
        self.assertEqual(list(conn.setup_args[3]), [0] * 16)
        out = buf.getvalue()
        self.assertIn("default PIN is public knowledge", out)
        self.assertIn("Change PIN", out)
        # The random PUK material is never printed in the summary.
        self.assertNotIn(str(list(snap["puk0"])), out)
        self.assertIn("card_disconnect", log)

    def test_setup_refuses_already_setup_card(self):
        log = []
        conn = FakePysatochipConnector(log, status={"setup_done": True})
        with self.assertRaises(self.mod.ProvisionError):
            self.mod.provision_applet_setup(connector=conn)
        self.assertNotIn("card_setup", log)

    def test_run_provision_refuses_non_virgin_and_force_order(self):
        gp = FakePyGP()
        fake_pc = {"pygp": gp}
        log = []
        conn = FakePysatochipConnector(log)
        pc_mod = types.ModuleType("pysatochip")
        cc_mod = types.ModuleType("pysatochip.CardConnector")
        cc_mod.CardConnector = lambda **kw: conn
        pc_mod.CardConnector = cc_mod
        fake_pc["pysatochip"] = pc_mod
        fake_pc["pysatochip.CardConnector"] = cc_mod
        # run_provision preflights all pygp-flow dependencies; provide fakes
        # so the test also works on a host without the real packages.
        fake_pc["smartcard"] = types.ModuleType("smartcard")
        crypto_mod = types.ModuleType("Cryptodome")
        crypto_mod.__version__ = "3.23.0"
        fake_pc["Cryptodome"] = crypto_mod
        with tempfile.NamedTemporaryFile() as fh:
            fh.write(b"unverified")
            fh.flush()
            base = ["--cap", fh.name, "--allow-unverified-cap", "--storage", "16K"]
            with mock.patch.dict(sys.modules, fake_pc), \
                    mock.patch.object(self.mod, "seedkeeper_applet_present", return_value=True):
                with redirect_stdout(io.StringIO()):
                    with self.assertRaises(self.mod.ProvisionError):
                        self.mod.run_provision(self.args(*base))
                self.assertFalse(any(isinstance(c, tuple) and c[0] == "install_capfile"
                                     for c in gp.calls))
                gp.calls.clear()
                out = io.StringIO()
                with redirect_stdout(out):
                    self.mod.run_provision(self.args(*base, "--force-reinstall"))
                flow_out = out.getvalue()
        self.assertIn("Chosen flow:", flow_out)
        self.assertIn("GP: pygp", flow_out)
        self.assertIn("Applet setup: pysatochip", flow_out)
        names = [c[0] if isinstance(c, tuple) else c for c in gp.calls]
        self.assertLess(names.index("delete_package"), names.index("install_capfile"))
        install = [c for c in gp.calls if isinstance(c, tuple) and c[0] == "install_capfile"][0]
        self.assertEqual(install[2], {"application_specific_parameters": "3FFF"})
        self.assertEqual(len(conn.setup_args), 13)
        self.assertEqual(conn.setup_args[2], list(b"123456"))

    def test_unverified_cap_refused_before_any_card_access(self):
        with tempfile.NamedTemporaryFile() as fh:
            fh.write(b"bad cap")
            fh.flush()
            with mock.patch.object(self.mod, "seedkeeper_applet_present") as present:
                with redirect_stdout(io.StringIO()):
                    with self.assertRaises(self.mod.ProvisionError):
                        self.mod.run_provision(self.args("--cap", fh.name))
                present.assert_not_called()


class DownloaderTests(unittest.TestCase):
    def setUp(self):
        self.dl = load_downloader()
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.root = Path(td.name)
        self.cache = self.root / "cache"
        self.src = self.root / "src"
        self.src.mkdir()

    def _artifact(self, name, data, *, sha=None, **kw):
        src = self.src / (name + ".bin")
        src.write_bytes(data)
        art = self.dl.Artifact(
            name, "test", src.as_uri(), sha or sha256_bytes(data),
            f"files/{name}.bin", **kw)
        return art, src

    def test_fetch_verifies_then_uses_verified_cache(self):
        art, src = self._artifact("payload", b"verified payload")
        out = io.StringIO()
        with redirect_stdout(out):
            path = self.dl.fetch_artifact(art, self.cache)
        self.assertEqual(path.read_bytes(), b"verified payload")
        self.assertIn("Fetching", out.getvalue())
        self.assertIn("Verified", out.getvalue())
        src.unlink()
        out = io.StringIO()
        with mock.patch.object(self.dl.urllib.request, "urlopen",
                               side_effect=AssertionError("network used")):
            with redirect_stdout(out):
                again = self.dl.fetch_artifact(art, self.cache)
        self.assertEqual(again, path)
        self.assertIn("Cached", out.getvalue())
        self.dl.verify_cached(path, art.sha256)

    def test_fetch_checksum_mismatch_fails_closed_and_removes_bad_file(self):
        art, _src = self._artifact("bad", b"tampered", sha="0" * 64)
        with redirect_stdout(io.StringIO()):
            with self.assertRaises(self.dl.DownloadError) as cm:
                self.dl.fetch_artifact(art, self.cache)
        self.assertIn("hash mismatch", str(cm.exception))
        dest = self.cache / art.dest
        self.assertFalse(dest.exists())
        self.assertEqual(list(dest.parent.glob("*.part")), [])

    def test_corrupt_cache_fails_closed_without_refetching(self):
        art, _src = self._artifact("cached", b"original")
        dest = self.cache / art.dest
        dest.parent.mkdir(parents=True)
        dest.write_bytes(b"corrupted")
        with mock.patch.object(self.dl.urllib.request, "urlopen",
                               side_effect=AssertionError("network used")):
            with self.assertRaises(self.dl.DownloadError) as cm:
                self.dl.fetch_artifact(art, self.cache)
        self.assertIn("hash mismatch", str(cm.exception))
        self.assertEqual(dest.read_bytes(), b"corrupted")

    def test_extract_artifact_and_archive_path_safety(self):
        zpath = self.src / "kit.zip"
        prefix = "repo-abc/kit/"
        with zipfile.ZipFile(zpath, "w") as zf:
            zf.writestr(prefix + "lib/tools.jar", b"tools")
            zf.writestr(prefix + "COPYRIGHT.html", b"copyright")
            zf.writestr("repo-abc/other/ignored.txt", b"ignored")
        art = self.dl.Artifact(
            "kit", "test", zpath.as_uri(), sha256_bytes(zpath.read_bytes()),
            "files/kit.zip", extract_to="kit", extract_prefix=prefix,
            marker="lib/tools.jar")
        with redirect_stdout(io.StringIO()):
            path = self.dl.fetch_artifact(art, self.cache)
        self.assertEqual(path, self.cache / "files/kit.zip")
        self.assertEqual((self.cache / "kit/lib/tools.jar").read_bytes(), b"tools")
        self.assertTrue((self.cache / "kit/COPYRIGHT.html").is_file())
        self.assertFalse((self.cache / "kit/../other").exists())
        with self.assertRaises(self.dl.DownloadError):
            self.dl._safe_member_path(self.root, "../escape")
        with self.assertRaises(self.dl.DownloadError):
            self.dl._safe_member_path(self.root, "/absolute")

    def test_selected_artifacts_groups_are_unique_and_validated(self):
        caps = self.dl.selected_artifacts("capfile,pygp")
        self.assertEqual(len(caps), 1 + len(self.dl.GROUPS["pygp"]))
        self.assertEqual(len({a.name for a in caps}), len(caps))
        all_arts = self.dl.selected_artifacts("all")
        self.assertEqual(len(all_arts), sum(len(v) for v in self.dl.GROUPS.values()))
        with self.assertRaises(self.dl.DownloadError):
            self.dl.selected_artifacts("pygp,nope")
        with self.assertRaises(self.dl.DownloadError):
            self.dl.selected_artifacts(",")
        for art in all_arts:
            self.assertRegex(art.sha256, r"^[0-9a-f]{64}$")
            self.assertTrue(art.url.startswith("https://"))

    def test_cli_fetch_check_paths_with_local_source(self):
        art, _src = self._artifact("cli", b"cli payload")
        old = self.dl.GROUPS.get("test")
        self.dl.GROUPS["test"] = (art,)
        self.addCleanup(lambda: self.dl.GROUPS.pop("test", None) if old is None
                        else self.dl.GROUPS.__setitem__("test", old))
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(self.dl.main(["--cache-dir", str(self.cache),
                                           "--fetch", "test"]), 0)
        self.assertIn("Verified", out.getvalue())
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(self.dl.main(["--cache-dir", str(self.cache),
                                           "--paths", "test"]), 0)
        self.assertEqual(out.getvalue().strip(), str(self.cache / art.dest))
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(self.dl.main(["--cache-dir", str(self.cache),
                                           "--check", "test"]), 0)
        self.assertIn("[OK]", out.getvalue())
        (self.cache / art.dest).write_bytes(b"corrupt")
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(self.dl.main(["--cache-dir", str(self.cache),
                                           "--check", "test"]), 1)
        self.assertIn("[MISS]", out.getvalue())
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            self.assertEqual(self.dl.main(["--cache-dir", str(self.cache),
                                           "--paths", "test"]), 1)

    def test_fetch_verify_install_offline_pip(self):
        if subprocess.run([sys.executable, "-m", "pip", "--version"],
                          capture_output=True).returncode != 0:
            self.skipTest("pip not available")
        # Minimal pure-Python wheel to prove the verified local file can be
        # installed with pip --no-index without any package-index access.
        files = {
            "demo_pkg/__init__.py": b"VALUE = 'installed'\n",
            "demo_pkg-0.1.dist-info/METADATA":
                b"Metadata-Version: 2.1\nName: demo-pkg\nVersion: 0.1\n",
            "demo_pkg-0.1.dist-info/WHEEL":
                b"Wheel-Version: 1.0\nGenerator: test\n"
                b"Root-Is-Purelib: true\nTag: py3-none-any\n",
            "demo_pkg-0.1.dist-info/RECORD": b"",
        }
        wheel = self.src / "demo_pkg-0.1-py3-none-any.whl"
        with zipfile.ZipFile(wheel, "w", zipfile.ZIP_DEFLATED) as zf:
            for name, data in files.items():
                zf.writestr(name, data)
        art = self.dl.Artifact(
            "demo wheel", "test", wheel.as_uri(),
            sha256_bytes(wheel.read_bytes()), f"python/{wheel.name}")
        with redirect_stdout(io.StringIO()):
            local = self.dl.fetch_artifact(art, self.cache)
        target = self.root / "site"
        env = dict(os.environ, PIP_NO_INDEX="1", PIP_DISABLE_PIP_VERSION_CHECK="1")
        proc = subprocess.run(
            [sys.executable, "-m", "pip", "install", "--no-index", "--no-deps",
             "--no-build-isolation", "--target", str(target), str(local)],
            capture_output=True, text=True, env=env)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        env["PYTHONPATH"] = str(target)
        check = subprocess.run(
            [sys.executable, "-c", "import demo_pkg; print(demo_pkg.VALUE)"],
            capture_output=True, text=True, env=env)
        self.assertEqual(check.returncode, 0, check.stderr)
        self.assertEqual(check.stdout.strip(), "installed")


if __name__ == "__main__":
    unittest.main(verbosity=2)
