"""Factory packaging, tamper rejection and full-chip replay using ephemeral keys."""
from contextlib import contextmanager
import hashlib
import json
import unittest
from unittest.mock import patch

from cryptography.hazmat.primitives import serialization

from test_fw_tools import ReleaseFixture, image, rel, table, usb
from check_factory import check
import fw_factory
import build_installer as site
import distribution


@contextmanager
def replace(path, data):
    original = path.read_bytes()
    try:
        path.write_bytes(data)
        yield
    finally:
        path.write_bytes(original)


class FactoryTests(ReleaseFixture):
    def setUp(self):
        super().setUp()
        self.assets = self.path / "17"
        self.out = self.path / "package"
        self.args = self.build / "flasher_args.json"
        self.boot = self.build / "bootloader/bootloader.bin"
        self.table = self.build / "partition_table/partition-table.bin"
        (self.build / "ota_data_initial.bin").write_bytes(usb.EMPTY * 2)
        self.release(17)
        self.configure("80m")

    def configure(self, freq):
        cfg = dict(BOOTLOADER_APP_ROLLBACK_ENABLE=True, BOOTLOADER_APP_ANTI_ROLLBACK=False,
                   IDF_TARGET="esp32s3", SECURE_BOOT=False, SECURE_FLASH_ENC_ENABLED=False,
                   ESPTOOLPY_FLASHMODE="dio", ESPTOOLPY_FLASHSIZE="16MB", ESPTOOLPY_FLASHFREQ=freq,
                   BOOTLOADER_OFFSET_IN_FLASH=0, PARTITION_TABLE_OFFSET=usb.TABLE)
        for name in ("config/sdkconfig.json", "bootloader/config/sdkconfig.json"):
            (self.build / name).write_text(json.dumps(cfg))
        settings = dict(flash_mode="dio", flash_size="16MB", flash_freq=freq)
        args = dict(flash_settings=settings, extra_esptool_args=dict(chip="esp32s3"),
                    write_flash_args=[s for k, v in settings.items() for s in ("--" + k, v)],
                    flash_files={})
        for name, addr, path in (
                ("bootloader", 0, "bootloader/bootloader.bin"),
                ("partition-table", usb.TABLE, "partition_table/partition-table.bin"),
                ("app", usb.SLOTS[0], "lvgl_demo_v9.bin"),
                ("otadata", usb.OTA, "ota_data_initial.bin")):
            args[name] = dict(file=path, offset=hex(addr), encrypted="false")
            args["flash_files"][hex(addr)] = path
        self.args.write_text(json.dumps(args))

    def package(self, fixture=True):
        fw_factory.factory(self.build, self.assets, self.out, fixture=fixture)

    def verify(self, fixture=True):
        fw_factory.verify_factory(self.build, self.assets, self.out, fixture=fixture)

    def test_trial_gate_and_replay(self):
        der = rel.public_key().public_bytes(serialization.Encoding.DER,
                                            serialization.PublicFormat.SubjectPublicKeyInfo)
        with patch.object(fw_factory, "TRIAL_SHA256", hashlib.sha256(der).hexdigest()):
            with self.assertRaises(ValueError):
                self.package(fixture=False)
            self.package()
            with self.assertRaises(ValueError):
                self.verify(fixture=False)
            check(self.build, self.assets, self.out, fixture=True)

    def test_site_modes(self):
        # Synthetic release and an inert module. Never put a live writer beside a trial image.
        bundle = self.path / site.BUNDLE
        bundle.write_bytes(b"// inert test module")
        self.out.mkdir()
        with self.assertRaisesRegex(ValueError, "unexpected esptool-js"):
            site.stage(self.out, "pages", self.build, self.assets, bundle)
        with patch.object(site, "BUNDLE_SHA256", fw_factory.sha(bundle.read_bytes())):
            site.stage(self.out, "pages", self.build, self.assets, bundle)
        page = (self.out / "index.html").read_text()
        ui, = self.out.glob("ui-*")
        self.assertIn(f"./{ui.name}/install.js", page)
        self.assertEqual((ui / site.BUNDLE).read_bytes(), bundle.read_bytes())
        self.assertEqual((ui / "driver.js").read_bytes(), (site.SOURCE / "serial.js").read_bytes())
        config = json.loads((ui / "release.js").read_text().removeprefix("export default ").strip()[:-1])
        self.assertFalse(config["fixture"])
        self.assertEqual(config["manifest"], "./releases/17/manifest.json")
        self.assertEqual(config["sha256"], fw_factory.sha((self.out / config["manifest"]).read_bytes()))
        fw_factory.verify_factory(self.build, self.assets, self.out / "releases/17")
        for row in (self.out / "SITE-SHA256SUMS").read_text().splitlines():
            digest, name = row.split("  ")
            self.assertEqual(digest, fw_factory.sha((self.out / name).read_bytes()))
        waiting = self.path / "waiting"
        waiting.mkdir()
        site.stage(waiting, "waiting")
        self.assertFalse((waiting / "releases").exists())
        self.assertFalse(list(waiting.rglob("driver.js")))
        self.assertIn("Installation unavailable", (waiting / "index.html").read_text())

    def test_public_boundary(self):
        root = distribution.root_files()
        for readme in (root["README.md"], (rel.ROOT / "README.md").read_bytes()):
            self.assertIn(b"[Install MTG Tracker](https://mistaboom.github.io/mtg-tracker/install/)", readme)
        self.assertIn(b"/mtg-tracker/blob/main/docs/firmware-releases.md", root["recovery/index.html"])
        self.assertNotIn(b"validation/", root["install/index.html"])
        self.assertIn(b"../validation/17/", distribution.validation_pointer(17))
        for notice in (b"Waveshare", b"Apache License", b"Metamorphous", b"LVGL", b"pako", b"Scryfall"):
            self.assertIn(notice, root["NOTICES.txt"])
        for family in ("Metamorphous", "Crimson Pro", "Monaspace Krypton", "Monospace"):
            license_file = rel.ROOT / "assets/fonts" / f"OFL-{family.replace(' ', '')}.txt"
            self.assertIn(f"based on {family}\n".encode(), root["NOTICES.txt"])
            self.assertIn(license_file.read_bytes().strip(), root["NOTICES.txt"])

        bundle = self.path / site.BUNDLE
        bundle.write_bytes(b"// inert test module")
        digest = fw_factory.sha(bundle.read_bytes())
        self.out.mkdir()
        with patch.object(site, "BUNDLE_SHA256", digest), patch.object(distribution, "BUNDLE_SHA", digest):
            site.stage(self.out, "pages", self.build, self.assets, bundle)
            files = distribution.version_files(self.out, 17, True)
            self.assertIn(b"Validation only", files["index.html"])
            self.assertNotIn(b"mtg-tracker/blob", files["index.html"])
            self.assertIn(b"../../recovery/", files["index.html"])
            self.assertEqual(files["NOTICES.txt"], root["NOTICES.txt"])
            self.assertEqual(files["releases/17/tracker.bin"], (self.assets / "tracker.bin").read_bytes())
            sums = files.pop("SITE-SHA256SUMS").decode().splitlines()
            self.assertEqual(sums, [f"{fw_factory.sha(data)}  {name}" for name, data in sorted(files.items())])
            stable = distribution.version_files(self.out, 17, False)["index.html"]
            for guide in (stable, root["recovery/index.html"]):
                self.assertIn("Settings → Update".encode(), guide)
                self.assertIn(b"Download", guide)
                self.assertIn(b"Not now", guide)
                self.assertIn(b"Next power-on", guide)
                self.assertIn(b"older signed", guide)
            self.assertNotIn(b"Validation only", stable)
            self.assertIn(b"has not been verified on hardware", stable)
            with self.assertRaises(ValueError):
                distribution.version_files(self.out, 18, False)
            extra = self.out / "debug.elf"
            extra.touch()
            with self.assertRaisesRegex(ValueError, "unexpected or missing"):
                distribution.version_files(self.out, 17, True)
            extra.unlink()
            extra.symlink_to(bundle)
            with self.assertRaisesRegex(ValueError, "symlink"):
                distribution.version_files(self.out, 17, True)
            extra.unlink()
            ui, = self.out.glob("ui-*")
            with replace(ui / "driver.js", b"unreviewed"), self.assertRaises(ValueError):
                distribution.version_files(self.out, 17, True)

    def test_flash_settings_follow_build(self):
        self.configure("40m")
        self.boot.write_bytes(image(b"1", bootloader=True, speed=0))
        self.release(18, speed=0)
        self.assets = self.path / "18"
        self.package()
        plan = json.loads((self.out / "manifest.json").read_text())
        self.assertEqual(plan["flash_settings"]["flash_freq"], "40m")
        self.verify()

    def test_bad_build_or_pair(self):
        for path, bad in (
                (self.boot, image(b"1")),  # Valid app masquerading as a bootloader.
                (self.boot, image(b"1", bootloader=True, speed=0)),
                (self.boot, self.boot.read_bytes()[:-1] + b"bad"),
                (self.table, table(usb.LEGACY)),
                (self.table, table(dict(usb.CURRENT, fw_meta=(1, 0x41, usb.META + usb.SECTOR, 8192)))),
                (self.table, bytes(usb.SECTOR)),
                (self.build / "lvgl_demo_v9.bin", image(b"18")),
                (self.build / "ota_data_initial.bin", bytes(8192)),
                (self.assets / rel.MANIFEST, self.assets.joinpath(rel.MANIFEST).read_bytes()[:80] + bytes(64))):
            with self.subTest(path=path, digest=hashlib.sha256(bad).hexdigest()), replace(path, bad):
                with self.assertRaises(ValueError):
                    self.package()

    def test_bad_flash_plan(self):
        for field, key, bad in (("extra_esptool_args", "chip", "esp32"),
                                ("flash_settings", "flash_size", "4MB"),
                                ("flash_files", "0x0", "../bootloader.bin"),
                                ("app", "offset", hex(usb.SLOTS[1])),
                                ("otadata", "encrypted", "true"),
                                ("partition-table", "offset", hex(usb.META))):
            args = json.loads(self.args.read_text())
            args[field][key] = bad
            with self.subTest(field=field), replace(self.args, json.dumps(args).encode()):
                with self.assertRaises(ValueError):
                    self.package()

    def test_every_file_checked(self):
        self.package()
        for path in self.out.iterdir():
            data = path.read_bytes()
            with self.subTest(path=path), replace(path, data[:-1] + bytes([data[-1] ^ 1])):
                with self.assertRaises(ValueError):
                    self.verify()

    def test_package_paths(self):
        self.package()
        index = self.out / "manifest.json"
        for path in ("../tracker.bin", "/tracker.bin", "https://example.org/tracker.bin"):
            data = index.read_bytes().replace(b'"tracker.bin"', json.dumps(path).encode())
            with self.subTest(path=path), replace(index, data), self.assertRaises(ValueError):
                self.verify()
        extra = self.out / "unrelated.txt"
        extra.touch()
        with self.assertRaises(ValueError):
            self.verify()
        extra.unlink()
        link = self.out / rel.IMAGE
        link.unlink()
        link.symlink_to(self.assets / rel.IMAGE)
        with self.assertRaises(ValueError):
            self.verify()

    def test_rehashed_substitutions(self):
        self.package()
        index = self.out / "manifest.json"
        sums = self.out / "SHA256SUMS"
        # Both substitutions still pass their own internal ESP checksums and
        # layout checks. Recompute public hashes as well to exercise binding
        # to the retained build, even when the OTA pair remains valid.
        for name, bad in (("bootloader.bin", image(b"2", bootloader=True)),
                          ("partition-table.bin", table(dict(reversed(list(usb.CURRENT.items())))))):
            path = self.out / name
            plan = json.loads(index.read_text())
            part = next(p for p in plan["builds"][0]["parts"] if p["path"] == name)
            old = part["sha256"]
            new = hashlib.sha256(bad).hexdigest()
            modified = index.read_text().replace(old, new).encode()
            hashes = sums.read_text().replace(old, new).replace(
                hashlib.sha256(index.read_bytes()).hexdigest(), hashlib.sha256(modified).hexdigest())
            with self.subTest(name=name), replace(path, bad), replace(index, modified), replace(sums, hashes.encode()):
                with self.assertRaises(ValueError):
                    self.verify()


if __name__ == "__main__":
    unittest.main()
