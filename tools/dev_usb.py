#!/usr/bin/env python3
"""Bench development only. Replace the initial confirmed ota_0 app before first OTA.

One twice-read backup per idle bench session. A local development image has no
seal, so the stock verifier disables all OTA. Keep its exact bytes for the next
invocation. Finish by restoring the original pair or a newer signed baseline.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path

import fw_release as fw
import fw_usb as usb
from fw_release import require


def digest(blob):
    return hashlib.sha256(blob).hexdigest()


def original(snapshot):
    require(len(snapshot) == usb.FLASH, "short backup")
    usb.check_map(snapshot[usb.TABLE:usb.TABLE + usb.SECTOR], usb.CURRENT)
    require(usb.confirmed_slot(snapshot) == 0 and
            snapshot[usb.OTA + usb.SECTOR:usb.META] == usb.EMPTY,
            "requires the initial confirmed ota_0 with unused alternate boot record")
    require(snapshot[usb.META + usb.SECTOR:usb.META + 2 * usb.SECTOR] == usb.EMPTY,
            "alternate metadata in use, use normal updates")
    manifest = snapshot[usb.META:usb.META + fw.MANIFEST_SIZE]
    length = fw.HEADER.unpack_from(manifest)[2]
    require(0 < length <= fw.SLOT_SIZE and snapshot[usb.META:usb.META + usb.SECTOR] == usb.pad(manifest),
            "unknown baseline seal")
    data = snapshot[usb.SLOTS[0]:usb.SLOTS[0] + length]
    return data, manifest, fw.verify(data, manifest)


def check_live(dev, snapshot, previous=None):
    data, manifest, version = original(snapshot)
    if previous is not None:
        fw.header(previous)
        data, manifest = previous, b''
    # Compare the entire boot region, selection and both seals, including tails.
    end = usb.TABLE + usb.SECTOR
    require(dev.read_flash(0, end) == snapshot[:end], "bootloader or layout changed")
    expected = snapshot[usb.OTA:usb.META] + (usb.pad(manifest) if manifest else usb.EMPTY) + usb.EMPTY
    require(dev.read_flash(usb.OTA, len(expected)) == expected, "boot state or seal mismatch")
    require(dev.read_flash(usb.SLOTS[0], len(data)) == data, "current app differs from expected bytes")
    return version


def plan(snapshot, data, manifest, previous=None):
    app, old, version = original(snapshot)
    fw.header(data)
    if manifest is not None:
        target = fw.verify(data, manifest)
        require(target > version or (data == app and manifest == old),
                "restore the identical baseline or install a newer signed pair")
    # Remove the tail of the previous local image when the next one is shorter.
    span = usb.pad(data)
    if previous is not None:
        fw.header(previous)
        span = span.ljust(len(usb.pad(previous)), b'\xff')
    changes = [(usb.META, usb.EMPTY), (usb.SLOTS[0], span)]
    if manifest is not None:
        changes.append((usb.META, usb.pad(manifest)))
    return changes


def load(folder):
    record = json.loads((folder / 'initial.json').read_text())
    snapshot = (folder / 'initial.flash-backup.bin').read_bytes()
    require(digest(snapshot) == record['sha256'], "private backup hash mismatch")
    original(snapshot)
    return record['unit'], snapshot


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--port', required=True)
    parser.add_argument('--idle', action='store_true', required=True,
                        help='I confirmed no unsaved play, pending handoff, update, trial or deferred restart')
    parser.add_argument('--session', type=Path, required=True, help='private directory outside Git')
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--capture', action='store_true', help='reset to loader and retain a twice-read backup')
    action.add_argument('--development', type=Path, help='local app binary, deliberately disables OTA')
    action.add_argument('--signed', type=Path, help='directory with signed app and manifest')
    parser.add_argument('--previous-development', type=Path, help='exact last local unsealed binary')
    parser.add_argument('--write-and-restart', action='store_true')
    args = parser.parse_args()
    folder = args.session.resolve()
    require(not folder.is_relative_to(fw.ROOT), "store backups outside the repository")
    if args.capture:
        require(not args.previous_development and not args.write_and_restart, "capture only")
        folder.mkdir(mode=0o700)
        dev = usb.connect(args.port)
        snapshot = usb.save_backup(dev, folder / 'initial.flash-backup.bin')
        original(snapshot)
        (folder / 'initial.json').write_text(json.dumps(dict(
            unit=bytes(dev.read_mac()).hex(), sha256=digest(snapshot))) + '\n')
        print("Backup complete. Unit remains in the loader.")
        return
    unit, snapshot = load(folder)
    previous = args.previous_development.read_bytes() if args.previous_development else None
    if args.signed:
        data, manifest, _ = fw.assets(args.signed)
    else:
        data, manifest = args.development.read_bytes(), None
    changes = plan(snapshot, data, manifest, previous)
    print("Signed baseline" if manifest else "Local unsealed development app, OTA disabled", digest(data))
    dev = usb.connect(args.port)
    require(bytes(dev.read_mac()).hex() == unit, "wrong unit")
    check_live(dev, snapshot, previous)
    for addr, blob in changes:
        print(f"Planned {addr:#08x} + {len(blob):#x}")
    if not args.write_and_restart:
        print("Checked only. Unit remains in the loader.")
        return
    usb.write_spans(dev, changes)
    print("All changed spans matched. Restarting once.", flush=True)
    dev.hard_reset()
    dev._port.close()


if __name__ == '__main__':
    main()
