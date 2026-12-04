#include "board_restart.h"
#include "board_diagnostics.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "nvs.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const char *const TAG = "restart";
static const char *const FAULT_KEY = "last_fault";

// One byte per boot, newest first in the low byte. Zero marks an unused slot.
// The second word rejects stale RTC contents and interrupted updates.
static RTC_NOINIT_ATTR volatile struct {
    uint32_t codes, check;
} warm_resets;
static const uint32_t history_signature = UINT32_C(0x725304a9);

// Keep existing NVS and RTC codes compatible with esp_reset_reason_t.
// The S3 also reports clock glitches, for which IDF has no public reason.
enum { CLOCK_GLITCH = 0x80 };

static unsigned classify_reset(unsigned reason, soc_reset_reason_t raw)
{
    // Preserve panic and watchdog hints that IDF recovers from software resets.
    if (reason != ESP_RST_UNKNOWN) return reason;
    switch (raw) {
    case RESET_REASON_SYS_CLK_GLITCH: return CLOCK_GLITCH;
    case RESET_REASON_CORE_EFUSE_CRC: return ESP_RST_EFUSE;
    case RESET_REASON_CORE_PWR_GLITCH: return ESP_RST_PWR_GLITCH;
    default: return reason;
    }
}

typedef struct {
    const char *name;
    bool fault;
} reset_info_t;

static reset_info_t reset_info(unsigned reason)
{
    static const reset_info_t reasons[] = {
        [ESP_RST_UNKNOWN] = {"unknown", false},
        [ESP_RST_POWERON] = {"power-on", false},
        [ESP_RST_EXT] = {"external pin", false},
        [ESP_RST_SW] = {"software", false},
        [ESP_RST_PANIC] = {"panic", true},
        [ESP_RST_INT_WDT] = {"interrupt watchdog", true},
        [ESP_RST_TASK_WDT] = {"task watchdog", true},
        [ESP_RST_WDT] = {"watchdog", true},
        [ESP_RST_DEEPSLEEP] = {"deep sleep wake", false},
        [ESP_RST_BROWNOUT] = {"brownout", true},
        [ESP_RST_SDIO] = {"SDIO", false},
        [ESP_RST_USB] = {"USB", false},
        [ESP_RST_JTAG] = {"JTAG", false},
        [ESP_RST_EFUSE] = {"eFuse error", true},
        [ESP_RST_PWR_GLITCH] = {"power glitch", true},
        [ESP_RST_CPU_LOCKUP] = {"CPU lockup", true},
    };
    if (reason == CLOCK_GLITCH) return (reset_info_t){"clock glitch", true};
    if (reason < sizeof(reasons) / sizeof(*reasons) && reasons[reason].name) return reasons[reason];
    return reasons[ESP_RST_UNKNOWN];
}

// EN and a cold supply can both look like a chip power-on. The separately
// logged PMIC scratch marker is corroboration only (it may retain battery power).
bool board_restart_power_on(void)
{
    return esp_reset_reason() == ESP_RST_POWERON &&
           esp_rom_get_reset_reason(0) == RESET_REASON_CHIP_POWER_ON;
}

void board_restart_log(void)
{
    soc_reset_reason_t raw = esp_rom_get_reset_reason(0);
    unsigned reason = classify_reset(esp_reset_reason(), raw);
#ifdef ESP_PLATFORM
    board_diagnostics_start(reason);
#endif
    uint32_t previous_boots = warm_resets.codes;
    if (reason == ESP_RST_POWERON || warm_resets.check != (previous_boots ^ history_signature))
        previous_boots = 0;
    uint32_t updated = (previous_boots << 8) | (uint8_t)(reason + 1);
    warm_resets.codes = updated;
    warm_resets.check = updated ^ history_signature;

    reset_info_t current = reset_info(reason);
    ESP_LOGI(TAG, "Current reset: %s (%u), ROM 0x%02x", current.name, reason, (unsigned)raw);
    if (previous_boots) {
        char history[96] = "";
        for (; previous_boots; previous_boots >>= 8) {
            size_t used = strlen(history);
            unsigned code = (uint8_t)previous_boots - 1U;
            snprintf(history + used, sizeof(history) - used, "%s%s", used ? ", " : "", reset_info(code).name);
        }
        ESP_LOGI(TAG, "Previous resets (newest first): %s", history);
    }

    // A monitor reconnect or power cycle should still report the preceding fault.
    // Opening read-only also avoids creating a namespace on healthy first boots.
    nvs_handle_t handle;
    esp_err_t err = nvs_open("mtg_diag", current.fault ? NVS_READWRITE : NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND && !current.fault) return;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Reset history unavailable: %s", esp_err_to_name(err));
        return;
    }
    uint8_t previous = ESP_RST_UNKNOWN;
    err = nvs_get_u8(handle, FAULT_KEY, &previous);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK && current.fault && reason != previous) {
        err = nvs_set_u8(handle, FAULT_KEY, (uint8_t)reason);
        if (err == ESP_OK) err = nvs_commit(handle);
        if (err == ESP_OK) previous = (uint8_t)reason;
    }
    nvs_close(handle);
    if (err != ESP_OK) ESP_LOGW(TAG, "Reset history access failed: %s", esp_err_to_name(err));
    reset_info_t last = reset_info(previous);
    if (last.fault) ESP_LOGI(TAG, "Last recorded fault: %s (%u)", last.name, (unsigned)previous);
}
