"""Replay the actual release pair on simulated flash, without opening USB."""
import argparse
from pathlib import Path

from test_fw_tools import Device, boot, rel, usb


def check(baseline, seed, legacy_table):
    first = rel.assets(baseline / "assets")
    second = rel.assets(seed / "assets")
    dev = Device()
    if legacy_table:
        table = usb.pad(legacy_table.read_bytes())
        usb.check_map(table, usb.LEGACY)
        dev.flash[usb.TABLE:usb.TABLE + usb.SECTOR] = table
    before = bytes(dev.flash)
    changes = usb.plan(before, first, build=baseline / "build")
    usb.write(dev, before, changes)
    # Simulate IDF's initial VALID entry, then seed the opposite slot.
    dev.flash[usb.OTA:usb.OTA + 32] = boot(1)
    baseline_flash = bytes(dev.flash)
    usb.write(dev, baseline_flash, usb.plan(baseline_flash, second, running=0))
    usb.require(usb.confirmed_slot(dev.flash) == 0, "seed changed boot selection")
    for i, (image, manifest, version) in enumerate((first, second)):
        addr = usb.SLOTS[i]
        seal = usb.META + i * usb.SECTOR
        actual = bytes(dev.flash[addr:addr + len(image)])
        metadata = bytes(dev.flash[seal:seal + len(manifest)])
        usb.require(rel.verify(actual, metadata) == version and actual == image and metadata == manifest,
                    "simulated flash differs from release")
    for start, end in ((0x9000, 0x10000), (0x810000, usb.OTA), (usb.META + 8192, usb.FLASH)):
        usb.require(dev.flash[start:end] == before[start:end], "protected data changed")
    print("Simulated 16 MiB migration and seed preserved all protected ranges and boot selection.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path, help="directory containing build and assets")
    parser.add_argument("seed", type=Path, help="directory containing newer assets")
    parser.add_argument("--legacy-table", type=Path, help="optional original IDF partition-table.bin")
    args = parser.parse_args()
    check(args.baseline, args.seed, args.legacy_table)
