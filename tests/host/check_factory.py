"""Replay a browser factory package against simulated 16 MiB flash. No serial I/O."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from test_fw_tools import boot, rel, table, usb
import fw_factory


def boards(image, manifest):
    yield "blank", bytearray(b"\xff" * usb.FLASH)
    # Illustrative occupied flash, with data even beyond the final metadata sector.
    demo = bytearray(b"\xa5" * usb.FLASH)
    demo[usb.TABLE:usb.TABLE + usb.SECTOR] = table(usb.LEGACY)
    yield "demo-like", demo
    # A negative safety case. Never use the browser on an existing tracker.
    prior = bytearray(b"\xff" * usb.FLASH)
    prior[usb.TABLE:usb.TABLE + usb.SECTOR] = table(usb.CURRENT)
    prior[usb.OTA:usb.OTA + 32] = boot(1)
    prior[usb.OTA + usb.SECTOR:usb.OTA + usb.SECTOR + 32] = boot(2)
    prior[usb.SLOTS[1]:usb.SLOTS[1] + len(image)] = image
    prior[usb.META + usb.SECTOR:usb.META + usb.SECTOR + len(manifest)] = manifest
    rel.require(usb.confirmed_slot(prior) == 1, "invalid slot-1 fixture")
    yield "previous slot 1", prior


def program(flash, parts, *, erase):
    if erase:
        flash[:] = b"\xff" * usb.FLASH
    for offset, blob in parts:
        # Model the flash sector erase and the exact payload. Partial sectors
        # keep an erased tail. No library may rewrite the signed app header.
        data = usb.pad(blob)
        flash[offset:offset + len(data)] = data


def check(build, assets, out, fixture=False):
    fw_factory.verify_factory(build, assets, out, fixture)
    image, seal, version = rel.assets(assets)
    plan = json.loads((out / "manifest.json").read_bytes())
    target, = plan["builds"]
    rel.require(target["chipFamily"] == "ESP32-S3" and plan["version"] == str(version)
                and plan["fixture"] is fixture and plan["new_install_prompt_erase"] is False
                and plan["new_install_improv_wait_time"] == 0, "unexpected browser settings")

    # Construct expected flash independently of the browser plan, including
    # every gap, slot 1, all user partitions and both metadata tails.
    expected = bytearray(b"\xff" * usb.FLASH)
    layout = [
        (0, "bootloader.bin", (build / "bootloader/bootloader.bin").read_bytes()),
        (usb.TABLE, "partition-table.bin", (build / "partition_table/partition-table.bin").read_bytes()),
        (usb.SLOTS[0], rel.IMAGE, image),
        (usb.OTA, "ota_data_initial.bin", usb.EMPTY * 2),
        (usb.META, rel.MANIFEST, seal),
    ]
    sums = {f"{hashlib.sha256((out / name).read_bytes()).hexdigest()}  {name}"
            for name in ["manifest.json", *(name for _, name, _ in layout)]}
    rel.require(sorted((out / "SHA256SUMS").read_text().splitlines()) == sorted(sums),
                "incomplete or incorrect SHA256SUMS")
    parts = []
    for part, (offset, name, blob) in zip(target["parts"], layout, strict=True):
        rel.require(part["path"] == name and part["offset"] == offset, f"wrong route for {name}")
        data = (out / part["path"]).read_bytes()
        rel.require(len(data) == part["size"] and hashlib.sha256(data).hexdigest() == part["sha256"],
                    f"bad size or SHA-256 for {name}")
        parts.append((part["offset"], data))
        expected[offset:offset + len(blob)] = blob

    # Independently apply IDF's actual flash arguments with Espressif's offline
    # merger. This catches header rewrites as well as offset and padding errors.
    args = json.loads((build / "flasher_args.json").read_bytes())
    with tempfile.TemporaryDirectory() as tmp:
        merged = Path(tmp) / "merged.bin"
        subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge_bin",
                        "--output", str(merged), "--fill-flash-size", plan["flash_settings"]["flash_size"],
                        *args["write_flash_args"],
                        *(arg for pair in args["flash_files"].items() for arg in pair),
                        hex(usb.META), str((assets / rel.MANIFEST).resolve())], cwd=build, check=True)
        rel.require(merged.read_bytes() == expected, "esptool merge differs from expected flash")
        print("All 16 MiB match esptool merge_bin, SHA-256", hashlib.sha256(expected).hexdigest())

    for label, flash in boards(image, seal):
        if label != "blank":
            partial = flash.copy()
            program(partial, parts, erase=False)
            rel.require(partial != expected, "fixture must expose skipped whole-chip erase")
        program(flash, parts, erase=True)
        rel.require(flash == expected, f"unexpected data after {label} install")
        usb.check_map(flash[usb.TABLE:usb.TABLE + usb.SECTOR], usb.CURRENT)
        rel.require(flash[usb.OTA:usb.META] == usb.EMPTY * 2, "stale boot record")
        # IDF 5.5 bootloader_utility.c tries ota_0 when both records are
        # erased and no factory partition exists. Model set_actual_ota_seq
        # after that image passes verification. This does not run the ROM.
        actual = bytes(flash[usb.SLOTS[0]:usb.SLOTS[0] + len(image)])
        metadata = bytes(flash[usb.META:usb.META + rel.MANIFEST_SIZE])
        rel.require(actual == image and metadata == seal and rel.verify(actual, metadata) == version,
                    "running slot differs from the signed OTA pair")
        flash[usb.OTA:usb.OTA + 32] = boot(1)
        rel.require(usb.confirmed_slot(flash) == 0, "wrong modeled first boot")
        print(f"{label} → all 16 MiB matched, modeled ota_0 VALID, signed release {version}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "assets", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--fixture", action="store_true")
    check(**vars(parser.parse_args()))
