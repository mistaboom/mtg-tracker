# Local USB development before the first wireless update

For a disposable board outside this protected workflow, see [return to a clean signed factory installation](firmware-releases.md#return-a-disposable-development-board-to-signed-firmware). That separate path wipes the entire board.

Use [dev_usb.py](../tools/dev_usb.py) for short build and test cycles on a dedicated development tracker. It takes one verified backup per session and reads back each changed region after writing. A temporary build has no signed manifest. The stock firmware disables wireless updates and forwarding until you restore a signed pair. Keep development builds private. Use the [release workflow](production.md) for distribution.

**This replaces the running app in place.** Loss of power can leave the board unable to boot. Use it only on a tracker with its initial signed app confirmed in `ota_0`, no alternate boot record and an unused second manifest sector. If the tracker has already switched slots, received another version or still has the legacy partition map, use [normal updates, protected seeding or migration](firmware-releases.md). Never clear records to make the helper accept a board.

## Prepare one bench session

Identify the Waveshare ESP32-S3-Touch-AMOLED-2.16 and its exact serial port. Confirm permission to reset and write this unit. Finish play and transfers, check for unsaved data, pending updates, trial boots and deferred restarts. Record the confirmed running version, slot and highest failed version. Stop if any state is uncertain. Keep power stable. Even inspection enters the downloader and can reset the board.

Activate the [ESP-IDF 5.5.5 environment](../WAVESHARE.md#build-on-debian) with esptool 4.x. Build the local app with the project defaults, including development version 1 and the same embedded public key. Run the commands below from the repository root. Set these paths before starting.

| Variable | Value |
| --- | --- |
| `PORT` | Verified port for this board |
| `SESSION` | New, unused directory outside Git for this idle session |
| `BUILD` | Local ESP-IDF build directory |
| `SIGNED` | Private directory containing the verified original `tracker.bin` and `tracker.manifest` for restoration |

```sh
umask 077
: "${PORT:?}" "${SESSION:?}" "${BUILD:?}" "${SIGNED:?}"
python tools/fw_release.py verify --assets "$SIGNED"
python tools/dev_usb.py --port "$PORT" --idle --session "$SESSION" --capture
```

Stop on any failed check. Capture leaves the board in the loader. It reads all 16 MiB twice and records the verified backup digest and unit identity. Keep the session and logs private. Flash backups can contain passwords, group credentials and game state.

## Try a build

Keep a separate copy of each installed image. Rebuilding in the same output directory overwrites the file needed to identify the current app. The first inspection checks the board identity, layout, boot records, both manifest sectors and exact running image against the session. It displays planned spans and leaves the device in the loader.

```sh
cp "$BUILD/lvgl_demo_v9.bin" "$SESSION/app-1.bin"
python tools/dev_usb.py --port "$PORT" --idle --session "$SESSION" \
  --development "$SESSION/app-1.bin"
```

When the plan matches, add the explicit write flag. The helper repeats its checks, clears the active manifest, writes the first app, verifies the changed spans and restarts once. It leaves boot selection, the other slot and saved data outside the write plan. The running app can still modify saved data.

```sh
python tools/dev_usb.py --port "$PORT" --idle --session "$SESSION" \
  --development "$SESSION/app-1.bin" --write-and-restart
```

Check the actual boot and version. For another iteration, rebuild, use a fresh filename and identify the exact current development image. Omit `--write-and-restart` to inspect any plan first.

```sh
cp "$BUILD/lvgl_demo_v9.bin" "$SESSION/app-2.bin"
python tools/dev_usb.py --port "$PORT" --idle --session "$SESSION" \
  --previous-development "$SESSION/app-1.bin" --development "$SESSION/app-2.bin" --write-and-restart
```

## Restore signed firmware

Set `CURRENT` to the exact development binary now installed. Use the original signed pair or a newer authenticated release. Respect the recorded failed-version floor. This operation writes the manifest last and leaves the current saved data in place.

```sh
python tools/dev_usb.py --port "$PORT" --idle --session "$SESSION" \
  --previous-development "${CURRENT:?}" --signed "$SIGNED" --write-and-restart
```

Check the actual boot log for the intended version, `verified=1`, idle state and no pending candidate or handoff. End this session before returning the unit to play. Capture a fresh backup for any later eligible session.

If a write stops partway through, preserve the session, exact binaries and write log. Confirm the same device and compare a fresh private read with the verified backup and planned changes. Use the signed restore only if the exact previous development image and cleared active manifest still match. Otherwise stop and plan a same-unit repair that preserves later state. Never overwrite newer game or transfer data with an old full backup. The browser installer erases the entire board.
