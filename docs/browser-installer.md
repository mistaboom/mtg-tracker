# Browser factory installation

[Install MTG Tracker](https://mistaboom.github.io/mtg-tracker/install/) shows the current availability. Factory installation still needs physical verification.

This path initializes a Waveshare ESP32-S3-Touch-AMOLED-2.16 as a new board. It can replace a vendor demo or [restore a disposable development board](firmware-releases.md#return-a-disposable-development-board-to-signed-firmware) when all data can be lost. For an existing tracker with data to keep, use [Settings → Update](manual-updates.md) or the [backup, migration and recovery procedures](firmware-releases.md). The Python utility still requires its independent idle, backup, layout and readback checks.

## Browser choice and board identification

The [official ESP Web Tools guide](https://esphome.github.io/esp-web-tools/) documents Web Serial, chip-family selection, manifest-relative paths, first-install erase and optional Improv. We generate its JSON format. The page uses [Espressif’s esptool-js](https://github.com/espressif/esptool-js) directly for a mandatory erase, explicit consent, capacity checks, pinned downloads and accessible progress. It never probes Improv, asks for network credentials or waits for a Wi-Fi response. The tracker needs no router. The computer must be able to load the site and its files.

* Use desktop Chrome or Edge over HTTPS or loopback. Match the **full model** on the box or order and compare the [Waveshare front and rear photos](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16#onboard-resources). The two screen examples come from the current LVGL host renderer. Use the manufacturer photos to identify the hardware. An S3 chip, USB port name and 16 MB capacity cannot establish model or ownership.
* The native port chooser runs on a button press. Cancelling it or declining the separate erase confirmation leaves the port unopened. After consent, the page checks all downloads before connecting. Opening the port can reset the board. It checks for an unrestricted S3, no secure boot or flash encryption counter use, a running RAM loader and 16 MB flash before erase.
* If a port is missing, check data cable, permissions, other apps and the port that appears on reconnect. For forced download, [this model’s FAQ](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16/FAQ) says to power off completely and hold BOOT while powering on. Release it and select the port again. Waveshare labels BOOT, PWR and a user button. This procedure needs no separate RESET button.
* Keep power connected until all five flash checks pass. Fully power off, then restart with BOOT released. USB-only boards can be unplugged and reconnected. A battery may keep power on. Verification covers written bytes. Check the display and touch after boot.

## What gets written

The [release tool](../tools/fw_factory.py) revalidates the detached signature, embedded public key, project, board, version, app length and hash. It compares the app with the build, validates both ESP image envelopes, checks both SDK configurations and reconciles IDF’s flash arguments with the checksummed binary partition table and the USB layout contract. An unexpected layout, extra IDF flash file or conflicting header stops packaging.

ESP Web Tools recommends merging IDF images so boot header settings are applied. Here the tool requires already correct headers, including the effective ROM mode. For the tested build IDF selected DIO, 80 MHz and 16 MB. The browser keeps those bytes unchanged. After a full erase the following sparse writes have the same effect as the corresponding padded merge. Offsets shown are the validated current layout.

| Start | File | Purpose |
| --- | --- | --- |
| `0x000000` | `bootloader.bin` | Rollback-enabled IDF bootloader |
| `0x008000` | `partition-table.bin` | Exact binary table |
| `0x010000` | `tracker.bin` | Entire signed OTA app, byte for byte, in ota_0 |
| `0xfa0000` | `ota_data_initial.bin` | Both OTA selection sectors erased, 8 KiB of FF |
| `0xfa2000` | `tracker.manifest` | Exact 144-byte signed binary at the start of metadata sector 0 |

Everything else starts erased, including the remainder of that sector, the other seal, ota_1, settings and diagnostics. Omitting the whole-chip erase can leave stale state. With no factory partition and both selection records erased, [IDF 5.5.5](https://github.com/espressif/esp-idf/blob/v5.5.5/components/bootloader_support/src/bootloader_utility.c) tries ota_0 and records sequence 1 as VALID on successful image load. There is no previous image to roll back to on this first boot.

**Do not flash `manifest.json`.** It describes paths, sizes, addresses and SHA-256 digests for the browser. The binary `tracker.manifest` authenticates only the application and its identity. Keep the original build and its hashes in a trusted archive. Factory verification reconstructs every file from those inputs, including bootloader and table, and checks the exact file set and `SHA256SUMS`. The site pins the JSON digest, rejects redirects, checks each downloaded SHA-256 and writes those same buffers. It compares the stub’s on-device MD5 for each span with the expected bytes. MD5 here detects transfer errors. Trust in the initial bootloader, table and site depends on trusted release preparation and HTTPS hosting. An attacker controlling the site could replace the code and hashes together.

## Inspect an archived package locally

Run at the repository root in the ESP-IDF 5.5.5 Python environment. Use the [owner release workflow and archive recovery](production.md) for production. The following commands inspect the resulting files without rebuilding or signing. Set `B` to the archived build directory and `A` to the matching signed assets. Use a fresh directory for every output. No command below opens hardware or deploys anything.

For a local simulation with a matching embedded public key, run

```sh
source "$HOME/esp/esp-idf/export.sh"
python tools/build_installer.py preview --build "$B" --assets "$A" --out build/preview
python3 -m http.server 8765 --bind 127.0.0.1 --directory build/preview
```

Open [the preview](http://127.0.0.1:8765/). It checks real downloads and simulates the port and device. It contains no USB driver. Never publish this directory or a fixture package. For a standalone test package add `--fixture` to each factory, verification and replay command below.

Fetch the pinned, self-contained JavaScript module once on a connected preparation machine. The Pages builder independently requires its exact SHA-256. No CDN or package manager is used by visitors.

```sh
mkdir -p build
JS="$PWD/build/esptool-js-0.7.1.js"
curl -fLsS https://registry.npmjs.org/esptool-js/-/esptool-js-0.7.1.tgz -o build/esptool-js.tgz
tar -xOzf build/esptool-js.tgz package/bundle.js > "$JS"
echo "d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456  $JS" | sha256sum -c -
```

Use the approved fleet public key and its matching build. The live builder rejects the original trial public key by fingerprint. Independently check the intended fleet fingerprint before release. The archive checks below use the public key. Set `V` to the embedded decimal version.

```sh
Q="$PWD/build/factory-$V"
S="$PWD/build/pages-$V"
python tools/fw_release.py factory --build "$B" --assets "$A" --out "$Q"
python tools/fw_release.py verify-factory --build "$B" --assets "$A" --out "$Q"
python tests/host/check_factory.py --build "$B" --assets "$A" --out "$Q"
python tools/build_installer.py pages --build "$B" --assets "$A" --bundle "$JS" --out "$S"
diff -r "$Q" "$S/releases/$V"
(cd "$S" && sha256sum -c SITE-SHA256SUMS)
```

The site builder generates and verifies the same package itself. The raw output is an intermediate directory. The publisher adds release status, public help links and notices before it recalculates the site checksums.

## GitHub Pages

The [project README](../README.md) links to [Install MTG Tracker](https://mistaboom.github.io/mtg-tracker/install/). GitHub Pages serves the root of the separate `gh-pages` branch of this project with HTTPS and `.nojekyll`. The [distribution helper](../tools/distribution.py) selects the public files explicitly. Keep source checkouts, private archives, backups, debug files and simulations out of this branch.

* The historical validation prerelease lives under `validation/`. An explicit GitHub check follows the stable Latest release, which excludes prereleases.
* A regular release lives at `versions/N/`. Keep each directory, including its scripts and images, available to older browser sessions. Never replace a numbered package.
* The publisher checks versioned files from the deployed origin in Chromium and verifies anonymous release downloads before changing `install/`. It then tests that entry point too. A failed deployment must resume with the same archived bytes.

A successful browser fetch and a simulated flash cannot establish hardware readiness. On an authorized disposable new board, verify the physical port chooser, cancellation, consent, erase, all five writes and a full restart. Check the display, touch, expected version, verified slot 0, ordinary second boot and update readiness. Track these results separately from Wi-Fi and migration tests.
