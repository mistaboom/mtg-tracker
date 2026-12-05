"""Decode old and new update events from a synthetic version-one journal."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import struct
import sys
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import read_diagnostics as diag


def slot(sequence, kind, detail, value):
    # Only the first byte of the data field is defined for source events.
    data = bytes([value]) + b"private-query"
    payload = struct.pack("<BBBBIIIIIHH24s", 1, kind, 1, detail, 0, 0, 0, 0, 0, 0, 0,
                          data if kind >= 17 else struct.pack("<I", value))
    body = struct.pack("<4sI52s", b"MTG1", sequence, payload)
    return body + struct.pack("<I", zlib.crc32(body))


class UpdateDiagnostics(unittest.TestCase):
    def test_decode(self):
        events = [(12, 0, 42), (16, 0, 75), (17, 1, 1), (17, 2, 1), (17, 1, 5), (17, 2, 10),
                  (17, 3, 11), (17, 255, 255), (255, 255, 255)]
        image = b"".join(slot(i, *event) for i, event in enumerate(events))
        output = StringIO()
        with redirect_stdout(output), redirect_stderr(output):
            diag.decode(image)
        log = output.getvalue()
        for expected in ("firmware ready release=42", "firmware progress 75%",
                         "source=https status=check (metadata)", "source=peer status=check (metadata)",
                         "source=https status=network", "source=peer status=start (transfer)",
                         "source=usb-or-recovered-seal status=staged (saved image)",
                         "source=unknown status=unknown", "unsupported version=1 kind=255"):
            self.assertIn(expected, log)
        self.assertNotIn("private-query", log)
        self.assertNotIn(b"private-query".hex(), log)


if __name__ == "__main__":
    unittest.main()
