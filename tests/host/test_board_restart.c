#include "../../main/board_restart.c"
#include <assert.h>
#include <string.h>

static esp_reset_reason_t reason;
static soc_reset_reason_t raw_reason;
static int stored = -1, pending = -1, open_mode = -1;
static unsigned writes, commits, writable_opens;
static esp_err_t open_error, read_error, set_error, commit_error;

esp_reset_reason_t esp_reset_reason(void) { return reason; }
soc_reset_reason_t esp_rom_get_reset_reason(int cpu_no)
{
    assert(cpu_no == 0);
    return raw_reason;
}

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle)
{
    assert(!strcmp(name, "mtg_diag") && open_mode == -1);
    if (open_error) return open_error;
    if (mode == NVS_READONLY && stored < 0) return ESP_ERR_NVS_NOT_FOUND;
    if (mode == NVS_READWRITE) ++writable_opens;
    open_mode = mode;
    *handle = 1;
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out)
{
    assert(handle == 1 && open_mode != -1 && !strcmp(key, "last_fault"));
    if (read_error) return read_error;
    if (stored < 0) return ESP_ERR_NVS_NOT_FOUND;
    *out = (uint8_t)stored;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    assert(handle == 1 && open_mode == NVS_READWRITE && !strcmp(key, "last_fault"));
    ++writes;
    if (set_error) return set_error;
    pending = value;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == 1 && open_mode == NVS_READWRITE && pending >= 0);
    ++commits;
    if (commit_error) return commit_error;
    stored = pending;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    assert(handle == 1 && open_mode != -1);
    open_mode = pending = -1;
}

static void boot(esp_reset_reason_t reset)
{
    reason = reset;
    board_restart_log();
    assert(open_mode == -1);
}

static void assert_history(const esp_reset_reason_t *newest_first, unsigned count)
{
    uint32_t packed = warm_resets.codes;
    for (unsigned i = 0; i < count; ++i) {
        assert((packed & 0xff) == (unsigned)newest_first[i] + 1);
        packed >>= 8;
    }
    assert(packed == 0);
}

int main(void)
{
    raw_reason = RESET_REASON_CHIP_POWER_ON;
    reason = ESP_RST_POWERON;
    assert(board_restart_power_on());
    reason = ESP_RST_TASK_WDT;
    assert(!board_restart_power_on());
    reason = ESP_RST_SW;
    assert(!board_restart_power_on());
    raw_reason = RESET_REASON_CORE_SW;
    reason = ESP_RST_POWERON;
    assert(!board_restart_power_on());
    boot(ESP_RST_POWERON);
    boot(ESP_RST_EXT);
    boot(ESP_RST_SW);
    boot(ESP_RST_DEEPSLEEP);
    boot(ESP_RST_USB);
    assert_history((esp_reset_reason_t[]){ESP_RST_USB, ESP_RST_DEEPSLEEP, ESP_RST_SW, ESP_RST_EXT}, 4);
    boot(ESP_RST_POWERON);
    assert_history((esp_reset_reason_t[]){ESP_RST_POWERON}, 1);
    warm_resets.codes ^= 1; // Simulate interrupted update or lost RTC state.
    boot(ESP_RST_USB);
    assert_history((esp_reset_reason_t[]){ESP_RST_USB}, 1);
    assert(stored == -1 && writable_opens == 0 && writes == 0 && commits == 0);
    const esp_reset_reason_t faults[] = {ESP_RST_PANIC, ESP_RST_TASK_WDT, ESP_RST_INT_WDT,
        ESP_RST_WDT, ESP_RST_BROWNOUT, ESP_RST_PWR_GLITCH, ESP_RST_CPU_LOCKUP, ESP_RST_EFUSE};
    for (unsigned i = 0; i < sizeof(faults) / sizeof(*faults); ++i) {
        boot(faults[i]);
        boot(faults[i]);
        boot(ESP_RST_USB);
        boot(ESP_RST_SW);
        boot(ESP_RST_POWERON);
        assert(stored == (int)faults[i] && writes == i + 1 && commits == i + 1);
    }
    unsigned before = commits;
    open_error = ESP_FAIL;
    boot(ESP_RST_PANIC);
    open_error = ESP_OK;
    read_error = ESP_FAIL;
    boot(ESP_RST_PANIC);
    read_error = ESP_OK;
    assert(writes == before);
    set_error = ESP_FAIL;
    boot(ESP_RST_PANIC);
    set_error = ESP_OK;
    assert(commits == before);
    commit_error = ESP_FAIL;
    boot(ESP_RST_PANIC);
    commit_error = ESP_OK;
    assert(stored == ESP_RST_EFUSE);
    boot(ESP_RST_PANIC);
    assert(stored == ESP_RST_PANIC && commits == before + 2);

    // IDF 5.5 reports these three S3 faults as unknown. Recover the ROM
    // cause and retain it across a monitor reconnect and a power cycle.
    raw_reason = RESET_REASON_CORE_PWR_GLITCH;
    boot(ESP_RST_UNKNOWN);
    assert(stored == ESP_RST_PWR_GLITCH);
    raw_reason = RESET_REASON_CORE_EFUSE_CRC;
    boot(ESP_RST_UNKNOWN);
    assert(stored == ESP_RST_EFUSE);
    raw_reason = RESET_REASON_SYS_CLK_GLITCH;
    boot(ESP_RST_UNKNOWN);
    assert(stored == CLOCK_GLITCH);
    raw_reason = RESET_REASON_CORE_USB_UART;
    boot(ESP_RST_USB);
    assert((warm_resets.codes >> 8 & 0xff) == CLOCK_GLITCH + 1);
    raw_reason = RESET_REASON_CHIP_POWER_ON;
    boot(ESP_RST_POWERON);
    assert(stored == CLOCK_GLITCH);
    raw_reason = RESET_REASON_CORE_SW;
    boot(ESP_RST_PANIC);
    assert(stored == ESP_RST_PANIC);
}
