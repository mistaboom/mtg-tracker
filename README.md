# MTG Tracker

Track counters, creature stats and abilities on a standalone Waveshare touchscreen. Nearby trackers can share signed firmware updates without a Wi-Fi network.

<img src="installer/tracker.png" width="220" alt="Tracker screen with Name, Abilities and Power / Toughness"> <img src="installer/d8.png" width="220" alt="The d8 screen showing a roll of eight">

## Install on a new board

[Install MTG Tracker](https://mistaboom.github.io/mtg-tracker/install/)

**Factory installation still needs a real board test.** The installer page shows what is available. Use a build marked **Validation** only if you are testing on a disposable new board.

**The installer erases everything**, including the vendor demo, saved games and settings. Already playing on this tracker? Use [wireless updates or migration](#already-using-a-tracker).

1. Match the full model **Waveshare ESP32-S3-Touch-AMOLED-2.16** with your order and [Waveshare’s board photos](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16#onboard-resources). The browser cannot identify the exact board.
2. Connect the new board with a USB-C **data** cable. Open the installer in desktop Chrome or Edge. No GitHub account or manual firmware download is needed.
3. Choose the board’s port. Confirm the erase only if you can discard everything on it. Leave it connected until all five files verify.
4. Fully power off and restart with BOOT released. Check the display and touch controls. A battery can keep the board powered after you unplug USB.

## Play with or without Wi-Fi

Play starts offline. Hold KEY3 for **Settings → Wi-Fi → Find network** if you want to use a visible 2.4 GHz network. Pick the intended channel and access point when names repeat. Enter the password on the tracker. **Change password** starts a fresh entry. **Turn off Wi-Fi** skips router connections on this tracker and keeps group play available.

Use **Settings → Groups → Create** to start a table. On another tracker, choose **Join** and select that table. On a trusted member, open **Groups → Join**, check the request and enter the new tracker's eight-digit code to approve it. Approve only devices that may receive the group's network details and invite others. Once a trusted tracker gets an IP address, it shares its selected network privately. **Forget** removes this tracker's group access and restores any network it entered independently.

See [private sharing and older groups](docs/wifi-pairing.md) and [radio behavior and hardware verification](docs/wifi-radio.md).

## Buying the board and battery

USB powers the board during installation. For portable play, [order directly from Waveshare](https://www.waveshare.com/esp32-s3-touch-amoled-2.16.htm) with the battery included, or buy the board alone and supply a compatible battery separately.

[Waveshare specifies](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16#onboard-resources) a **3.7 V rechargeable lithium battery with a two-pin MX1.25 plug**. Many separate batteries come with a different plug. Check the dimensions and the positive and negative pin positions before connecting. If the plug differs, ask the supplier for a correctly wired pack or have a qualified technician replace the connector.

The exact supplied battery and maximum case dimensions are unconfirmed. Ask Waveshare before ordering a separate pack.

## Already using a tracker?

Trackers with online updates check [firmware releases](https://github.com/mistaboom/mtg-tracker/releases) for a newer signed stable version when connected. No GitHub account is needed. You can also receive an update offline from a member of your group. Check Settings for progress. Finish any counter handoff, then choose **Restart now** after the game or **Next power-on** to keep playing. Once the new version boots successfully, your tracker can share it with the group. For legacy devices, recovery or seeding a group, use the [backup and migration guide](docs/firmware-releases.md).

## Development

* [Board, source attribution and ESP-IDF build](WAVESHARE.md)
* [Signed releases and USB tools](docs/firmware-releases.md)
* [Build and test the browser installer](docs/browser-installer.md)
* [Project license](LICENSE)

### Publishing as the project owner

Push reviewed changes to `main` and check the [tests](https://github.com/mistaboom/mtg-tracker/actions). Pushes alone never publish firmware. After the first board connectivity check and initial stable release, open [Publish firmware](https://github.com/mistaboom/mtg-tracker-private/actions/workflows/release.yml) while signed in as the owner and choose **Run workflow** with the defaults. Or run this from any computer signed into the GitHub CLI.

```sh
gh workflow run release.yml -R mistaboom/mtg-tracker-private --ref main -f channel=publish
```

GitHub assigns the version, builds, signs and checks the downloads. Wait for the workflow to finish. Repeating the command for the same revision resumes its release. The release controls are private. Players only need the installer or the tracker's wireless update.

## Credits and distribution notices

This project adapts a [Waveshare example](WAVESHARE.md). The offline vocabulary draws on [Scryfall](https://scryfall.com/). See the [distribution notices and licenses](https://mistaboom.github.io/mtg-tracker/NOTICES.txt) for the firmware, fonts and browser installer.

MTG Tracker is free, unofficial fan content under the [Wizards Fan Content Policy](https://company.wizards.com/en/legal/fancontentpolicy). Wizards of the Coast does not sponsor, approve or endorse it. Some game terms and names belong to Wizards of the Coast. © Wizards of the Coast LLC.
