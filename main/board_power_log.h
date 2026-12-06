#pragma once

#include <stdint.h>

// Once after BSP I2C initialization, capture diagnostics and set the
// emergency shutdown hold to ten seconds. The 20-byte boot record uses ff
// for unavailable readings. Byte 0 holds the validity bits below.
//   bit 0   byte 1      AXP2101 ID (03)
//   bit 1   bytes 2-3   status (00-01)
//   bit 2   bytes 4-5   power-on and power-off sources (20-21)
//   bit 3   bytes 6-8   latched IRQ status (48-4a)
//   bit 4   byte 9      input current limit (16)
//   bit 5   byte 10     initial volatile scratch byte (04)
//   bit 6   byte 11     marker a7 confirmed at end of check (already
//                       present or read back after writing a blank byte)
//   bit 7   bytes 12-19 PCF85063 control 1, then raw registers 04-0a
//                       (seconds, minutes, hours, day, weekday, month, year)
// Use byte 10 to compare against a previously confirmed marker. Power source
// latches may predate an MCU reset. The RTC oscillator-stop flag is preserved
// in seconds bit 7, so a successful read alone says nothing about clock accuracy.
void board_power_log(uint8_t data[20]);
