# Time for shared edits

The preference clock serves one purpose. At an explicit Save, it can tell
the group engine when the person changed a setting. Calibration changes
only future samples. The clock has no path to Save, apply a setting, update
an existing revision, set system time, or mark TLS ready.

## Sources

* **Nearby time works offline.** The creator starts one elapsed-time
  coordinate for the table, just beyond any retained relative ordering
  floor. This origin has no civil date. Trusted members can learn it from
  one another. A monotonic timer advances a calibrated reference while
  powered. Uptime by itself returns no sample.
* **UTC is opportunistic.** The existing HTTPS reader can pass the Date
  from a certificate-verified response to the board adapter. The date
  must be unique, well formed, in 2026–2099 and within 30 seconds of
  the system clock. The existing TLS gate also requires a recent SNTP
  sample from this boot. SNTP alone is unauthenticated. No check, DNS
  lookup, request or download is started to obtain this corroboration.
  A bad Date discards just the time sample. A UTC calibration expires
  after 30 days, including time spent powered off. A relay carries that
  same expiry. Peer and RTC samples never enter the TLS gate.
* **Without a usable reference** the clock returns zero. Relative
  coordinates occupy the millisecond range otherwise representing
  2000–2025. They must never be displayed as UTC. The group engine
  keeps actual samples separate from its causal ordering floor.

## Nearby calibration

The existing private service carries MC version 1 frames under the
pairing key. A 48-byte request includes the group and a fresh 96-bit
challenge. A 64-byte reply binds those fields, requester, time and
expiry. Both have a 16-byte authentication tag covering the transport
source and frame. Replies must match an outstanding challenge within
1.5 seconds. The receiver estimates one-way delay as half that interval.
The shared secret authenticates membership. It cannot distinguish
dishonest key holders or independently verify the first trusted sample.

A roster change triggers calibration. Without a reference the normal
retry is after three seconds and then once per minute. Calibrated peers
recheck hourly. Work can wait while transfers are busy. A member can
appear in the roster even when a particular edit looks too far ahead.
That allows calibration before retrying the edit on a later snapshot.
No continuing contact is necessary to use a running reference.

When neither end has a clock, a distinct reply proposes the next unused
relative coordinate. Only a requester with a verified live reply can
start there, taking the higher floor from the two participants. This
also works after migration or loss of both RTC references. An isolated
reboot cannot restart the origin. Tables without a private key lack this
calibration channel.

While references are live, a relative clock can move forward toward a
reunited subset, up to a 30-day jump. A UTC clock can accept a fresher
UTC calibration within five minutes. For equal UTC expiry only the
lowest visible device ID can correct drift. Equal-quality corrections
within the round-trip tolerance are ignored to avoid feedback. A fresh
locally corroborated UTC sample may also correct time backwards.

## Retention and hardware

The [board schematic](https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.16/ESP32-S3-Touch-AMOLED-2.16-Schematic.pdf)
shows the PCF85063 on VCC-RTC and the PMIC RTC supply. Actual retention
depends on power. The [NXP register description](https://www.nxp.com/docs/en/data-sheet/PCF85063A.pdf)
defines the oscillator-stop flag, calendar format and coherent burst
read. A plausible factory calendar has no authority on its own.

After the boot diagnostics, a separate worker uses the existing I²C bus
at address 0x51. It checks control mode, oscillator stop, BCD, ranges,
month length, leap days and actual advancement across two reads. It
leaves a valid calendar untouched. Only with a new reference, when the
oscillator-stop flag already invalidates the calendar, may the worker
initialize the seven calendar bytes to a known counting origin. First
it invalidates the old mapping durably. It skips initialization in
test, stopped, 12-hour or alarm-enabled operation. It leaves control,
alarm, interrupt, offset, timer, RAM and power registers alone.

A separate disposable 32-byte NVS blob, `mtg_settings/edit_clock_v1`,
stores four little-endian 64-bit values for group (zero for UTC), time,
RTC base and expiry. The worker records a new calibration and refreshes
the mapping daily. Only a running, non-regressing calendar within 30
days of the stored base can bridge a reboot. The relative mapping is
usable only for its group. A failed read or lost calibration can cost
clock quality. Membership, private profiles and the original edit
records do not depend on this blob. A running calibrated processor can
continue through a peripheral failure.

## Limits and checks

Nearby estimates include link asymmetry, timer drift and up to roughly
one second of calendar quantization on restore. A plausible bounded RTC
jump across complete power loss may be indistinguishable from elapsed
time. Disconnected subsets that independently recovered a relative
origin cannot establish physical order for earlier edits by meeting
later. Neither can mixed UTC and relative sources, nearly simultaneous
edits, missing clocks, expired UTC, or backward corrections below a
retained floor. A relative sample after losing UTC cannot reconstruct
the UTC timeline. In those cases the deterministic per-key order
settles conflicts. No later correction relabels past edits.

The host clock tests exercise calendar rejection, expiry, retained
mapping, drift and backwards correction. Private simulator cases cover
challenge forgery, stale replies, offline calibration, migrated tables,
split clocks and lost references. The loopback HTTPS fixture checks
authenticated header delivery and duplicate rejection. Physical
acceptance still needs a retained and a fully depowered boot, clock
drift measurements, interrupted calendar initialization, I²C contention
with touch, and paired timing over the real radio. No retention or
precision measurement is implied by simulation.
