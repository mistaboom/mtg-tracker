# Power, shared settings and manual updates

These historical notes cover the introduction of Power and manual updates after v12. The test counts below apply to that rollout. See the [current player guide](../README.md) for newer controls, including [turning off a whole group](power.md#turning-off-a-group).

## Changes for players

* **[Power](power.md)** brings Wireless radio, Motion dice, Eco brightness, Blackout Lotus and Screen timeout together. Brighter rows mark the saving choices. The small bolts stay visible in either state and estimate potential savings. Tap anywhere on a row. Brightness and theme preview immediately. Save commits the changes together.
* **[Menus and controls](ui-theme.md).** Shared spacing, button shapes, title styles and colors carry across screens. The vertical tray labels follow your font. In settings editors, a change enables **Save** and turns **Back** into **Cancel**. Returning to the saved choice reverses both changes. The pencil opens **Base stats**. Reducing an existing counter or ability to zero offers **Remove**.
* **Display and Dice.** Eco shows the last saved brightness above 30% and restores it when switched off. Saving a dimmer Eco level keeps that value. Blackout shows which theme Off will restore and names the active theme when off. Each tracker remembers its two previous distinct saved themes across restarts. Tap-only Dice parks both motion sensors. Idle blanking keeps the game running and consumes the wake gesture.
* **[Battery](battery.md).** A fixed corner indicator shows charging, completion, paused charging and low or critical charge. It leaves touch controls accessible and hides unavailable or stale readings. The firmware reads the existing charger settings without changing them.
* **[Shared settings](shared-preferences.md).** Font now travels with the other shared preferences. Independent edits merge by setting. Relays retain the original writer and edit time through retries and restarts. The [preference clock](preference-clock.md) helps order offline edits when clocks are comparable. Otherwise all trackers use a consistent fallback.

## Wireless shutdown and return

**This tracker only** keeps membership and the local radio choice across restarts. **Share and turn off** keeps progress visible while the group saves the change. Protected work such as a counter handoff can delay shutdown. Tap Wireless radio to revisit a pending decision.

| Outcome | What happens |
| --- | --- |
| Standalone or local-only Off | Power stays open. |
| No known members and none found | Wireless turns off here. The result waits for Done, which returns to Power. |
| All known members confirm | The saved count stays visible until Done returns to Settings. |
| A known member is missing or delivery fails | Review the problem, retry, finish here, defer the decision or keep wireless on. |

A confirmation means the peer saved the change. Its radio may still be running. Turn each stopped radio on locally and save to resume the group. The tracker keeps your router preference and returns directly to Settings or the Groups, Transfers or Update screen that opened Power. Delivery counts and warnings stay off the Power menu.

## Updates and upgrade considerations

**Upgrading from v12?** Connect to Wi-Fi and leave the tracker idle. That version still checks and downloads automatically. Choose **Restart now** when prompted, or defer until the next power-on. The manual Update menu becomes available after the upgrade.

Open **[Settings → Update](manual-updates.md)** to check GitHub and nearby paired trackers. The Settings row shows the running version. Each receiving tracker needs explicit approval before downloading an image. Play can continue during download. Restart now or defer until power-on once the image is ready and handoffs are safe. Reconnecting or turning wireless back on starts no check.

Use compatible firmware across a group. The new settings protocol preserves per-setting edit metadata. The expanded local record accepts the previous single-theme restore value and fills the remaining history as themes change. Older readers may reject a rewritten record. Review [storage compatibility](shared-preferences.md#formats-migration-and-trust) and [recovery options](firmware-releases.md) before downgrading. The factory installer erases the board.

The installer, recovery text and diagnostic decoder follow the new behavior. See the [production guide](production.md) for publication and retry checks.

## Verification and remaining hardware checks

The integrated source passed 52 native tests and 52 release and installer tests. Coverage includes eight simulated trackers, dropped and reordered messages, storage failures, restart and reunion, both update sources, download consent, rollback, wake input and theme restoration across all four fonts.

The ESP-IDF 5.5.5 unsigned app was flashed over USB and verified on a development tracker. Signed wireless installation and forwarding require a signed build. Remaining hardware checks include real peer delivery and signed trials, a compatible battery through charge and discharge, and measured power draw. The bolt ratings make no runtime guarantee.
