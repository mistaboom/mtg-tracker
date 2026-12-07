# MTG Tracker

Track tokens, counters, power, toughness and abilities on a standalone Waveshare touchscreen. Roll dice, flip a coin or place the tracker on a paper card. Pair nearby trackers to share token shortcuts, transfer counters and pass along signed updates without a router.

<img src="installer/tracker.png" width="220" alt="Tracker screen with Name, Abilities and Power / Toughness"> <img src="installer/d8.png" width="220" alt="The d8 screen showing a roll of eight">

**Already playing on a tracker?** Go straight to [normal updates and recovery](#already-using-a-tracker). The browser installer wipes the board.

## What's new since v16

* **Watch startup progress.** Five mana symbols fill as the tracker verifies the installed firmware. The screen uses your saved theme and font and shows the version and battery level when available. Hold **KEY3** (the Settings button) while turning the tracker on to keep the completed screen visible. Release it to continue. Leave **BOOT** released. Normal startup has no extra delay, and unfinished transfers still take priority. Development builds display **DEV** in place of the release number.
* **Check your typing.** Tap **Show** in a Wi-Fi password editor to see what you typed. Drag a long password sideways to review it. Tap **Hide** to conceal it again. Each new entry starts hidden.
* **Turn off wireless without a flashing dialog.** Power stays open when this tracker can stop its radio quickly. Longer waits, errors and group decisions still get their own screen.

## Previously in v16

* **More room on a paper card.** Hide an empty Name section with a swipe. Once you choose a name, the swipe and drag shortcuts turn off. Power and toughness grow to fit the available space, and collapsed rows keep their text centered.
* **See where a bonus comes from.** In an expanded section, hold the pencil to preview the base or the stack to preview counters. The labels slide over the display and disappear without moving the controls. A quick tap still opens the editor.
* **Larger touch areas.** In full-screen number editors, tap or hold anywhere above or below the midpoint, including the title. Buttons keep their own actions. On the tracker, gestures stay inside their section.
* **Shut down one tracker or the whole table.** Hold PWR for three seconds. Release to turn off this tracker, tap Cancel to keep playing, or tap Shut Down All and let go. Paired trackers report progress and the sender shuts down last. Update each tracker to use group shutdown. A continuous ten-second hold forces the local tracker off.
* **Battery buying guide.** For portable play, choose Waveshare’s included 3.7 V, 1,000 mAh battery (model 103030). Charging settings and battery estimates are unchanged.

<img src="docs/screens/name-hidden.png" width="200" alt="Large 1/1 stats with Name hidden"> <img src="docs/screens/ability-base-flag.png" width="200" alt="Holding Base highlights printed Flying and Haste and dims counters"> <img src="docs/screens/shutdown-choose.png" width="200" alt="Group shutdown choices after holding PWR">

## Buying the board and battery

Check the full model **Waveshare ESP32-S3-Touch-AMOLED-2.16** against your order and [the board photos](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16#onboard-resources). Look for the 2.16-inch rounded square touchscreen and 16 MB flash. A similar name or a matching USB port cannot identify the model.

USB powers the board during installation and play. **For portable play, select Included under 3.7V Lithium Batt** on the [Waveshare order page](https://www.waveshare.com/product/esp32-s3-touch-amoled-2.16.htm).

Waveshare specified **model 103030**, a **3.7 V, 1,000 mAh** rechargeable lithium pack with a **two-pin MX1.25 plug** and **50 mm leads**. This is the recommended pack. We haven't measured its runtime yet.

Buying separately? Check the case fit, connector polarity, protection and charging limits with the supplier. Packs with the same plug can have opposite wiring. See the [board connections](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16#onboard-resources) and [battery guide](docs/battery.md).

**Five mint bars with a bolt** mean the estimate is between 81% and 100% and charging is still active. **Five mint bars without the bolt** mean the charger reports completion. On battery power the icon normally stays hidden until charge runs low.

## Install on a new board

**Factory installation erases everything**, including the Waveshare demo, games, group membership and settings. There is no undo. This path still needs a complete test on a physical new board. If the page says **Validation**, use it only for testing on a board you can erase.

1. Use an internet-connected computer with **desktop Chrome or Edge**. The installer needs Web Serial. If the page says it is unavailable, switch browsers or check serial permissions. You need no account or separate firmware download.
2. Connect just the new board with a **USB-C data cable**. A charge-only cable can light the screen without carrying data. Open [Install MTG Tracker](https://mistaboom.github.io/mtg-tracker/install/) and follow the version link if one appears.
3. Choose the USB port and click **Connect**. If unsure, cancel. Compare the list with the new board unplugged and plugged in. Its entry may say Espressif, USB JTAG/serial or COM. You can still cancel at the separate erase prompt.
4. Check the model and the erase warning before ticking the box and choosing **Erase and install**. Leave the cable connected until the page confirms all five parts verified.
5. For the first boot, fully turn the board off and back on with **BOOT released**. Reconnect USB if that is its only power source. A battery can keep it on. Look for the tracker screen, try the touch controls and open Settings. You can play immediately without joining a network.

### If the new board will not start

Close other tabs or apps using the port and try a known data cable directly in another USB socket. If writing stopped, the board may be partly erased. Retry only on that expendable board. For forced download, [Waveshare’s instructions](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-2.16/FAQ) say to power off completely, hold **BOOT** while powering on, then release it. Choose the port again. Its name may change. After verification, fully restart with BOOT released.

## Play with or without Wi-Fi

On battery, press the middle **PWR** button briefly to start. Hold it to shut down. A full-screen bar appears after one second and fills at three seconds. Release early to cancel. Once the bar fills, release to turn off this tracker, or tap **Cancel** and let go to keep playing.

**Shut Down All** appears only in a paired group with wireless on. Finish transfers and updates and check that everyone is done playing. Tap it while holding PWR, then let go. [Group shutdown](docs/power.md#turning-off-a-group) starts on tap. Other trackers can power off without another prompt. You can follow progress, retry missing devices or cancel to keep this tracker on. Your group and wireless settings stay saved.

Powering off can discard unsaved play. A continuous **ten-second emergency hold** forces this board off and bypasses normal checks. Connecting USB can turn it back on.

Press the programmable side button **KEY3** briefly to open the current screen’s shortcut menu. Press again to close it. Hold for about a second to open **Settings**.

| Screen | Menu | Actions |
| --- | --- | --- |
| Tracker | **Quick Token** | Reuse a configuration or reset this tracker. |
| Dice | **Quick Roll** | Tap Coin or a die for an instant result. The roll number advances even when the result repeats. Back shows the same result in the animated tray. |
| Transfers | **Quick Transfer** | Select all +1/+1 counters, select all counters, or clear the selection. Review before tapping **Send**. The receiving player still chooses **Receive**. |

Swipe left from Tracker for Dice. Swipe right for Transfers when grouped. The Transfers page stays available when a group temporarily turns wireless off.

### Track a paper card

Hide Name to give Abilities and Power / Toughness more room. The tracker remembers this choice locally across restarts for the current creature. Its name, quantity, stats, abilities and counters stay intact.

* **With Name blank**, expand Power / Toughness, swipe up from either lower section and lift inside Name. You can also expand Name, hold the pencil, then drag it left and release over the ×. Let go early to cancel.
* **With a creature named**, neither gesture hides Name, and holding the pencil shows no ×. Expand Name and tap the pencil to rename the creature. To hide the section deliberately, choose **None** on the first keyboard page. This also works when Name is blank.
* **To bring Name back**, open **Quick Token → Show Name**. Resetting or choosing a token also brings it back. A noncreature such as Treasure keeps its quantity screen.

### Inspect and edit abilities and stats

Expand a section to see both buttons. The pencil edits **Base** and the stack edits **Counter**. Only counters are eligible for transfer. Tap to edit, or hold for a quarter of a second to preview. A preview finishes opening even if you lift your finger, then stays visible for about a second after release. You can tap the open label to edit. Collapsed sections keep their usual shortcuts.

* In **Abilities**, hold either button to highlight the matching entries. Tap **Base** to add a printed ability. Tap **Counter** or open space in the expanded section to add a counter. The collapsed summary lists Flying once even if it comes from both sources. It keeps counts for effects like Prowess ×2 and Shield ×3. For Ward, enter the mana amount or choose **No number**. Ward 3 and Ward 4 stay separate. Expand the section to see every quantity and the stack symbol beside counters. If a name can be either, tap its entry and choose **Make ability** or **Make counter**, then save.
* In **Power / Toughness**, the large numbers show the total. Hold either button to see its contribution, even for a 0/0 base. Tap either button to edit that pair with **Save** and **Cancel**.
* For immediate changes, tap the upper or lower half of the main stats area to raise or lower both stats together. Swipe vertically on the power or toughness side to change just that stat. Hold a tap or pause at the end of a swipe to repeat in tens.

### Reuse a token

Quick Token remembers printed stats and abilities. For example, set a Merfolk's base stats to 1/1 and add Hexproof with the pencil. Even after five +1/+1 counters, its shortcut creates one 1/1 Merfolk with Hexproof. Treasure, Food and Experience also start at one. Choosing a shortcut on a populated tracker asks before replacing it.

Named configurations appear as you edit them, including on nearby paired trackers. Copies are independent. Resetting or replacing a named tracker saves its base configuration. The scrolling menu shows active configurations first when they have no matching saved entry. It keeps the ten most recently used distinct saved entries across restarts. Ability order, quantities of tokens and attached counters do not create extra versions. Saved entries travel with the tracker and synchronize with its current group. Clear history before joining a different table if you want to start fresh.

### Manage stored data

Open **Settings → Storage** and confirm the action you want.

* **Clear Quick Token history** clears saved shortcuts across the group as trackers reconnect. Active configurations remain available.
* **Reset preferences** restores appearance and power defaults using normal group sharing.
* **Clear Wi-Fi networks** removes saved networks on this tracker. A group can still share a new network.
* **Forget group** leaves the group and retains an independently saved network.
* **Factory reset** clears this tracker's game, history, preferences, group and Wi-Fi data and restarts it. It keeps the installed firmware, update records and diagnostics. Finish transfers and updates first.

### Settings and connectivity

Swipe up in Settings to find the lower rows. Older releases may lack **Power** or **Update**. See the [earlier power and update changes](docs/power-and-update-changes.md) if you're upgrading from v12.

In **Brightness**, **Theme**, **Font** and **Power**, **Back** returns without changing anything. **Save** stays disabled until a selection differs from the saved settings. Then **Cancel** discards the changes and **Save** keeps them.

Open **Font** to preview the lettering and digits, choose a [typeface](assets/fonts/README.md) and tap **Save**. Metamorphous is the default. The vertical Coin and dice labels follow your font. The markings on the pieces keep their original lettering.

With compatible group members, each saved setting travels independently, including Font, Theme and Brightness. A tracker keeps the original edit time and writer when it relays a change. When clocks cannot establish the order, members use a consistent tie-break. See [shared preferences and upgrade compatibility](docs/shared-preferences.md).

In full-screen number editors, tap anywhere in the upper half to increase or the lower half to decrease. Hold to repeat. The split stays at the center of the screen, even with extra buttons. Titles and gaps between buttons count as open space. A gesture stays with the control where it started. On the tracker itself, each section keeps its own touch area.

To change an existing counter or ability, tap its name. To delete the entry, lower the quantity to zero and tap **Remove**.

* **Play offline.** Counters and dice work without a router. Choose **Wi-Fi → Disconnect** to skip router connections and keep nearby group play. Choose **Resume Wi-Fi** to reconnect.
* **Choose a visible network.** Open **Wi-Fi → Find network**. Pick a 2.4 GHz network. If names repeat, check the channel and access point. Enter the password on the tracker and tap **Connect**.
* **Join a hidden network.** Open **Wi-Fi → Hidden network** even if the scan is empty. Type the exact name, including capitals and spaces. Tap **Next**, enter the password and tap **Connect**. Use 2.4 GHz WPA2 Personal. The name can contain up to 32 printable English keyboard characters. The older validation build 8 lacks this option. If the button is missing, see [normal updates](#already-using-a-tracker).
* **Check the connection.** Wait for an IP address and channel on the Wi-Fi screen. If needed, choose **Change password** or enter the name again. Networks with a web sign-in or enterprise login are unsupported. If the list is empty, check the message. **Unsupported security** can mean an enterprise network. **Hidden names** means you can try entering a name yourself. If nothing was detected, move closer to the router and scan again.
* **Play together.** In **Groups**, choose **Create**. On another tracker, choose **Join** and select the table. Open **Groups → Join** on a trusted member and enter the new tracker's eight-digit code to approve it. Trusted members can receive the selected network and password after a connection succeeds and can invite others. **Forget** leaves the group and restores any independently saved network.

## Saving battery power

Open [Settings → Power](docs/power.md). **Brighter buttons show the saving choices**, including Wireless radio **Off** and Motion dice **Off**. The small bolts at the left stay visible in either state. More bolts suggest greater potential savings. They are estimates and are independent of charging. The 10–30% Eco range in **Brightness** is a provisional guide.

Brightness and theme preview as you tap. Choose **Save** to keep changes or **Cancel** to discard them. For a grouped radio, choose whether to share Off or apply it to this tracker alone. Other settings still share. Turn wireless back on and **Save** on each affected tracker to resume the saved group automatically.

See [private sharing and older groups](docs/wifi-pairing.md) and [radio behavior](docs/wifi-radio.md).

## Already using a tracker?

**On firmware with Settings → Update**, the small line under **Update** shows the version you are running. Open that row to [check for an update](docs/manual-updates.md). The tracker checks GitHub over Wi-Fi and nearby paired trackers. Either source can work on its own. Joining Wi-Fi or returning to a group never starts a check on this firmware.

1. Review the version and source. Choose **Download** or **Not now**. You can also swipe right to leave the offer. Each tracker needs its own approval.
2. Choose **Back to play** to continue your game. Settings shows progress. Reopen **Update** for details. If a download fails, tap **Check again** to retry.
3. When **Firmware ready** appears, finish any handoffs and protect your unsaved game. Choose **Restart now** or **Next power-on**. To restart sooner after deferring, open **Update → Restart choices**. A saved update can start without wireless.

**If a check or download fails**, review each source separately. Turn wireless on in Power if needed. Check Wi-Fi for internet access or move closer to a compatible paired tracker. Tap **Check again** when ready. The previous version can keep running if a new version fails its startup test.

**If there is no Update row**, older signed builds may check [stable releases](https://github.com/mistaboom/mtg-tracker/releases) themselves while online and idle. Connect to Wi-Fi and watch Settings for progress. Update all members before relying on the current nearby protocol or shared settings. If your tracker predates wireless updates, repeatedly fails or will not boot, see [protected migration and recovery](docs/firmware-releases.md). Keep the factory installer away from any board with data you need.

**Unsigned development builds** show their running version but cannot check, download or pass on wireless updates. A disposable development board can return to a [clean signed USB installation](docs/firmware-releases.md#return-a-disposable-development-board-to-signed-firmware) later. This erases all development data.

## Development

* [Shared UI theme, layout and navigation](docs/ui-theme.md)
* [Board, source attribution and ESP-IDF build](WAVESHARE.md)
* [Local USB development on a dedicated board before its first update](docs/development-usb.md)
* [Signed releases and USB tools](docs/firmware-releases.md)
* [Build and test the browser installer](docs/browser-installer.md)
* [Project license](LICENSE)

### Publishing as the project owner

Use this repository for development and releases. Push reviewed changes to `main` and check [Firmware tests](https://github.com/mistaboom/mtg-tracker/actions/workflows/tests.yml). A push runs tests only. To publish, open [Publish firmware](https://github.com/mistaboom/mtg-tracker/actions/workflows/release.yml) as the owner, choose **Run workflow** on **main** and leave the defaults. The equivalent command from any computer signed into the GitHub CLI is

```sh
gh workflow run release.yml -R mistaboom/mtg-tracker --ref main -f channel=publish
```

Wait for the run to finish. It assigns the version, builds and signs the firmware, checks public downloads and updates the installer. If interrupted, start a fresh dispatch for the reserved number. See [publishing, safe retries and recovery](docs/production.md) before retrying.

## Credits and distribution notices

This project adapts a [Waveshare example](WAVESHARE.md). The offline vocabulary draws on [Scryfall](https://scryfall.com/). See the [distribution notices and licenses](https://mistaboom.github.io/mtg-tracker/NOTICES.txt) for the firmware, fonts and browser installer.

MTG Tracker is free, unofficial fan content under the [Wizards Fan Content Policy](https://company.wizards.com/en/legal/fancontentpolicy). Wizards of the Coast does not sponsor, approve or endorse it. Some game terms and names belong to Wizards of the Coast. © Wizards of the Coast LLC.
