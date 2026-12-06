# Power and wireless

## Turning the tracker on and off

Press the middle **PWR** button briefly to start on battery. A press of about half a second works on the tested board. When the screen has simply timed out, touch it or press a button to wake it.

Hold **PWR** to turn off the tracker. The full-screen progress bar appears after one second. Release before it fills to cancel. At three seconds, release to shut down this tracker or tap **Cancel** and let go to keep playing. If asked to finish a transfer or update, release the button and try again after finishing. An update deferred to the next power-on can proceed on startup. Unsaved play and editor drafts can be lost on any tracker that powers off.

The [board schematic](https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.16/ESP32-S3-Touch-AMOLED-2.16-Schematic.pdf) shows the middle key feeding the power controller and GPIO16 through an inverter. At startup the tracker sets the [controller’s emergency hold](https://files.waveshare.com/wiki/common/X-power-AXP2101_SWcharge_V1.0.pdf) to ten seconds and preserves the power-on timing. A continuous emergency hold forces this board off even if the app freezes. It bypasses transfer and update checks. Connecting USB can start the board again.

## Turning off a group

Update each tracker before using **Shut Down All**. The button stays hidden without a paired group or when wireless is off. Any paired member can start shutdown. Check with the other players first, since a ready tracker can power off without a local prompt.

With wireless on in a paired group, hold **PWR** until the bar fills. Tap **Shut Down All** and let go of PWR. The tap starts delivery immediately and takes over the press, so releasing PWR keeps the progress screen open. Release promptly to avoid the ten-second emergency cutoff.

The initiating tracker shows how many others have confirmed and how many are busy. Each reachable tracker checks for work that must finish first. A confirmation means the tracker accepted shutdown. The sender cannot measure whether another board actually lost power.

Once everyone confirms and PWR is released, the initiating tracker shows **Thanks for playing!** for about two seconds, then powers off automatically. You can still tap **Cancel** during the farewell to keep it on. If the tracker knows of no other members and finds none during its search, the farewell says so.

Missing, busy or older trackers can leave delivery incomplete. **Retry** contacts outstanding members again. **Finish here** turns off the initiating tracker. **Cancel** stops further delivery and keeps the initiating tracker on. A tracker that already accepted may still shut down.

Each request is temporary and requires a fresh exchange with the sender. It leaves group membership and wireless preferences intact. A tracker that was out of range will not shut down later because it missed a request. Each powered-off tracker needs to be started individually.

To keep playing offline and save a wireless preference instead, use [Wireless radio in Settings](#turning-wireless-off).

## Power settings

Hold **KEY3** for about a second, swipe up in **Settings** and open **Power**. Tap anywhere on a row, including its bolts.

**A brighter row means you selected the power-saving choice.** For Wireless radio and Motion dice, **Off** is the bright choice. The Motion dice hint “Tap to roll dice only.” describes what Off does. When the row reads On, shake and tilt still work.

The tiny bolts at the left rate **potential savings**. Three bolts suggest a larger saving, two a moderate saving and one a small saving. Zero leaves that space empty. The count stays the same in both states, so you can compare choices before tapping. The ratings are estimates. They do not add up to a runtime or percentage. Only the bolt beside the [battery](battery.md) in the top corner indicates charging.

| Control | Bolts | Brighter when | Where the savings come from |
| --- | ---: | --- | --- |
| Wireless radio | 3 | Off | Stops Wi-Fi, scans, nearby sharing, transfers and wireless updates. The benefit depends on whether the radio would otherwise be active. |
| Motion dice | 1 | Off | Parks the accelerometer and gyro and stops sampling on Dice. They normally sleep outside Dice. You can still choose dice and tap for animated rolls. |
| Eco brightness | 3 | 10–30%, including custom values | Lower brightness can reduce display draw. The starting level and visible content matter. |
| Blackout Lotus | 1 | On | Uses lavender on black. Savings on the AMOLED depend on how many lit pixels the previous theme and current screen would use. |
| Screen timeout | 2 | 2, 5 or 10 minutes | Blanks idle play. Longer idle periods give more opportunity to save. Touch and the panel controller stay powered. |

The highlight follows your draft. Brightness and theme preview immediately. When your selections match the saved settings, **Back** returns to the previous screen and **Save** stays disabled. Change a setting and **Save** becomes available. It commits just the changes. **Cancel** discards your draft and restores the latest saved settings, including incoming group changes. If wireless still shows **On** during shutdown, tap its row to review delivery. A highlight alone cannot confirm that another radio stopped.

## Brightness, theme and timeout

* **Eco brightness** cycles through 10%, 20%, 30% and Off. A custom level such as 17% advances to 20%. Off restores the most recent saved brightness strictly above the Eco range. With the current 30% limit, 31% qualifies and 30% stays in Eco. For example, save 65% in **Settings → Brightness** and the Power row reads **Using 65%**. While dimmed it reads **Off restores 65%**. Saving any level in the Eco range, cancelling a preview or restarting preserves that value. Saving 50% replaces it. Without an eligible saved level, Off uses 100%. The full slider covers 10–100%. The Eco range is provisional and runtime gains have yet to be measured.
* **Blackout Lotus** uses **Theme → Monochrome → Blackout Lotus**. Each tracker remembers its two previous distinct saved themes across restarts. With Blackout on, the row names the theme it will restore, such as **Off restores Grixis**. Tap it to preview that theme. The row now reads **Using Grixis**. Tap **Save** to keep it. Previews and cancelled changes leave history alone. Forest is the fallback when no earlier theme is available. On upgrade, the tracker keeps any previous theme the older firmware recorded and fills the history as you save changes.
* **Screen timeout** cycles through None, 2, 5 and 10 minutes. The game and wireless policy stay active. The first touch or KEY3 gesture only wakes the screen. Incoming decisions and new low or critical battery warnings can wake it too.

## Turning wireless off

For router disconnection alone use **Settings → Wi-Fi → Disconnect**. Nearby features remain available. **Resume Wi-Fi** restores router association.

A standalone tracker can save radio Off directly and stays in Power. In a group, Save asks about the radio before committing anything.

* **Cancel** returns to the same selections.
* **This tracker only** stays in Power and keeps a private exception across restarts. Other edits in that Save still share. Peers that miss those edits can catch up later.
* **Share and turn off** asks paired members to save the same change. The sender stays online during delivery. A busy tracker can wait for a handoff, pairing or firmware work. Finish that work on the affected tracker.

The progress screen stays open while the sender looks for other trackers and waits for replies. If it knows of no other members and finds none, wireless turns off here automatically. **No other tracker confirmed** stays on the result screen until you tap **Done**. You return to Power with **Wireless radio Off** highlighted. The group stays saved.

If shutdown has to wait for other work such as a transfer, you can leave that wait screen to finish the work. Sharing resumes when it is safe. While shutdown is pending, tap **Wireless radio** once in Power to reopen progress or the current decision. Counts and warnings stay on the progress and result screens. A failed settings edit has its own message and keeps your selections available.

**Finish on this tracker** stops waiting and turns wireless off here when safe. Other trackers may already have saved the group change. To cancel the pending Off, choose **Keep on** and tap **Save**. Tapping the wireless row again before saving drops that unsaved On choice and reopens the pending shutdown. Your other edits stay intact. If wireless has already stopped, select On and Save. Other trackers that already stopped need to be switched back on individually.

When every known member confirms, the sender shows the count. Tap **Done** to return to Settings. A confirmation means a known member saved the change. A lost reply leaves its status uncertain. Some members may already be off. Counts can include previously seen members that have left and omit members this tracker has never heard. A tracker that misses the sender's final confirmation can stay on even after its save was counted.

If delivery is incomplete, **Retry** uses the original edit. **Finish on this tracker** turns this radio off when safe. **Decide later** leaves it on and keeps the group edit. Reopen Power and tap the wireless row to review delivery. **Keep on** stages On for the next Save. If you leave the group while delivery is pending, the old group loses authority and Retry disappears. You can still finish locally or keep wireless on. None of these actions can wake a stopped peer.

## Returning to the table

On **each tracker** with wireless off, choose **Power → Wireless radio → On** and **Save**. Power returns directly to the screen that opened it. That is normally Settings. If you used **Open Power** from Groups, Transfers or Update, you return there. If the radio cannot start, the tracker shows the problem and retries automatically.

The saved group resumes automatically when peers are reachable. A previously disconnected router stays disconnected. There is no Join or Sync step. While off, Wi-Fi reads **Battery saver**. A firmware image already staged locally keeps its restart choices. Restoring wireless never starts an update check, even when you return directly to Update.

The group shares each saved preference independently. Eco and Blackout use the existing Brightness and Theme records. Their restore history stays on this tracker and follows committed changes, including received ones. Saving On after a shared Off creates a new radio edit. Clearing only a private exception when the shared value is already On creates none. See [edit ordering, delivery and trust](shared-preferences.md), [radio recovery](wifi-radio.md) and [manual updates](manual-updates.md).
