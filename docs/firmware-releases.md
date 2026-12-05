# Signed firmware, HTTPS distribution and USB provisioning

For everyday updates, hold KEY3, open **Settings → Update** on each receiving tracker and review the version and source. Only **Download** authorizes transfer. A compatible paired member can answer without a router. See [manual updates](manual-updates.md) for checks, approval and restart choices.

**Keep saved data.** A working tracker with the current layout and readable settings needs no clean install for ordinary updates. The [shared settings format](shared-preferences.md#formats-migration-and-trust) changes on save. Older readers cannot load the rewritten record. Update all members before relying on nearby exchanges. For a legacy partition layout or an interrupted installation, use the protected USB procedures below. The browser factory installer erases the whole chip.

## Return a disposable development board to signed firmware

An unsigned development build can display its running version while reporting `verified=0`. Without a matching trusted image and manifest it cannot check, install or forward wireless updates. Changing networks cannot fix a missing signature.

If **all data on the development board is disposable**, reset it to a clean signed baseline with the [current stable factory installer](https://mistaboom.github.io/mtg-tracker/install/). Use desktop Chrome or Edge, a USB data cable and the exact Waveshare model. Verify the intended release and port. Treat the board as new and confirm the full erase. Wait for verification of all five parts, including the matching binary manifest. Fully power-cycle with BOOT released. Check the expected running version and `slot=ota_0 verified=1` in the boot log. Configure the clean tracker again. Installing only the application leaves out its signature.

If any data must survive, follow the applicable protected procedure. A qualifying [development helper session](development-usb.md) has its own signed restore. Never erase a tracker to make it qualify.

## Protected USB procedures

Use the ESP-IDF 5.5.5 environment from the [board guide](../WAVESHARE.md). The commands below start at the project root. Building, signing and running host tests never open a serial port. Only the explicit USB commands below contact a tracker. Do **not** use generic `idf.py flash`, `app-flash`, merged images or whole-chip erase for this workflow. They can reset boot selection, omit the signed metadata or destroy saved data.

Wi-Fi builds can read legacy settings. Once private settings are saved, older binaries cannot read the wrapped membership record. Confirm the new build before configuring Wi-Fi or creating a trusted group. Read the [Wi-Fi trust and storage limits](wifi-pairing.md#trust-and-storage-limits) before testing rollback. Raw flash backups can contain network credentials and trust material. Protect them accordingly.

For repeated local app tests on a dedicated board still running its initial signed baseline, see [USB development and signed restore](development-usb.md). Check eligibility before connecting.

## Trust and release assets

The project already has a persistent P-256 signing identity. The repository contains [only its public key](../main/fw_public.pem). Verify its SHA-256 fingerprint over DER SubjectPublicKeyInfo against an independently trusted record.

```sh
openssl pkey -pubin -in main/fw_public.pem -outform DER | openssl dgst -sha256
```

Keep the private key on the protected signer, with an encrypted recovery copy stored separately. Test recovery by deriving the public fingerprint. Keep signing material out of Git, build directories, logs, release archives, pull requests and devices. Test tools use temporary keys. Never distribute a trial-key image or generate a replacement production key for a new version. Existing trackers need the same signer unless they undergo an explicit trust migration.

Application authentication assumes trusted USB provisioning, an intact running application and persistent NVS. This layout does not enable ESP Secure Boot or flash encryption. A person with physical access can replace the trust root or restore old state.

Use the [owner release workflow](production.md) for publication and recovery. It reserves an increasing positive decimal uint32 version, records the reviewed source revision and builds once with the pinned toolchain. The encrypted archive on `firmware-vault` preserves the exact signed pair, factory inputs, checksums, configuration, ELF, map, source revision and test evidence. Keep decrypted archives private. Resume interrupted publication from those same bytes.

To verify an existing signed pair locally, set `A` to its directory and run

```sh
source "$HOME/esp/esp-idf/export.sh"
python tools/fw_release.py verify --assets "$A"
```

The fresh SDK configuration picks up rollback and certificate checks from `sdkconfig.defaults`. For an existing ignored local configuration, enable `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, review the [HTTPS settings](#public-https-releases) and rebuild both bootloader and application. The signing tool checks both configurations, the embedded public PEM, the ESP32-S3 image checksum, exact endpoint, appended hash, app descriptor and slot fit. Verification prints the free bytes in each slot. Signing is detached, so there is no signature trailer to trim or guess. The public release pair is exactly

* `tracker.bin`, the complete IDF application including its normal appended image hash.
* `tracker.manifest`, exactly 144 bytes. Integers in the header are little-endian. ASCII identifiers occupy their full field with zero padding.

| Byte offset | Length | Field |
| --- | ---: | --- |
| 0 | 4 | ASCII `MTG1` |
| 4 | 4 | Release, equal to the canonical decimal application version |
| 8 | 4 | Exact binary length |
| 12 | 12 | Board `ws-s3-216` |
| 24 | 24 | Project `lvgl_demo_v9` |
| 48 | 32 | SHA-256 of all binary bytes |
| 80 | 64 | ECDSA P-256 over SHA-256 of bytes 0–79, unsigned big-endian 32-byte r then s |

### Factory release from the same build

Retain the complete IDF build, including `flasher_args.json`, both generated SDK configurations and `ota_data_initial.bin`. Use the [factory packaging and Pages commands](browser-installer.md) with that build and its exact signed pair. The browser reads `manifest.json` to locate five files. The tracker reads the binary `tracker.manifest` in its slot’s metadata sector. Only the original two OTA files travel between peers.

### Public HTTPS releases

The tracker reads [public releases](https://github.com/mistaboom/mtg-tracker/releases) anonymously. Keep publishing credentials off devices. Use a fresh SDK configuration with the [Wi-Fi settings](wifi-pairing.md#build-and-verification-notes), rollback, the full IDF certificate bundle and certificate validity checks enabled.

1. Each signed version `N` has one immutable tag `vN`, with no padding or suffix. Its update files are exactly `tracker.manifest` and `tracker.bin`. Checksums and distribution notices accompany them. The [browser installer](browser-installer.md#github-pages) uses the same two files alongside its factory-only parts.
2. The original rollout established Wi-Fi association, a DHCP lease and a certificate-verified response on a tracker before the first stable release. The historical validation release remains a prerelease. See the [radio checks](wifi-radio.md) when changing network behavior. Record physical factory testing separately.
3. Publish each new stable version as a complete regular release marked **Latest**. Verify the anonymous redirect chain and hashes. Supersede mistakes with a higher signed number. Moving Latest backward cannot downgrade a tracker or clear its failed-version floor.

The tracker asks GitHub for `/releases/latest` once per check. GitHub selects the published stable release. The tracker accepts only the exact repository's `/releases/tag/vN` destination and verifies the manifest even for a current release. An offer must exceed the running, accepted and failed versions. Both asset requests use `/releases/download/vN/`, even if Latest moves. A tag mismatch, missing asset or bad response abandons that attempt. The downloader never scrapes HTML, lists tags, submits credentials or follows an asset redirect back to Latest.

Each connection uses HTTPS on port 443 with hostname and certificate date checks and the full IDF trust bundle. Each asset may follow up to three redirects to exactly `release-assets.githubusercontent.com`, `objects.githubusercontent.com` or `github-releases.githubusercontent.com`. A new CDN host requires review. Never log redirect URLs, which can contain temporary signed queries. The clock needs an SNTP sample from this boot less than 24 hours old and a plausible UTC date. Allow DNS and UDP 123 to `time.cloudflare.com`. The HTTPS worker stops the time poller when the job ends. It can reuse a still-fresh sample. Group clocks never authorize TLS. SNTP checks reply source and request timestamp but does not authenticate time. The embedded P-256 key independently authenticates release content.

The [Wi-Fi owner](wifi-radio.md) must report the selected profile online. The [manual update service](manual-updates.md) checks GitHub alongside available nearby members on explicit request. It has no periodic schedule. Each operation allows up to 30 seconds for time. TLS operations have ten-second deadlines, DNS has its own retry limit and the worker checks an overall deadline between operations. A blocked call can finish after that deadline.

The worker compares signed metadata from both sources before offering a download. After approval, HTTPS fetches the pinned tag's manifest again. The signed identity and eligibility must still match before opening a writer or requesting the application. Responses need an exact Content-Length or a complete chunked body. The final batch stays in RAM until framing and length agree. A failed transfer needs a new manual check. The guarded restart prompt, deferred power-on, trial checks and rollback apply to every source. Only a verified running image can travel onward. See the [HTTPS fixture](../tests/host/https_fixture.py) and [diagnostics decoder](../tools/read_diagnostics.py).

## Verified layout contract

Offsets are inclusive and hexadecimal. The legacy 8 MiB factory range becomes two equal 4,194,304-byte slots. Both manifests occupy separate erase sectors in previously unallocated space. Each starts at its sector boundary. Bytes beyond the manifest or signed image length are excluded from the peer stream.

| Region | Start | End | USB baseline behavior |
| --- | --- | --- | --- |
| Bootloader allowance | 000000 | 007fff | Replace required sectors |
| Partition table | 008000 | 008fff | Replace last |
| NVS | 009000 | 00efff | Preserve |
| PHY | 00f000 | 00ffff | Preserve |
| ota_0 | 010000 | 40ffff | Write baseline application |
| ota_1 | 410000 | 80ffff | Leave unselected |
| SPIFFS storage | 810000 | f0ffff | Preserve |
| Gap | f10000 | f1ffff | Preserve |
| Crash dumps | f20000 | f5ffff | Preserve |
| Diagnostics | f60000 | f9ffff | Preserve |
| IDF otadata | fa0000 | fa1fff | Require erased, initialized by bootloader |
| fw_meta | fa2000 | fa3fff | Require erased, seal slot 0 at fa2000. Slot 1 uses fa3000 |
| Remaining space | fa4000 | ffffff | Preserve |

## One-time legacy USB baseline

1. Finish the game and resolve all counter handoffs on both ends. Confirm no uncertain transfer, pending update or unsaved state. Close monitors. Identify the intended Waveshare ESP32-S3-Touch-AMOLED-2.16 and its current USB port. Keep stable power throughout. Entering download mode resets the unit even for inspection.
2. Use an unused backup filename for each invocation. Keep private backups off Git. The helper requires ESP-IDF's esptool 4.x, the plain 16 MiB S3 and the exact known factory table with matching checksum. It reads the full chip twice, saves and checks the backup, prints its SHA-256, and refuses occupied new metadata sectors. It checks the matching signed baseline, build, bootloader and new table. If any check fails, investigate the difference before migration.
3. Inspect the planned writes by omitting `--write`. When ready, use the second command. The `--idle` flag records the operator's check in step 1. The tool cannot see the live game in download mode.

```sh
# Supply the verified port and the privately archived baseline directory.
: "${PORT:?set PORT}" "${BASELINE:?set BASELINE}"
mkdir -p -m 700 "$HOME/tracker-backups"
P="$HOME/tracker-backups/unit1"
python tools/fw_usb.py baseline --port "$PORT" --idle --build "$BASELINE/build" \
  --assets "$BASELINE/assets" --backup "$P-check.flash-backup.bin"
python tools/fw_usb.py baseline --port "$PORT" --idle --build "$BASELINE/build" \
  --assets "$BASELINE/assets" --backup "$P-before.flash-backup.bin" --write
```

4. Each programmed span is sector aligned and read back. A final full-chip comparison checks unchanged bytes too. After success power cycle without BOOT. Confirm the log reports `slot=ota_0 verified=1` and the expected running version. Check the group and controls. IDF creates a valid slot-0 boot record from erased otadata. This first migration has no older OTA fallback. Later updates keep the running slot available.
5. If the baseline loses power midway, retain the verified backup and the exact original build and signed assets. Re-enter the downloader on the same offline unit. Verify the original backup against its recorded SHA-256. Repeat the write command with a new `--backup` path and add `--resume-from "$P-before.flash-backup.bin"`. This replays the migration only when every byte outside its planned writes still matches the original. If any other region changed, stop and reconcile the device and backup before recovery. Never restore stale game or transfer state over later activity.

## Seed one provisioned tracker over USB

1. Select an already signed, approved higher release under the same key. USB seeding is a separate operation from testing the online downloader. Never use a USB seed as evidence of an online update. Confirm the chosen tracker is idle with no pending or deferred update, and record the current **verified** slot and highest failed release from its boot log. Use a release above both running and failed versions. Set `--running 0` for ota_0 or `--running 1` for ota_1.
2. Inspect as above by omitting `--write` and using a separate backup filename, or run the explicit seed command when ready.

```sh
: "${SEED:?set SEED to the privately archived higher release directory}"
python tools/fw_usb.py seed --port "$PORT" --idle --running 0 \
  --assets "$SEED/assets" --backup "$P-seed.flash-backup.bin" --write
```

3. The tool verifies the current map, confirmed boot selection, running signature and increasing version. It clears only the inactive seal, writes and checks the inactive image, then writes its manifest last. Boot selection stays untouched. An interrupted seed can be repeated with a fresh backup while the old slot remains confirmed.
4. Power cycle. The old firmware validates the seed with the shared installer. Pick **Restart now** when safe or **Next power-on**. Confirm the new slot, release and `verified=1` after self-test. For offline distribution, pair compatible trackers in the same group. On each receiver, open **Settings → Update**, check the nearby result and approve **Download**. Once a recipient boots and confirms the new version it can answer another check, even after the original sender leaves. Legacy factory firmware needs its own USB baseline first.

The software tests use temporary signing keys, synthetic ESP envelopes and memory-backed flash. They cover malformed releases, rejected layouts, interrupted migration, preserved regions, pending boot refusal and seeding in both directions. USB timing, real erase behavior and boot transitions require hardware validation.
