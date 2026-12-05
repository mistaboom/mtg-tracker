#!/usr/bin/env python3
"""Read an offline copy of the tracker's flash diagnostics ring."""

import argparse
from pathlib import Path
import struct
import sys
import zlib


SLOT = struct.Struct("<4sI52sI")
EVENT = struct.Struct("<BBBBIIIIIHH24s")
MASK = 0xffffffff
PAGES = ("unknown", "Play", "Dice", "Settings", "Reset", "Base", "Keyboard",
         "Number picker", "Marker detail", "Transfers")
RESETS = ("unknown", "power-on", "external pin", "software", "panic", "interrupt watchdog",
          "task watchdog", "watchdog", "deep sleep wake", "brownout", "SDIO", "USB", "JTAG",
          "eFuse error", "power glitch", "CPU lockup")
KINDS = ("unknown", "boot", "power", "page", "down", "up", "side", "confirmed tracker reset",
         "heartbeat", "touch error", "touch canceled", "firmware running", "firmware ready",
         "firmware deferred", "firmware trial", "firmware failed", "firmware progress",
         "firmware source")
SOURCES = ("unknown", "https", "peer", "usb-or-recovered-seal")
UPDATE_STATES = ("unknown", "check", "empty", "current", "clock", "network", "protocol",
                 "rejected", "busy", "cancelled", "start", "staged")


def records(image):
    valid = []
    damaged = 0
    for offset in range(0, len(image), SLOT.size):
        slot = image[offset:offset + SLOT.size]
        if slot == b"\xff" * SLOT.size:
            continue
        if len(slot) != SLOT.size:
            problem = "partial slot"
        else:
            magic, sequence, payload, crc = SLOT.unpack(slot)
            if magic != b"MTG1":
                problem = "bad magic"
            elif zlib.crc32(slot[:-4]) != crc:
                problem = "CRC mismatch"
            else:
                valid.append((sequence, payload))
                continue
        print(f"Skipping partition offset 0x{offset:05x} ({problem})", file=sys.stderr)
        damaged += 1
    print(f"{len(valid)} valid records, {damaged} damaged slots", file=sys.stderr)
    if valid:
        # The live ring spans less than half the uint32 range. Measure signed
        # distance from any surviving record, even across ffffffff -> 0.
        origin = valid[0][0]
        valid.sort(key=lambda item: (item[0] - origin + 0x80000000) & MASK)
    return valid


def power_summary(data, previous_marker):
    flags = data[0]

    def value(bit, start, size=1):
        return data[start:start + size].hex(" ") if flags & bit else "?"

    before = value(32, 10)
    after = value(32, 11) if data[11] != 0xff else "?"
    evidence = "continuity unknown"
    if previous_marker and flags & 32:
        if data[10] == 0xa7:
            evidence = "PMIC marker retained"
        elif data[10] == 0:
            evidence = "PMIC marker cleared (possible power loss or reset)"
        else:
            evidence = "PMIC marker changed (continuity unknown)"
    marker = "confirmed" if flags & 64 else "unconfirmed"
    rtc = value(128, 13, 7)
    if flags & 128:
        rtc += " (oscillator stop flagged)" if data[13] & 128 else " (stop flag clear)"
    return (f"{evidence}, scratch={before}->{after} ({marker}), flags={flags:02x}, "
            f"PMIC={value(1, 1)}, status={value(2, 2, 2)}, on/off={value(4, 4, 2)}, "
            f"IRQ={value(8, 6, 3)}, limit={value(16, 9)}, "
            f"PCF control1={value(128, 12)}, RTC[04-0a]={rtc}")


def describe(kind, detail, data):
    if kind == 1:
        reason = RESETS[detail] if detail < len(RESETS) else "unknown"
        if detail == 128:
            reason = "clock glitch"
        return f"{reason} ({detail}), ROM=0x{data[0]:02x}, ELF={data[1:9].hex()}"
    if kind in (4, 5):
        x, y = struct.unpack_from("<HH", data)
        return f"x={x} y={y}"
    if kind == 6:
        return {1: "press", 2: "hold"}.get(detail, f"detail={detail}")
    if 11 <= kind <= 16:
        value, = struct.unpack_from("<I", data)
        return f"{value}%" if kind == 16 else f"release={value}"
    if kind == 17:
        source = SOURCES[detail] if detail < len(SOURCES) else "unknown"
        status = UPDATE_STATES[data[0]] if data[0] < len(UPDATE_STATES) else "unknown"
        # Older records use the same event numbers. Describe the phase
        # without inferring consent or activation from a single record.
        phase = {"check": " (metadata)", "start": " (transfer)", "staged": " (saved image)"}
        return f"source={source} status={status}{phase.get(status, '')}"
    if kind == 9:
        error, = struct.unpack_from("<i", data)
        return f"esp_err={error} (0x{error & MASK:x})"
    return f"detail={detail}" if detail else ""


def decode(image):
    previous = None
    marker = False
    awaiting_power = False
    for sequence, payload in records(image):
        if previous is not None and sequence != ((previous + 1) & MASK):
            print(f"  Sequence discontinuity between {previous} and {sequence}")
            marker = False
        previous = sequence
        version, kind, page, detail, uptime, idle, free, minimum, largest, stack, dropped, data = EVENT.unpack(payload)
        if version != 1 or not 0 < kind < len(KINDS):
            print(f"{sequence:10} unsupported version={version} kind={kind}")
            marker = False
            continue
        if kind == 1:
            # A boot without a saved power sample could still have rewritten the marker.
            if awaiting_power:
                marker = False
            awaiting_power = True
        if kind == 2:
            summary = power_summary(data, marker)
            marker = bool(data[0] & 64)
            awaiting_power = False
        else:
            summary = describe(kind, detail, data)
        screen = PAGES[page] if page < len(PAGES) else f"page {page}"
        print(f"{sequence:10} up={uptime}ms idle={idle}ms [{screen}] {KINDS[kind]} {summary}"
              f"  heap={free} min={minimum} largest={largest} stack_min={stack} dropped={dropped}")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""Reading flash restarts the tracker. Capture the partition with
  esptool.py --port /dev/ttyACM0 read_flash 0xf60000 0x40000 diagnostics.bin
  python3 tools/read_diagnostics.py diagnostics.bin

Records run oldest to newest. Idle time measures the gap since the preceding
input or boot. Internal heap and producing-task stack figures use bytes.
Dropped events accumulate per boot. Keep touch coordinates private.
On manual-update firmware, a check reads metadata. Download authorizes the
transfer. A staged image still needs activation. Older records cannot prove
approval. Power registers are hexadecimal.
Latched power events may predate the latest restart.
A retained PMIC marker can survive an MCU restart or a brief voltage dip.
An oscillator stop flag makes the RTC time unreliable.""")
    parser.add_argument("image", type=Path, help="raw diagnostics partition file")
    args = parser.parse_args()
    try:
        image = args.image.read_bytes()
    except OSError as error:
        parser.error(str(error))
    if len(image) != 0x40000:
        print(f"Expected 262144 bytes, received {len(image)}. Decoding available slots.", file=sys.stderr)
    decode(image)


if __name__ == "__main__":
    main()
