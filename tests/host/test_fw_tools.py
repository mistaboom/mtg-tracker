"""Exercise signing, migration and both seed directions without opening USB."""
import binascii
from functools import reduce
import hashlib
import json
import operator
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import fw_release as rel
import fw_usb as usb


def image(version, project=rel.PROJECT, *, bootloader=False, speed=0xf):
    # Minimal one-segment IDF envelope with a real ESP checksum and appended hash.
    payload = bytearray(512)
    if bootloader:
        struct.pack_into("<II32s", payload, 0, 0x50, 1, version)
    else:
        struct.pack_into("<I12x32s32s", payload, 0, 0xabcd5432, version, project)
        pem = rel.PUBLIC.read_bytes()
        payload[256:256 + len(pem)] = pem
    data = (struct.pack("<BBBB8xH9xBII", 0xe9, 1, 2, 0x40 | speed, 9, 1, 0x3c000020, len(payload)) +
            payload + bytes(15) + bytes([reduce(operator.xor, payload, 0xef)]))
    return data + hashlib.sha256(data).digest()


def table(entries):
    rows = b"".join(struct.pack("<HBBII16sI", 0x50aa, *values, name.encode(), 0)
                    for name, values in entries.items())
    return usb.pad(rows + b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(rows).digest())


def boot(seq, state=2):
    crc = binascii.crc32(struct.pack("<I", seq), 0xffffffff)
    return struct.pack("<I20sII", seq, b"\xff" * 20, state, crc)


class Device:
    FLASH_WRITE_SIZE = 2048

    def __init__(self):
        self.flash = bytearray(b"\x59" * usb.FLASH)
        self.flash[usb.TABLE:usb.TABLE + usb.SECTOR] = table(usb.LEGACY)
        self.flash[usb.OTA:usb.META + 8192] = usb.EMPTY * 4

    def read_flash(self, offset, size):
        return bytes(self.flash[offset:offset + size])

    def flash_begin(self, size, offset):
        self.offset = offset
        self.flash[offset:offset + size] = b"\xff" * size
        return size // self.FLASH_WRITE_SIZE

    def flash_block(self, blob, i, timeout):
        pos = self.offset + i * self.FLASH_WRITE_SIZE
        self.flash[pos:pos + len(blob)] = blob

    def flash_finish(self, reboot, timeout):
        assert not reboot


class ReleaseFixture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=Path.home())
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        key = ec.generate_private_key(ec.SECP256R1())
        self.key = self.path / "private.pem"
        self.key.write_bytes(key.private_bytes(serialization.Encoding.PEM,
                                                serialization.PrivateFormat.PKCS8,
                                                serialization.NoEncryption()))
        self.key.chmod(0o600)
        override = patch.object(rel, "PUBLIC", self.path / "public.pem")
        override.start()
        self.addCleanup(override.stop)
        rel.PUBLIC.write_bytes(key.public_key().public_bytes(
            serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
        self.build = self.path / "build"
        for name in ("config", "partition_table", "bootloader"):
            (self.build / name).mkdir(parents=True)
        (self.build / "bootloader/config").mkdir()
        (self.build / "bootloader/config/sdkconfig.json").write_text(json.dumps(dict(
            BOOTLOADER_APP_ROLLBACK_ENABLE=True, BOOTLOADER_APP_ANTI_ROLLBACK=False)))
        (self.build / "config/sdkconfig.json").write_text(json.dumps(dict(
            BOOTLOADER_APP_ROLLBACK_ENABLE=True, IDF_TARGET="esp32s3",
            ESPTOOLPY_FLASHSIZE="16MB", SECURE_BOOT=False)))
        (self.build / "partition_table/partition-table.bin").write_bytes(table(usb.CURRENT))
        (self.build / "bootloader/bootloader.bin").write_bytes(image(b"1", bootloader=True))

    def release(self, n, *, speed=0xf):
        out = self.path / str(n)
        (self.build / "lvgl_demo_v9.bin").write_bytes(image(str(n).encode(), speed=speed))
        rel.sign(self.build, self.key, out)
        return rel.assets(out)


class Tests(ReleaseFixture):
    def setUp(self):
        super().setUp()
        self.dev = Device()

    def test_assets(self):
        data, manifest, version = self.release(17)
        self.assertEqual((version, len(manifest)), (17, 144))
        with self.assertRaises(ValueError):
            rel.verify(data, manifest[:-1] + bytes([manifest[-1] ^ 1]))
        for bad in (data + b"\xff", data[:-1], image(b"01"), image(b"4294967296"),
                    image(b"1", b"wrong")):
            with self.assertRaises(ValueError):
                rel.header(bad)
        self.key.chmod(0o644)
        with self.assertRaises(ValueError):
            self.release(18)

    def test_migrate_and_seed(self):
        path = self.path / "backup"
        backup = usb.save_backup(self.dev, path)
        with self.assertRaises(FileExistsError):
            usb.save_backup(self.dev, path)
        first = self.release(1)
        usb.write(self.dev, backup, usb.plan(backup, first, build=self.build))
        flash = self.dev.flash
        self.assertEqual(flash[0x9000:0x10000], backup[0x9000:0x10000])
        self.assertEqual(flash[0x810000:usb.OTA], backup[0x810000:usb.OTA])
        self.assertEqual(flash[usb.META + 8192:], backup[usb.META + 8192:])
        self.assertEqual(flash[usb.OTA:usb.META], usb.EMPTY * 2)
        for running in (0, 1):
            update = self.release(running + 2)
            addr = usb.OTA + running * usb.SECTOR
            flash[addr:addr + 32] = boot(running + 1, 1)
            with self.assertRaises(ValueError):
                usb.plan(flash, update, running=running)
            flash[addr:addr + 32] = boot(running + 1)
            with self.assertRaises(ValueError):
                usb.plan(flash, update, running=1 - running)
            with self.assertRaises(ValueError):
                usb.plan(flash, first, running=running)
            before = bytes(flash)
            changes = usb.plan(before, update, running=running)
            self.assertEqual([addr for addr, _ in changes],
                             [usb.META + (1 - running) * usb.SECTOR, usb.SLOTS[1 - running],
                              usb.META + (1 - running) * usb.SECTOR])
            usb.write(self.dev, before, changes)
            self.assertEqual(flash[usb.OTA:usb.META], before[usb.OTA:usb.META])

    def test_interrupted_migration(self):
        release = self.release(1)
        original = bytes(self.dev.flash)
        expected = usb.plan(original, release, build=self.build)
        self.dev.flash[usb.META] = 0
        self.assertEqual(usb.resume_baseline(self.dev.flash, original, release, self.build), expected)
        self.dev.flash[0x9000] ^= 1
        with self.assertRaises(ValueError):
            usb.resume_baseline(self.dev.flash, original, release, self.build)

    def test_refuse_unknown_layout(self):
        release = self.release(1)
        for addr in (usb.TABLE + 7, usb.TABLE + 0xfff, usb.OTA, usb.META + 8191):
            self.dev.flash[addr] ^= 1
            with self.assertRaises(ValueError):
                usb.plan(self.dev.flash, release, build=self.build)
            self.dev.flash[addr] ^= 1


if __name__ == "__main__":
    unittest.main()
