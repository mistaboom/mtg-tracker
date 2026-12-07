# Manual firmware updates

Hold **KEY3** for about a second, scroll down in **Settings** and tap **Update**. Official builds show the running version, or **Version unavailable** if the descriptor is empty. Local builds show **DEV** here and at startup, including privately signed test builds. A download or saved restart leaves that subtitle unchanged.

If wireless is off, use **Open Power**, turn the radio on and **Save**, then return to Update. If the build is unsigned, see the [signed USB options](firmware-releases.md#return-a-disposable-development-board-to-signed-firmware).

A fresh visit checks both available sources once. A visit during an operation shows its status. After a failed download or an incomplete trial, read the result and tap **Check again**. If an earlier request is still finishing, wait for the button to become available. Reconnecting, restoring a covered screen and changing the shared font do not start checks.

Review the source and version. **Not now** declines. Swipe right to return to Settings without accepting an offer. After **Download**, choose **Back to play** to resume play or **Back** to see progress in Settings. An unfinished transfer editor retains its draft. The tracker reports verification during final flash inspection.

**Firmware ready** waits for handoffs. Restarting may clear unsaved play. Choose **Restart now** on the left when you're ready, or **Next power-on** on the right to keep playing. The warning stays visible if a choice fails. To revisit a deferred restart without wireless, open **Update → Restart choices**.

## What a check does

One deliberate check starts both available searches. GitHub needs an online saved network. Nearby needs an active paired group and works without a router. Another tracker can answer while its owner plays. It serves only its verified running slot. A request cannot make another tracker install anything.

The installer worker waits for both results and verifies signed metadata. The highest eligible version wins. Two different signed identities at that version block the offer. For identical images, GitHub wins, followed by the lowest responding device ID. Different valid signatures on identical signed fields are equivalent. No nearby replies means a query went out without an answer. It tells you nothing about other members' versions. If no query could be queued, the source can report Busy. Each source keeps its own outcome, so a successful result can be shown alongside an unavailable or failed source.

There are no idle firmware advertisements, scheduled checks or scheduled retries. Startup, charging, reconnecting and joining do not grant permission. Ordinary group discovery, saved settings and handoffs remain independent.

## Consent and installation

* Before Download the requester can exchange metadata only. No image request, OTA writer, erase, staging or boot selection occurs. Not now, Back and offer expiry discard the decision. Consent is local and volatile.
* Download carries the displayed check ticket, version and full SHA-256. The worker retains the complete signed manifest and chosen source. GitHub rechecks that exact tag and signature before requesting the binary. A moving Latest pointer cannot replace it. Nearby requests bind to the chosen member and signed identity. There is no source switch after approval. A failed attempt requires a new deliberate check.
* Leaving after approval preserves the background operation. The installer serializes access, checks board, project, version floor, capacity, signature, native descriptor, length and flash digest, then seals the inactive slot. Gameplay pauses worker batches. Handoffs outrank update traffic. A lost network permit interrupts HTTPS even across a rapid reconnect. A changed group invalidates nearby work.
* Staging alone never selects the new boot slot. Restart now rechecks the sealed image, saves the trial and selects the slot while new transfers are interlocked. Next power-on persists through software resets and waits for the existing safe power-on test. A deferred image can also be explicitly restarted locally. Both choices work without wireless. The bootloader trial, 45-second watchdog, startup self-test, confirmation, rollback and failed-version floor remain in force. A previously sealed image can be recovered at boot, including a deliberate USB seed.
* An unsigned development slot has no trusted running pair. Wireless checking, installation and forwarding are disabled. No development exception bypasses verification.

## Service contract

Use [device_update.h](../main/device_update.h) on the LVGL owner. The existing service timer supplies handoff and radio state. [fw_manual.c](../main/fw_manual.c) runs on the installer worker. Network I/O stays on the HTTPS task. Nothing in this service is a shared preference.

1. Read `device_update_snapshot()` on refresh. Use `update_build_label()` for the installed subtitle so local builds show **DEV** while keeping `running` numeric. `device_update_version()` is only the existing ready prompt. Check `verified`, `missing_seal` and `radio` separately. Always preserve access to local staged choices.
2. On intentional entry or Check again, call `device_update_check()` once. Keep the nonzero ticket. Zero means no new check was accepted. Reopening during checking, downloading, ready or deferred displays the existing snapshot. Wait for `draining` to clear before enabling another deliberate check. Never retry from a redraw.
3. Show the two source results independently. Only `UPDATE_OFFER` enables Download. Capture the entire displayed `candidate` by value. Pass that copy to `device_update_download()`. True means queued. Follow the snapshot for progress or failure. On departure or decline call `device_update_leave(ticket)`, even before the first reply. It cannot cancel an approved transfer.
4. Keep the guarded ready dialog above play and below handoff decisions. `device_update_choose(false)` defers. A later explicit `device_update_choose(true)` can restart a deferred release. Do not raise the automatic prompt again for deferred state.
5. Before radio shutdown, poll `device_update_prepare_radio_off()`. Only true acknowledges closed admission. Keep wireless running while false. Call `device_update_release_radio()` on cancellation or restoration. Other Power interlocks still apply. The snapshot busy flag alone cannot reserve shutdown.

## Settings and Power integration

[Settings](../main/settings_ui.c) owns navigation and the fixed progress header. Its existing two-line rows keep the installed subtitle separate. Only the row tap calls `update_page_enter()`. Page changes call `update_page_leave()`. [The Update page](../main/update_page.c) keeps the displayed identity by value until the controls change, defers redraw during a press and updates the percentage in place. [The restart overlay](../main/update_ui.c) owns the input barrier and guarded decision. `update_ui_revisit()` opens the deferred choice locally. Keeping Next power-on there performs no write.

[Power](power.md) sits immediately before Update. The wireless-off page pairs Back with Open Power. Leaving releases the check ticket. Update remains reachable with Wi-Fi disabled. The board uses the effective wireless policy independently of router association and keeps active work online until the worker acknowledges the hold. Local ready and deferred choices remain available offline.

The [native UI matrix](../tests/host/ui_manual_matrix.inc) drives LVGL input with scripted worker results. The [command tests](../tests/host/test_device_update.c) exercise the real mailbox and read the snapshot during signed fixture verification. `verifying` covers final readback, inspection and sealing. `verification_failed` includes failure to save the verified result. `failed_trial` identifies a trial that returned to the previous confirmed version on this boot. It cannot distinguish loss of power from a failed startup test. A fresh deliberate check clears that notice.

## Reading diagnostics

The [offline decoder](../tools/read_diagnostics.py) identifies the source and phase without printing release URLs. In this firmware a wireless `check` is a user-requested metadata search. Only after **Download** can `start` mark a transfer. `staged` means an image has been saved or recovered. Check the running version and verification status after restart to confirm activation. A sealed image recovered at boot can have source `usb-or-recovered-seal` even if it originally arrived wirelessly. Older journal entries predate manual checks and cannot establish consent. Treat the journal as private because it can include touch coordinates.

## Bounds and trust

Nearby discovery lasts five seconds. A displayed offer lasts two minutes. HTTPS allows one minute for discovery and five minutes for download, including clock setup. The owner revokes overdue discovery at 65 seconds and drains outstanding callbacks. Nearby pulls retry a missing block at most four times after the first attempt, with a one-hour overall limit. All limits belong to the current operation.

Nearby uses the existing group envelope and low-priority queue. Paired authentication covers the sender, group, topic and payload before roster admission. Requests carry a per-check nonce. Replies name one destination on the shared radio. A block request must match a recent answered query, responder challenge and the exact signed identity. Membership turnover discards sessions and queued traffic. A full data frame fits the 250-byte group limit with a 16-byte tag and 199 image bytes. This authenticates membership without encrypting the public firmware. Production release signatures and the final flash digest remain mandatory even for trusted members.

See [signed layout and TLS](firmware-releases.md), [shared service fixtures](../tests/host/fw_manual_cases.inc), [group and rollback simulation](../tests/host/test_fw.c), [loopback TLS](../tests/host/https_fixture.py) and [network worker tests](../tests/host/test_fw_online.c). Host fixtures use throwaway keys and simulated slots. They cannot establish physical radio performance or actual bootloader rollback.
