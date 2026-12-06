# Battery and charging

## Recommended battery

On the [Waveshare ESP32-S3-Touch-AMOLED-2.16 order page](https://www.waveshare.com/product/esp32-s3-touch-amoled-2.16.htm), choose **Included** under **3.7V Lithium Batt** for portable play. USB alone works too.

| Feature | Pack specified by Waveshare |
| --- | --- |
| Model | 103030 |
| Nominal voltage | 3.7 V rechargeable lithium |
| Rated capacity | 1,000 mAh |
| Connector | MX1.25, two pins |
| Lead length | 50 mm |

For a separate pack, verify the positive and negative pin positions, fit and charging limits before connecting it. The model number and plug shape alone cannot confirm polarity or protection.

## Reading the indicator

The small battery in the upper left stays in place across screens and dialogs. It takes no taps. The tracker keeps readings and warnings local. The small bolts inside [Power buttons](power.md) rate potential savings in either button state. Only the bolt next to the battery reports charging.

| Symbol | Meaning |
| --- | --- |
| Mint with a bolt | The charger reports active charging. One through five bars cover 0–20%, 21–40%, 41–60%, 61–80% and 81–100%. The bolt can remain at 100%. |
| Five mint bars without a bolt | USB power is good and the charger reports completion, even if the estimate is a little below 100%. |
| Amber on USB | The enabled charger explicitly reports no charging and the cell is on standby. Fill follows the estimate, with no bars at zero. The cause and when charging might resume are unknown. |
| One amber bar on battery | The estimate fell to 15% or below. The warning stays active through 19% during recovery. |
| Empty red outline on battery | The estimate is 0–5%. |
| Nothing | Normal during healthy battery use or USB-only use. Missing, inconsistent or stale readings also hide the symbol. |

The percentage is the board’s estimate. Even at five bars, the bolt can appear or disappear as the charger tops up the cell. This release leaves the gauge profile and charging settings unchanged.

## How long does charging take?

The development board reported a 200 mA charge setting, a 4.2 V target and a 125 mA termination setting. At a steady 200 mA, adding 1,000 mAh would take five hours. Actual current varies and tapers near the end. These are readings from one board and a calculation. We haven't measured charge time or play time with the recommended pack yet.

## What the board reports

The [Waveshare schematic, sheet 1](https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-2.16/ESP32-S3-Touch-AMOLED-2.16-Schematic.pdf) connects USB VBUS and the two-wire cell to the AXP2101. The board has a separate TS circuit. The [X-Powers switching charger datasheet](https://files.waveshare.com/wiki/common/X-power-AXP2101_SWcharge_V1.0.pdf), sections 6.7, 6.11 and 6.13, describes the live reports and settings. Register addresses below are hexadecimal.

* [Board reader](../main/board_battery.c) polls address `0x34` on the existing bus every two seconds after boot diagnostics. It checks chip ID 4a, brackets the measurements with status reads and rejects a change of supply, presence, direction or phase mid-read. Each transaction has a 10 ms timeout. This worker only reads registers. It leaves rails, interrupts, the clock, charger limits and the gauge profile alone.
* Register 00 bits 5 and 3 indicate usable USB input and cell presence. Detection must be enabled in 68 bit 0 because disabling it can force a present report. Register 01 bits 6–5 report current direction. Its low three bits give the phase. Active requires charging direction and phase 0–3. Complete requires standby and phase 4. Paused requires standby and phase 5. All three require good USB and the cell charger enabled in 18 bit 1. Battery warnings require no good USB, phase 5 and standby or discharge. Contradictions and reserved combinations stay hidden.
* Gauge enable is 18 bit 3. A4 is an estimated percentage. Reject the whole byte above 100. A4 resets to zero with no separate ready flag, so the first zero after startup, insertion or lost readings waits for a second good poll. Gauge accuracy and initial settling depend on the cell. When the voltage channel is enabled in 30 bit 0, read 34–35 high byte first as a 14-bit millivolt value. Reject zero or saturated ADC data. Voltage never determines charging or fill.
* A failed poll hides the icon. A stalled worker's snapshot expires after six seconds. The next trustworthy report restores normal operation. The [warning policy](../main/battery.c) remembers a low warning across temporary gaps and charging, clears it at 20% or confirmed removal, and starts fresh on reboot. The [LVGL layer](../main/battery_ui.c) draws only when the visible symbol or ink changes, or when its area needs repainting. The body spans x 49–71, with room for the bolt on its left.
* The local serial log prints settings 61–64 and 50 once, then status on changes. A missing cell has no usable percentage or voltage. A value of −1 denotes unavailable data. Icon codes 0 through 5 mean hidden, critical, low, charging, paused and full.

## Before connecting a pack

Confirm the actual pack's polarity, connector, chemistry, maximum charge voltage, permitted precharge and charge currents, termination requirements, protection and temperature limits with its supplier. Check the board's own settings. Register 16 limits USB input. Registers 61–64 govern precharge, constant current, termination and target voltage. If register 50 bit 4 is set, TS does not affect charging. A two-wire connector provides no separate pack temperature lead. Do not assume the pack is temperature monitored or that a stock limit suits every cell.

The [host worker tests](../tests/host/test_battery.c) and [screen tests](../tests/host/ui_battery_matrix.inc) use simulated reports. With a compatible pack, check gauge settling, charge through completion, a naturally occurring pause if available, removal of USB during charge, low warnings and recovery through 20%. Verify contrast on the real panel, touch and Dice while polling. A USB serial connection supplies power, so use an independent observation method for discharge. No runtime or charging-rate measurement is implied.
