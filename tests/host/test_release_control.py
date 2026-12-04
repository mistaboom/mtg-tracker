import io
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import release as r


class Control(unittest.TestCase):
    def test_monotonic(self):
        for n in (1, 8, 9):
            with self.assertRaises(ValueError):
                r.reserve(n, "a" * 40, {8, 9})
        self.assertNotEqual(r.reserve(10, "a" * 40, {9}), r.reserve(10, "a" * 40, {9}))

    def test_sealed_retry_rejects_a_different_reviewed_source(self):
        with patch.object(r.build, "revision", return_value="b" * 40), \
             patch.object(r, "sync", return_value="vault"), \
             patch.object(r, "oid", side_effect=["8", "reservation.json\narchive.sig\narchive.tar.gz"]), \
             patch.object(r, "read", return_value=b'{"source":"other"}'), \
             patch.object(r, "restore") as restore:
            with self.assertRaisesRegex(ValueError, "different reviewed revision"):
                r.prepare(8, "b" * 40)
            restore.assert_not_called()

    def test_hold(self):
        for args in [(8, "stable", "BOARD-ONLINE proof"), (9, "validation", ""),
                     (9, "stable", ""), (9, "stable", "BOARD-ONLINE")]:
            with self.assertRaises(ValueError):
                r.gate(*args)
        r.gate(8, "validation", "")
        r.gate(9, "verify", "")
        r.gate(9, "stable", "BOARD-ONLINE passdowns/16.md")

    def test_seal_binds_all_inputs(self):
        records = {r.record(v, sha * 40, data) for v in (8, 9) for sha in "ab" for data in (b"x", b"y")}
        self.assertEqual(len(records), 8)

    def test_archive_roundtrip_and_traversal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "source"
            src.mkdir()
            (src / ".nojekyll").touch()
            (src / "payload").write_bytes(bytes(range(256)))
            data = r.pack(src)
            self.assertEqual(data, r.pack(src))
            r.unpack(data, root / "restored")
            self.assertEqual(r.build.hashes(src), r.build.hashes(root / "restored"))
            bad = io.BytesIO()
            with tarfile.open(fileobj=bad, mode="w:gz") as tar:
                tar.addfile(tarfile.TarInfo("../outside"))
            with self.assertRaises(ValueError):
                r.unpack(bad.getvalue(), root / "restored")
