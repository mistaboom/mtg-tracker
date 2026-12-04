#pragma once

// ESP32-S3 ROM codes used by the restart logger.
typedef enum {
    RESET_REASON_CHIP_POWER_ON = 0x01,
    RESET_REASON_CORE_SW = 0x03,
    RESET_REASON_SYS_CLK_GLITCH = 0x13,
    RESET_REASON_CORE_EFUSE_CRC = 0x14,
    RESET_REASON_CORE_USB_UART = 0x15,
    RESET_REASON_CORE_PWR_GLITCH = 0x17,
} soc_reset_reason_t;

soc_reset_reason_t esp_rom_get_reset_reason(int cpu_no);
