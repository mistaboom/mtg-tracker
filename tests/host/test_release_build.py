"""Offline release archive and recovery tests. All firmware, keys and drivers are fixtures."""
import json
from pathlib import Path
import shutil
import unittest
from unittest.mock import patch

import test_factory
from test_fw_tools import rel
import release_build as archive


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        # Reuse the minimal S3 image, real P-256 signature and exact flash layout.
        fixture = test_factory.FactoryTests()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        self.out, self.key = fixture.path / "private", fixture.key
        self.out.mkdir()
        shutil.copytree(fixture.build, self.out / "build")
        shutil.copyfile(rel.PUBLIC, self.out / "fw_public.pem")
        shutil.copyfile(archive.ROOT / "dependencies.lock", self.out / "dependencies.lock")
        driver = b"// inert test driver"
        (self.out / archive.installer.BUNDLE).write_bytes(driver)
        # No SDK is involved here. Real check_image is exercised by every CI target build.
        for mock in (patch.object(archive, "revision", return_value="a" * 40),
                     patch.object(archive, "check_image"),
                     patch.object(archive.installer, "BUNDLE_SHA256", archive.sha(driver)),
                     patch.object(archive, "log", side_effect=self.replay)):
            mock.start()
            self.addCleanup(mock.stop)
        (self.out / "release.json").write_text(json.dumps(archive.identity(17)))
        (self.out / archive.INPUTS).write_bytes(archive.sums(self.out, inputs=True))

    def replay(self, path, *args):
        # The in-process fixture changes the public PEM for this test only.
        from contextlib import redirect_stdout
        cmd = list(args)
        get = lambda flag: Path(cmd[cmd.index(flag) + 1])
        with path.open("w") as stream, redirect_stdout(stream):
            test_factory.check(get("--build"), get("--assets"), get("--out"))

    def test_recovery(self):
        archive.sign(17, self.out, self.key)
        original = (self.out / archive.SUMS).read_bytes()
        # No key needed to retry a completed archive or recover a completed signature.
        missing = self.out.parent / "absent"
        archive.sign(17, self.out, missing)
        (self.out / archive.SUMS).unlink()
        archive.sign(17, self.out, missing)
        self.assertEqual(original, (self.out / archive.SUMS).read_bytes())
        # Recover from only the durable unsigned checkpoint. RFC 6979 must give
        # exactly the same signature, browser plan, entry point and complete file set.
        (self.out / archive.SUMS).unlink()
        shutil.rmtree(self.out / "assets")
        archive.sign(17, self.out, self.key)
        self.assertEqual(original, (self.out / archive.SUMS).read_bytes())

    def test_reject_changes(self):
        archive.sign(17, self.out, self.key)
        with self.assertRaises(ValueError):
            archive.verify(18, self.out)
        with patch.object(archive, "revision", return_value="b" * 40), self.assertRaises(ValueError):
            archive.verify(17, self.out)
        page = self.out / "site/index.html"
        page.write_bytes(b"conflicting UI")
        with self.assertRaises(ValueError):
            archive.sign(17, self.out, self.key)
        (self.out / archive.SUMS).write_bytes(archive.sums(self.out))
        with self.assertRaises(ValueError):
            archive.verify(17, self.out)
        (self.out / archive.SUMS).unlink()
        with self.assertRaises(ValueError):
            archive.sign(17, self.out, self.key)
        self.assertEqual(page.read_bytes(), b"conflicting UI")

    def test_refuse_bad_inputs(self):
        with patch.object(archive.factory, "TRIAL_SHA256", archive.fingerprint()), self.assertRaises(ValueError):
            archive.verify_inputs(17, self.out)
        link = self.out / "symlink"
        link.symlink_to(self.key)
        with self.assertRaises(ValueError):
            archive.sign(17, self.out, self.key)
        link.unlink()
        (self.out / "build/bootloader/bootloader.bin").write_bytes(b"changed")
        with self.assertRaises(ValueError):
            archive.sign(17, self.out, self.key)
        self.assertFalse((self.out / "assets").exists())
        for bad in ("0", "01", "1.0", "+1", "٤", "4294967296"):
            with self.assertRaises(ValueError):
                archive.number(bad)


if __name__ == "__main__":
    unittest.main()
