#!/usr/bin/env python3
"""Explicit offline migration or seed via the ESP-IDF 5.5 esptool 4.x stub."""
import argparse
import binascii
import hashlib
import os
import struct
from pathlib import Path

import esptool

from fw_release import (HEADER, MANIFEST_SIZE, ROOT, SLOT_SIZE, assets, check_build, check_esp,
                        require, verify)

FLASH = 16 << 20
SECTOR = 4096
TABLE = 0x8000
OTA = 0xfa0000
META = 0xfa2000
SLOTS = (0x10000, 0x410000)
EMPTY = b"\xff" * SECTOR
FIXED = {
    "nvs": (1, 2, 0x9000, 0x6000),
    "phy_init": (1, 1, 0xf000, 0x1000),
    "storage": (1, 0x82, 0x810000, 7 << 20),
    "coredump": (1, 3, 0xf20000, 0x40000),
    "diagnostics": (1, 0x40, 0xf60000, 0x40000),
}
LEGACY = dict(FIXED, factory=(0, 0, SLOTS[0], 2 * SLOT_SIZE))
CURRENT = dict(FIXED, ota_0=(0, 0x10, SLOTS[0], SLOT_SIZE),
               ota_1=(0, 0x11, SLOTS[1], SLOT_SIZE),
               otadata=(1, 0, OTA, 8192), fw_meta=(1, 0x41, META, 8192))


def check_map(table, expected):
    # Verify every entry including its flags and the IDF table checksum.
    require(len(table) in (0xc00, SECTOR), "wrong table size")
    entries = {}
    for pos in range(0, 0xc00, 32):
        row = table[pos:pos + 32]
        if row[:16] == b"\xeb\xeb" + b"\xff" * 14:
            require(hashlib.md5(table[:pos]).digest() == row[16:], "table MD5 mismatch")
            require(entries == expected and table[pos + 32:] == EMPTY[:len(table) - pos - 32],
                    "unexpected layout or occupied partition-table tail")
            return entries
        magic, kind, subtype, offset, size, label, flags = struct.unpack("<HBBII16sI", row)
        name = label.rstrip(b"\0").decode("ascii")
        require(magic == 0x50aa and not flags and name not in entries, "unexpected partition entry")
        entries[name] = (kind, subtype, offset, size)
    raise ValueError("missing IDF table checksum")


def confirmed_slot(flash):
    # The rollback bootloader initializes a VALID entry on the first OTA-only boot.
    valid = []
    for start in (OTA, OTA + SECTOR):
        row = flash[start:start + 32]
        if row == EMPTY[:32]:
            continue
        seq, state, crc = struct.unpack("<I20xII", row)
        require(0 < seq < 0xffffffff and crc == binascii.crc32(row[:4], 0xffffffff),
                "damaged otadata")
        require(state in (2, 3, 4), "unconfirmed OTA boot, finish self-test or rollback first")
        if state == 2:  # VALID, ignore INVALID and ABORTED
            valid.append(seq)
    require(valid, "no confirmed boot entry")
    return (max(valid) - 1) % 2


def pad(blob):
    return blob + b"\xff" * (-len(blob) % SECTOR)


def plan(flash, release, *, build=None, running=None):
    require(len(flash) == FLASH, "incomplete 16 MiB backup")
    data, manifest, version = release
    require(version == verify(data, manifest), "release mismatch")
    if build is not None:
        check_map(flash[TABLE:TABLE + SECTOR], LEGACY)
        require(flash[OTA:META + 8192] == EMPTY * 4, "new metadata area already occupied")
        check_build(build)
        boot = (build / "bootloader/bootloader.bin").read_bytes()
        table = (build / "partition_table/partition-table.bin").read_bytes()
        check_esp(boot)
        require(len(boot) <= TABLE and (build / "lvgl_demo_v9.bin").read_bytes() == data,
                "oversize bootloader or wrong build for signed baseline")
        check_map(table, CURRENT)
        # otadata and both manifest sectors were checked erased. IDF initializes
        # ota_0 on first boot. Switch the legacy partition table last.
        return [(SLOTS[0], pad(data)), (META, pad(manifest)), (0, pad(boot)), (TABLE, pad(table))]

    check_map(flash[TABLE:TABLE + SECTOR], CURRENT)
    require(running in (0, 1) and confirmed_slot(flash) == running,
            "running slot must match the confirmed boot selection")
    start = META + running * SECTOR
    old = flash[start:start + MANIFEST_SIZE]
    size = HEADER.unpack_from(old)[2]
    require(0 < size <= SLOT_SIZE, "invalid running image size")
    current = verify(flash[SLOTS[running]:SLOTS[running] + size], old)
    require(version > current, "seed must be newer than the confirmed image")
    target = 1 - running
    # Invalidate any old offer first. Never select a boot partition over USB.
    meta = META + target * SECTOR
    return [(meta, EMPTY), (SLOTS[target], pad(data)), (meta, pad(manifest))]


def resume_baseline(flash, original, release, build):
    # Only replay the exact baseline on the same, still offline unit. Reject
    # drift anywhere else, including a bootloader that has initialized otadata.
    changes = plan(original, release, build=build)
    masked = bytearray(flash)
    for addr, blob in changes:
        masked[addr:addr + len(blob)] = original[addr:addr + len(blob)]
    require(masked == original, "device changed outside baseline writes, refusing recovery")
    return changes


def connect(port):
    require(esptool.__version__.split('.')[0] == "4", "use ESP-IDF 5.5's esptool 4.x")
    rom = esptool.detect_chip(port)
    require(rom.CHIP_NAME == "ESP32-S3" and not rom.secure_download_mode
            and not rom.get_flash_encryption_enabled() and not rom.get_secure_boot_enabled(),
            "requires a plain ESP32-S3 with unrestricted download mode")
    dev = rom if rom.IS_STUB else rom.run_stub()
    flash_id = dev.flash_id()
    require(esptool.DETECTED_FLASH_SIZES.get(flash_id >> 16) == "16MB", "expected 16 MiB flash")
    dev.flash_set_parameters(FLASH)
    dev.change_baud(460800)
    # The default stub block is larger than a metadata sector. Constrain
    # both erase and program to the exact sector-aligned span, even for 144 B.
    dev.FLASH_WRITE_SIZE = min(dev.FLASH_WRITE_SIZE, SECTOR)
    print(f"S3 {bytes(dev.read_mac()).hex(':')} JEDEC {flash_id:#08x}, 16 MiB")
    return dev


def save_backup(dev, path):
    require(not path.resolve().is_relative_to(ROOT), "store private backups outside the repository")
    print("Reading the full device twice to verify the backup. Keep USB and power connected.", flush=True)
    data = dev.read_flash(0, FLASH)
    require(len(data) == FLASH, "short backup")
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    require(path.read_bytes() == data == dev.read_flash(0, FLASH), "backup readback mismatch")
    print(f"Verified {path}, SHA-256 {hashlib.sha256(data).hexdigest()}")
    return data


def write_spans(dev, changes):
    """Program checked spans and verify each readback, preserving their order."""
    block = dev.FLASH_WRITE_SIZE
    require(block > 0 and SECTOR % block == 0, "unsupported stub block size")
    # Validate the entire plan before the first erase, including repeated
    # writes to the same metadata sector when sealing a completed image.
    changes = list(changes)
    for addr, blob in changes:
        require(addr >= 0 and blob and addr % SECTOR == len(blob) % SECTOR == 0 and addr + len(blob) <= FLASH,
                "empty, unaligned or out-of-bounds write")
    for addr, blob in changes:
        count = dev.flash_begin(len(blob), addr)
        require(count * block == len(blob), "unexpected stub block size")
        for i in range(count):
            dev.flash_block(blob[i * block:(i + 1) * block], i, timeout=15)
        dev.flash_finish(reboot=False, timeout=15)
        require(dev.read_flash(addr, len(blob)) == blob, f"readback mismatch at {addr:#x}")
        print(f"Verified {addr:#08x} + {len(blob):#x}", flush=True)


def write(dev, before, changes):
    expected = bytearray(before)
    changes = list(changes)
    write_spans(dev, changes)
    for addr, blob in changes:
        expected[addr:addr + len(blob)] = blob
    require(dev.read_flash(0, FLASH) == expected, "full readback mismatch, retain backup")
    print("Verified all 16 MiB including unchanged regions.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    cmds = parser.add_subparsers(dest="action", required=True)
    for action in ("baseline", "seed"):
        cmd = cmds.add_parser(action)
        cmd.add_argument("--assets", type=Path, required=True)
        cmd.add_argument("--backup", type=Path, required=True, help="new private file outside Git")
        cmd.add_argument("--port", required=True)
        cmd.add_argument("--idle", required=True, action="store_true",
                         help="I checked no counter handoff, game or update is in progress")
        cmd.add_argument("--write", action="store_true", help="actually program the listed regions")
        if action == "baseline":
            cmd.add_argument("--build", type=Path, required=True)
            cmd.add_argument("--resume-from", type=Path,
                             help="verified original backup of this interrupted offline baseline")
        else:
            cmd.add_argument("--running", type=int, choices=(0, 1), required=True,
                             help="confirmed running slot from this tracker's boot log")
    args = parser.parse_args()
    release = assets(args.assets)
    require(not args.backup.exists(), "choose a new backup path")
    dev = connect(args.port)
    flash = save_backup(dev, args.backup)
    if args.action == "baseline" and args.resume_from:
        changes = resume_baseline(flash, args.resume_from.read_bytes(), release, args.build)
    else:
        changes = plan(flash, release, build=getattr(args, "build", None),
                       running=getattr(args, "running", None))
    for addr, blob in changes:
        print(f"Planned {addr:#08x} through {addr + len(blob) - 1:#08x}")
    if args.write:
        write(dev, flash, changes)
    else:
        print("Inspection only. No flash writes requested.")
    print("Leave download mode by power cycling without holding BOOT.")


if __name__ == "__main__":
    main()
