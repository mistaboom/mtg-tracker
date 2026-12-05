# Shared preferences

A saved edit travels with its original author and time. Each setting reconciles independently. For example, a disconnected brightness change and a different tracker's font change can both survive. Members eventually need a path to a copy of each winning edit. There is no delivery guarantee for an isolated tracker.

## What is shared

The [registry](../main/preferences.def) owns stable IDs, defaults, validation, sharing scope, required Join fields and output hooks. Never renumber an ID.

| ID | Saved value | Default |
| --- | --- | --- |
| 1 | Theme, including Monochrome → Blackout Lotus (37) | Forest |
| 2 | Brightness, exact integer percentage from 10 through 100 | 100 |
| 3 | Font, existing catalog IDs | Metamorphous |
| 4 | Wireless radio, 0 or 1 | On |
| 5 | Motion dice, 0 or 1 | On |
| 6 | Idle timeout in minutes, 0, 2, 5 or 10 | None (0) |

Eco and Blackout Lotus write IDs 2 and 1 directly. The shortcut helpers in [preference.h](../main/preference.h) calculate the next draft value. Each tracker remembers the two distinct themes preceding its current saved theme. A committed change from either editor or a peer updates that local history. Preview, cancellation, repeat sync and failed writes leave it alone. Turning off Blackout selects the most recent saved theme other than Blackout, including the current saved theme when Blackout is only a preview. Forest is the fallback. Saving the restored theme shares it like any other Theme edit.

Eco remembers the last level above 30%, falling back to 100%. Cycling from a custom 17% advances to 20%. Nothing rounds the saved value on receipt. History, preview effects, local radio exceptions, actual sleep, readings, game state, keys, network profiles and update decisions stay outside this registry. Credentials use [private pairing](wifi-pairing.md).

## Editing and applying

Call the [device settings API](../main/device_settings.h) on its existing single owner.

1. For one explicit Save or committed toggle use `device_settings_save`. For several changes, zero a `device_settings_draft_t`. Read each field with `device_draft_value` on redraw. Only user input calls `device_draft_set`. Returning to the current committed choice removes that draft entry. Untouched fields always read the latest value. Keep the draft while a confirmation is open. Use `device_draft_dirty` to compare the selections with current commits. If a peer matches all selections, show Back and disable Save. Keep those selections pinned in case another update arrives. Cancel discards pending changes and restores the latest saved previews.
2. Call `device_draft_save` once after the scope decision. It clears the draft only on success. An editor already tracking dirty keys can pass that sparse list directly to `device_settings_save_edits`. Never submit a whole cached form. The group engine validates the batch, samples the clock once, compares each supplied value against current storage and commits all changes together. An empty or unchanged Save creates no revision. Duplicate IDs and bad values fail the whole batch.
3. The only authoring path is `group_save_edits` (including the one-key wrapper). A changed shared key gets one new counter and this device's ID even when standalone. Local registry rows stay local. Membership tickets and the counter high-water mark are bookkeeping. Creating or forgetting a table preserves each record. Explicit Join adopts the selected group's shared values after admission, even if the visitor had a larger counter. A pending Join cannot publish settings. Ordinary reunion uses merge and never performs Join.
4. Receive validates into a tentative copy, keeps winning records intact, and persists before notifying outputs or forwarding. A new winner with the same value still updates metadata. Failed persistence leaves the previous state live. The board checks readback after an ambiguous write. The existing synchronous NVS commit remains the durability boundary. Hardware retries, calibration, rendering and private checkpoints cannot author edits. The RTC worker does its bus and calibration IO off the UI task.
5. Read `group_revision` for the current record. Copy it by value before waiting or retrying. It points into live state. Compare fields or encoded records when testing identity, since native C structs may contain padding.

For a local radio exception, include radio Off and pass `local_radio_off=true`. Other dirty fields still share. The persisted exception survives receipt and reboot. Explicit On clears it. If shared Off is current this also authors a fresh On, otherwise clearing the exception creates no shared edit.

## Coordinated radio shutdown

The requested choice in `device_settings_get().radio` can differ from `group_radio_enabled` during delivery. The [board policy](../main/device_power.c) checks protected work before it stops the physical station. The [group controller](../main/group_shutdown.c) handles delivery on service ticks. No wait loop runs in a widget. Ordinary reconciliation can save a newer Off and hold the radio on. It can never authorize a remote stop by itself.

1. **Share and turn off** writes the batch once. Only its author in the original group starts delivery. Each authenticated offer repeats the shared settings, so other changes can arrive even when the ordinary snapshot is lost. Normal per-key ordering applies. A new winning radio revision invalidates the previous operation.
2. A recipient checks the paired tag, group, transmitter, original writer and exact winning Off record. It saves the merged batch and authorization together. Storage failure withholds confirmation. When occupied it reports busy. When safe it repeatedly acknowledges the exact saved edit. Duplicates create no new edits.
3. The sender persists each distinct confirmation before including the peer in an authenticated receipt. Only a named receiver with the matching authorized edit can use that receipt. It persists the decision and checks critical work again before releasing the radio. A restart resumes the saved phase. A delayed packet cannot release a newer On.
4. A normal attempt lasts 12 seconds. The sender pauses for local critical work. Retries are staggered by device. When all known peers confirm, the sender allows at least two seconds for repeated final receipts and at least 3.2 seconds overall for discovery. The final receipt interval can extend the attempt. A queued frame alone never counts as a confirmed save.
5. **Retry** reuses the exact edit and prior confirmations. **Finish on this tracker** releases only this radio after safety checks. **Decide later** leaves the sender online with the group change saved and delivery available in Power. Previously delivered changes stand. Late acknowledgments can still earn a receipt. If a receiver chooses Decide later, that local hold survives restarts and late packets for the same edit until the owner retries, finishes or saves On. An orphaned snapshot or a receiver missing the final receipt also stays online and can finish locally. Turn each stopped radio on locally and Save to resume ordinary reconciliation.

With no remembered or newly observed members, a sender can finish locally after at least three consecutive queued offers spanning at least 3.2 seconds. The search restarts after a failed send, protected work or reboot. A failed search still needs a decision. A newly heard member blocks this shortcut even if its first roster write fails. The sender retains that observation in memory for the next roster or decision write. An empty search confirms zero remote saves. The owner can also choose **Finish on this tracker** during sharing. Both paths keep the original shared edit and the local safety checks.

Counts cover up to seven authenticated peers this tracker remembers. This local list survives reboot and roster expiry. It can include departed peers and miss unseen ones. A new peer can replace an absent one when the list fills outside delivery. During delivery the list stays stable and overflow prevents automatic completion. Busy means the last reported hold. A missing acknowledgment leaves delivery uncertain. Even a confirmed save says nothing about whether the remote radio physically stopped. Loss of every final receipt can leave a receiver on after the sender stops.

Power retries an unreadable settings record before deciding whether to ask about group shutdown. If the retry fails, the draft stays available. Forget clears the former group's authority and confirmations. An unresolved Off remains a local decision. A prior **Decide later** survives reboot. Use **Finish on this tracker** or **Keep on** to resolve it.

The same trust boundary as paired settings applies. The tag binds the transport address and complete envelope, including group, operation and revision. Other holders of the shared pairing secret can impersonate a member. Unpaired public groups cannot authorize radio shutdown. A local-only Off uses no delivery messages. Other saved keys get ordinary snapshots and can catch up on reunion.

## How conflicts resolve

Each key is a maximum over one fixed ordering. From most to least significant, compare the explicit-human flag, ordering time, counter, original writer ID, sampled edit time and value, larger first. The last two fields also break a collision if a writer identity and counter are duplicated. Receipt order and transmitting peer never enter the comparison.

* A new human edit outranks old records of uncertain provenance. The original sample is UTC, a synchronized group-relative coordinate, or zero for unknown. See [clock sources and retention](preference-clock.md). An edit's separate ordering time is the larger of this sample and the previous winning ordering time **for that key**. A later comparable sample beats a larger disconnected counter. With a missing or backward sample the inherited floor and incremented counter still beat the edit already seen. The actual sample remains unchanged.
* With no floor, unknown sorts below relative, which sorts below UTC. With equal floors, the counter and writer settle concurrent edits. This rule stays transitive across all mixtures. Physical order can be unknowable across clock domains, independent offline origins, resets, drift, ties or corrections below a retained floor. No later clock acquisition repairs that uncertainty by rewriting an edit.
* Reject out-of-range or inconsistent encodings. Against a comparable local clock, ignore a key more than five minutes in the future and retry naturally on later snapshots. An already stored floor may be inherited across a correction. Other valid keys still merge. Join waits for an acceptable complete reply. With no comparable local reference there is no independent future check beyond range, structure and trust.
* A zero-counter baseline carries no human claim. Join can adopt it. Routine sync leaves existing unedited baselines alone, so previously local fonts can differ until the first deliberate font change. An old nonzero revision keeps its exact counter and writer with unknown time. Legacy group creation sometimes assigned these automatically, so migration cannot infer who last touched the screen.

## Formats, migration and trust

The board reads the existing `mtg_settings/group_v1` key, including bare MS1, MS1 inside MW1, and the earlier individual Theme and Brightness keys when the blob is absent. Loading performs no rewrite. The next successful checkpoint writes MS2 under the same key, preserving group or pending Join, ticket, local values and the private wrapper where present. The wrapper retains pairing key, both profiles, private revision and author, router opt-out and pending publication. The transfer journal and update storage are independent. Invalid records fail closed without erasing NVS. No factory reset is required.

MS2 and MG2 use the same 29-byte little-endian record. Bytes 0–1 identify the key, 2 holds the value, 3–10 the counter, 11–18 the author, 19–23 ordering time and 24–28 sampled time. Time codes from 2 upward count four-millisecond ticks from the numeric start of 2000, plus 2. Zero means absent. Ordering code 1 marks a human edit without a time floor. Any nonzero ordering code denotes a human edit. The encoding resolves four milliseconds. Clock accuracy depends on the source. Required Theme and Brightness must be present for Join. Unknown IDs are skipped by length. Malformed known records and duplicate known IDs invalidate the packet.

| Six-key path | Bytes | Bound |
| --- | ---: | ---: |
| MS2 with local flags and restore history, standalone / delivery extension | 223 / 281 | 352 |
| MW1 private wrapper including extended MS2 | 545 | 616 |
| MG2 authenticated shutdown offer / saved or busy / largest receipt | 203 / 57 / 113 | 250 |
| MG2 snapshot, plain / paired | 203 / 219 | 250 |
| MG2 Join request, plain / paired | 20 / 36 | 250 |
| MG2 Join reply, plain / paired | 219 / 235 | 250 |
| Clock challenge / reply | 48 / 64 | 250 |
| Encrypted Wi-Fi profile | 170 | 250 |
| Pairing grant inside the existing fragmented TLS exchange | 48 | 212 per fragment |
| Application payload | up to 236 | 250 with header |

MS2 header byte 3 uses bit 0 for the local delivery extension and bit 1 for two previous theme IDs. With bit 1 set, offsets 45 and 47 store those IDs, newest first. An unused slot holds 255. The reader retains any distinct restore theme from the earlier single-slot layout. Loading alone writes nothing. Firmware that predates bit 1 cannot read a newly written two-slot record.

The 58-byte delivery extension stores operation flags, the confirmation mask and seven peer IDs before the counted records. Neither the delivery extension nor theme history enters ordinary snapshots. Learning a new authenticated peer can write this bookkeeping once without changing any edit.

The [partition table](../partitions.csv) assigns 24 KiB to NVS. Settings share it with other users, including the separate transfer record (up to 2,500 bytes) and 32-byte clock mapping. Space for NVS overhead, replacement writes and garbage collection depends on the actual device. A storage failure cannot be counted as delivery. Compile-time checks cover storage and the largest Join reply. Adding another full shared row would exceed the paired reply limit and requires a format change.

Paired MG2 requests, replies and snapshots carry a 16-byte truncated HMAC-SHA256 tag. A separate MAC key is derived from the pairing secret. The tag covers the actual relay's address and the whole frame. Discovery can display a name before verification. Adoption and merge on a paired table require verification. Public preference values remain observable. Key holders can impersonate other members. A tag proves group key possession and does not prove physical shutdown or individual authorship. Older keyless tables retain public logical sharing, reject timed broadcasts and cannot provide trusted shutdown authorization.

**Upgrade all members for preference sharing.** V1 settings and Join packets cannot preserve this metadata and are ignored in both directions. Application messages and Leave retain their v1 envelope. Private profile and pairing formats are unchanged. Mixed-version discovery, rosters and features depending on them may be incomplete. After the first MS2 write, older firmware cannot read the settings blob. The old reader fails closed and leaves it in place. Return to compatible firmware to read it. Do not erase it or try to downgrade by reconstructing the old record.

## Verification

The native CTest targets `mtg_group_test`, `mtg_schema_test`, `mtg_wifi_test`, `mtg_clock_test` and `mtg_ui_matrix_groups` exercise production code. The eight-seat relay case isolates A and B, reboots B after it receives A, edits on C later with a smaller counter, then delivers B's stale copy last. It compares the encoded record, reboots every seat and checks continued sync for zero writes and output changes. The paired case starts with one clock, calibrates the other seven over the authenticated transport, then loses B’s calibration at reboot. It checks that only the relay tag changes. The [shutdown cases](../tests/host/group_shutdown_cases.inc) use eight paired simulator images, including busy and absent members, failed storage, lost acknowledgments and receipts, replay, restarts, local finishing and automatic reunion with a retained router opt-out. Physical RTC retention, bus contention, radio loss, stack headroom, flash interruption and mixed-board behavior still need hardware checks.
