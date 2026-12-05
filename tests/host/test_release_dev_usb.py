"""Offline checks of the first-slot-only development loop and verified writes."""
import os
import sys
import unittest
from unittest.mock import Mock, patch
from test_fw_tools import Device, ReleaseFixture, boot, image, usb
import dev_usb as bench


class Bench(ReleaseFixture):
    def setUp(self):
        super().setUp()
        self.dev = Device()
        self.first = self.release(8)
        usb.write_spans(self.dev, usb.plan(bytes(self.dev.flash), self.first, build=self.build))
        self.dev.flash[usb.OTA:usb.OTA + 32] = boot(1)
        self.snapshot = bytes(self.dev.flash)

    def test_local_loop_and_signed_exit(self):
        self.assertEqual(bench.check_live(self.dev, self.snapshot), 8)
        local = image(b'1')
        usb.write_spans(self.dev, bench.plan(self.snapshot, local, None))
        self.assertEqual(bench.check_live(self.dev, self.snapshot, local), 8)
        for stale in (None, image(b'2')):
            with self.assertRaises(ValueError):
                bench.check_live(self.dev, self.snapshot, stale)
        usb.write_spans(self.dev, bench.plan(self.snapshot, *self.first[:2]))
        bench.check_live(self.dev, self.snapshot)
        later = self.release(10)
        usb.write_spans(self.dev, bench.plan(self.snapshot, *later[:2]))
        self.assertEqual(bench.original(bytes(self.dev.flash)), later)
        for lo, hi in ((0, usb.SLOTS[0]), (usb.SLOTS[1], usb.META),
                       (usb.META + usb.SECTOR, usb.FLASH)):
            self.assertEqual(self.dev.flash[lo:hi], self.snapshot[lo:hi])

    def test_preflight_and_readback(self):
        first = (usb.META, usb.EMPTY)
        for invalid in ((-usb.SECTOR, usb.EMPTY), (usb.FLASH, usb.EMPTY),
                        (usb.META + 1, usb.EMPTY), (usb.META, b"x"), (usb.META, b"")):
            with self.assertRaises(ValueError):
                usb.write_spans(self.dev, iter((first, invalid)))
            self.assertEqual(self.dev.flash, self.snapshot)
        with patch.object(self.dev, "read_flash", return_value=b""):
            with self.assertRaisesRegex(ValueError, "readback mismatch"):
                usb.write_spans(self.dev, [first, (usb.SLOTS[0], usb.EMPTY)])
        self.assertEqual(self.dev.flash[usb.SLOTS[0]:usb.SLOTS[1]], self.snapshot[usb.SLOTS[0]:usb.SLOTS[1]])

    def test_capture_inspect_repeat_and_restore(self):
        self.dev.read_mac = Mock(return_value=b"device")
        self.dev.hard_reset = Mock()
        self.dev._port = Mock()
        session = self.path / "session"
        local, other = self.path / "local.bin", self.path / "next.bin"
        local.write_bytes(image(b"1"))
        other.write_bytes(image(b"2"))

        def run(*options):
            argv = ["dev_usb", "--idle", "--port", "fake", "--session", str(session), *map(str, options)]
            with patch.object(sys, "argv", argv), patch.object(usb, "connect", return_value=self.dev):
                bench.main()

        mode = os.umask(0o077)
        try:
            run("--capture")
            self.assertEqual(bench.load(session), (b"device".hex(), self.snapshot))
            run("--development", local)
            self.dev.hard_reset.assert_not_called()
            self.assertEqual(self.dev.flash, self.snapshot)
            self.dev.read_mac.return_value = b"other!"
            with self.assertRaisesRegex(ValueError, "wrong unit"):
                run("--development", local, "--write-and-restart")
            self.assertEqual(self.dev.flash, self.snapshot)
            self.dev.read_mac.return_value = b"device"
            run("--development", local, "--write-and-restart")
            run("--previous-development", local, "--development", other, "--write-and-restart")
            run("--previous-development", other, "--signed", self.path / "8", "--write-and-restart")
            self.assertEqual(self.dev.hard_reset.call_count, 3)
            self.assertEqual(self.dev.flash, self.snapshot)
            (session / "initial.flash-backup.bin").write_bytes(b"corrupt")
            with self.assertRaisesRegex(ValueError, "backup hash mismatch"):
                run("--development", local, "--write-and-restart")
        finally:
            os.umask(mode)

    def test_rejections(self):
        for address in (0, usb.TABLE, usb.OTA, usb.OTA + usb.SECTOR, usb.META,
                        usb.META + usb.SECTOR, usb.SLOTS[0]):
            self.dev.flash[address] ^= 1
            with self.assertRaises(ValueError):
                bench.check_live(self.dev, self.snapshot)
            self.dev.flash[address] ^= 1
        self.build.joinpath('lvgl_demo_v9.bin').write_bytes(image(b'8', speed=0))
        bench.fw.sign(self.build, self.key, self.path / 'different-eight')
        same_number = bench.fw.assets(self.path / 'different-eight')[:2]
        for data, seal in (same_number, (image(b'1')[:-1], None), (image(b'2'), self.first[1]),
                           self.release(7)[:2], (b'', None)):
            with self.assertRaises(ValueError):
                bench.plan(self.snapshot, data, seal)
        for addr in (usb.TABLE, usb.OTA + usb.SECTOR, usb.META, usb.META + usb.SECTOR):
            broken = bytearray(self.snapshot)
            broken[addr] ^= 1
            with self.assertRaises(ValueError):
                bench.original(bytes(broken))


if __name__ == '__main__':
    unittest.main()
