"""Exercise the release controller with synthetic images and disposable test identities."""
from contextlib import redirect_stderr, redirect_stdout
from functools import reduce
import hashlib
import io
import json
import operator
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

import test_release_build
import cloud_sign as cloud
from cloud_sign import build, fw, release

SOURCE = "a" * 40
CHECK_IMAGE = build.check_image


class CloudSigner(unittest.TestCase):
    def setUp(self):
        # Keep the real P-256, image parser, archive, factory and flash checks.
        # The existing fixture runs the private replay in-process with its test PEM.
        fixture = test_release_build.ArchiveTests()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        self.out = fixture.out
        self.pem = fixture.key.read_text()
        self.unsigned = self.out.parent / "unsigned.tgz"
        self.signed = self.out.parent / "signed.package"
        self.restore = self.out.parent / "restored"

        # Restore the actual image validator bypassed by the smaller archive fixture.
        # The fake image has one 512-byte segment and a real ESP checksum and digest.
        build.check_image.side_effect = CHECK_IMAGE
        for name in cloud.INPUTS:
            path = self.out / name
            if not path.exists():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"fixture")
        target = self.out / "build"
        path = target / "lvgl_demo_v9.bin"
        image = bytearray(path.read_bytes())
        image[144:176] = b"v5.5.5".ljust(32, b"\0")
        image[176:208] = hashlib.sha256((target / "lvgl_demo_v9.elf").read_bytes()).digest()
        route = b"/mistaboom/mtg-tracker/releases/latest"
        image[208:208 + len(route)] = route
        image[-33] = reduce(operator.xor, image[32:544], 0xef)
        image[-32:] = hashlib.sha256(image[:-32]).digest()
        path.write_bytes(image)
        config = target / "config/sdkconfig.json"
        config.write_text(json.dumps(dict(json.loads(config.read_text()), ESP_COREDUMP_ENABLE_TO_NONE=True,
                                          MBEDTLS_HAVE_TIME_DATE=True, MBEDTLS_CERTIFICATE_BUNDLE=True,
                                          MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL=True)))
        (target / "project_description.json").write_text(json.dumps(dict(
            project_name="lvgl_demo_v9", project_version="17", target="esp32s3", git_revision="v5.5.5")))
        (self.out / "evidence/ctest.log").write_text("100% tests passed, 0 tests failed out of 43\n")
        (self.out / "evidence/symbols.txt").write_text("\n".join(sorted(build.SYMBOLS)))
        self.snapshot()
        git = patch.object(release, "git", side_effect=self.git)
        git.start()
        self.addCleanup(git.stop)

    def git(self, *args):
        self.assertNotIn("FLEET_SIGNER_PEM", os.environ)
        self.assertNotIn("VAULT_KEY", os.environ)
        if args == ("cat-file", "-t", SOURCE):
            return b"commit\n"
        if args == ("archive", "--format=tar", SOURCE):
            return b"fixture"
        self.assertEqual(args[:2], ("cat-file", "blob"))
        sha, name = args[2].split(":")
        self.assertEqual(sha, SOURCE)
        return (fw.PUBLIC if name == "main/fw_public.pem" else fw.ROOT / name).read_bytes()

    def snapshot(self):
        (self.out / build.INPUTS).write_bytes(build.sums(self.out, inputs=True))
        self.unsigned.write_bytes(release.pack(self.out))

    def cli(self, action, *paths):
        argv = ["cloud_sign.py", action, "17", SOURCE, *map(str, paths)]
        env = dict(FLEET_SIGNER_PEM=self.pem, VAULT_KEY="test-only")
        with patch.dict(os.environ, env), patch.object(sys, "argv", argv):
            saved = os.umask(0o077)
            try:
                cloud.main()
            finally:
                os.umask(saved)

    def test_probe_is_separate_from_firmware(self):
        output = io.StringIO()
        with redirect_stdout(output):
            cloud.probe(self.pem)
        self.assertIn(build.fingerprint(), output.getvalue())
        self.assertNotIn("PRIVATE", output.getvalue())
        self.assertFalse(self.signed.exists())
        other = ec.generate_private_key(ec.SECP256R1()).private_bytes(
            serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
        for bad in (None, "invalid", other.decode()):
            with self.assertRaises(ValueError):
                cloud.probe(bad)

    def test_round_trip_and_binding(self):
        # The dispatch checkout may be newer than the archived source.
        with patch.object(build, "revision", side_effect=AssertionError("used current HEAD")):
            self.cli("validate", self.unsigned)
            self.assertFalse(self.signed.exists())
            self.cli("seal", self.unsigned, self.signed)
            original = self.signed.read_bytes()
            self.cli("seal", self.unsigned, self.signed)
            self.assertEqual(original, self.signed.read_bytes())
        split = 1 + original[0]
        signature, archive = original[1:split], original[split:]
        self.assertTrue(archive.startswith(b"\x1f\x8b"))
        # Spell out the original detached v12 record independently of the helper.
        record = f"MTG private release archive v1\n17\n{SOURCE}\n{hashlib.sha256(archive).hexdigest()}\n"
        fw.public_key().verify(signature, record.encode(), ec.ECDSA(hashes.SHA256()))
        for _ in range(2):
            self.cli("verify", self.signed, self.restore)
        self.assertEqual((self.restore / "assets/tracker.bin").read_bytes(),
                         (self.restore / "site/releases/17/tracker.bin").read_bytes())
        for version, source in ((18, SOURCE), (17, "b" * 40)):
            with self.assertRaises(InvalidSignature):
                cloud.verify(version, source, self.signed, self.restore)
        (self.restore / "source.tar").write_bytes(b"conflict")
        with self.assertRaisesRegex(ValueError, "conflicting archive"):
            cloud.verify(17, SOURCE, self.signed, self.restore)
        for changed in (b"", b"\0", b"\xff" + original, original[:split], original[:-1],
                        original[:1] + b"x" + original[2:], original + b"extra"):
            self.signed.write_bytes(changed)
            with patch.object(cloud, "unpack") as unpack, self.assertRaises((ValueError, InvalidSignature)):
                cloud.verify(17, SOURCE, self.signed, self.restore)
            unpack.assert_not_called()

    def test_cli_failure_keeps_archive_data_out_of_logs(self):
        def reject(*args):
            print("untrusted archive output")
            print("untrusted diagnostics", file=sys.stderr)
            raise ValueError("untrusted exception")

        log = io.StringIO()
        with patch.object(cloud, "check_source", side_effect=reject), redirect_stdout(log), redirect_stderr(log):
            with self.assertRaises(SystemExit) as failure:
                self.cli("validate", self.unsigned)
        self.assertNotIn("untrusted", log.getvalue() + str(failure.exception))

    def test_reject_forged_inputs_even_with_recomputed_checksums(self):
        for name in ("source.tar", "fw_public.pem", "dependencies.lock", "build/lvgl_demo_v9.elf",
                     "evidence/ctest.log", "evidence/symbols.txt", "build/lvgl_demo_v9.bin",
                     "build/sitecustomize.py", "assets/tracker.manifest"):
            with self.subTest(name=name):
                path = self.out / name
                prior = path.read_bytes() if path.exists() else None
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"changed")
                self.snapshot()
                with self.assertRaises(ValueError):
                    cloud.validate(17, SOURCE, self.unsigned)
                with self.assertRaises(ValueError):
                    cloud.seal(17, SOURCE, self.unsigned, self.signed, self.pem)
                self.assertFalse(self.signed.exists())
                if prior is None:
                    path.unlink()
                else:
                    path.write_bytes(prior)


class SourceSnapshot(unittest.TestCase):
    def test_reviewed_snapshot_with_tags_vault_and_newer_controller(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            checkout = root / "checkout"
            checkout.mkdir()
            # Isolate the fixture from the caller's index, hooks and signing settings.
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1", GIT_ALLOW_PROTOCOL="file")

            def git(*args):
                return subprocess.check_output(["git", "-c", "user.name=Fixture", "-c",
                                                "user.email=fixture@example.org", *args], cwd=checkout, env=env)

            git("init", "-q", "-b", "main")
            for name in ("main/fw_public.pem", "dependencies.lock"):
                (checkout / name).parent.mkdir(exist_ok=True)
                shutil.copyfile(fw.ROOT / name, checkout / name)
            shutil.copytree(fw.ROOT / "installer", checkout / "installer")
            git("add", ".")
            git("commit", "-qm", "reviewed")
            source = git("rev-parse", "HEAD").decode().strip()
            snapshot = root / "source.tar"
            snapshot.write_bytes(git("archive", "--format=tar", source))
            git("tag", "v12", source)
            git("branch", "firmware-vault", source)
            (checkout / "installer/index.html").write_text("changed")
            git("commit", "-qam", "different installer")
            head = git("rev-parse", "HEAD").decode().strip()
            with patch.object(release, "ROOT", checkout), patch.dict(os.environ, env, clear=True):
                cloud.check_source(source, root)
                with self.assertRaises(ValueError):
                    cloud.check_source("v12", root)
                with self.assertRaisesRegex(ValueError, "snapshot"):
                    cloud.check_source(head, root)
                snapshot.write_bytes(git("archive", "--format=tar", head))
                with self.assertRaisesRegex(ValueError, "controller pin"):
                    cloud.check_source(head, root)


if __name__ == "__main__":
    unittest.main()
