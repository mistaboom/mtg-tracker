#include "board_power_log.h"
#include "board_power_bus.h"
#include "bsp/esp-bsp.h"
#include <assert.h>
#include <string.h>

static uint8_t pmic[256], rtc[11];
static bool missing_bus, attached, fail_write, drop_write;
static unsigned fail_attach, fail_read, reads, writes;

i2c_master_bus_handle_t bsp_i2c_get_handle(void)
{
    return missing_bus ? NULL : pmic;
}

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t *config,
                                    i2c_master_dev_handle_t *device)
{
    assert(bus == pmic && !attached);
    assert(config->dev_addr_length == I2C_ADDR_BIT_LEN_7 && !config->flags.disable_ack_check);
    assert(config->scl_speed_hz == CONFIG_BSP_I2C_CLK_SPEED_HZ);
    assert(config->device_address == 0x34 || config->device_address == 0x51);
    if ((unsigned)config->device_address == fail_attach) return ESP_FAIL;
    *device = config->device_address == 0x34 ? pmic : rtc;
    attached = true;
    return ESP_OK;
}

esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device)
{
    assert(attached && (device == pmic || device == rtc));
    attached = false;
    return ESP_OK;
}

esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const uint8_t *reg, size_t reg_size,
                                      uint8_t *out, size_t size, int timeout_ms)
{
    assert(attached && reg_size == 1 && timeout_ms > 0 && timeout_ms <= 10);
    if (device == rtc) assert(*reg == 0 && size == sizeof(rtc));
    else assert(device == pmic && *reg + size <= sizeof(pmic));
    memcpy(out, (uint8_t *)device + *reg, size);
    if (++reads == fail_read) return ESP_ERR_TIMEOUT; // Failed reads can leave plausible bytes.
    return ESP_OK;
}

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const uint8_t *data, size_t size, int timeout_ms)
{
    assert(attached && device == pmic && pmic[3] == 0x4a);
    assert(size == 2 && timeout_ms > 0 && timeout_ms <= 10);
    if (data[0] == 4) assert(pmic[4] == 0 && data[1] == 0xa7);
    else if (data[0] == 0x27) assert(data[1] == (pmic[0x27] | 0x0c));
    else assert(data[0] == 0x10 && data[1] == (pmic[0x10] | 1));
    ++writes;
    if (!drop_write) pmic[data[0]] = data[1];
    return fail_write ? ESP_ERR_TIMEOUT : ESP_OK;
}

static void capture(const uint8_t expected[20], unsigned expected_writes)
{
    uint8_t record[22] = {0};
    reads = writes = 0;
    board_power_log(record + 1);
    assert(!attached && writes == expected_writes && reads <= 11);
    assert(record[0] == 0 && record[21] == 0);
    assert(memcmp(record + 1, expected, 20) == 0);
}

static void test_emergency_hold(const uint8_t expected[20])
{
    // Try every IRQ, shutdown and startup threshold, including the tested
    // board's factory 14 -> 1c. A second boot must need no further write.
    for (unsigned timing = 0; timing < 64; ++timing) {
        pmic[0x27] = timing;
        capture(expected, (timing & 0x0c) != 0x0c);
        assert(pmic[0x27] == (timing | 0x0c) && pmic[0x22] == 6);
        capture(expected, 0);
    }
    pmic[0x27] = 0x14;
    pmic[0x22] = 7; // Restart.
    capture(expected, 0);
    pmic[0x22] = 4; // Disabled.
    capture(expected, 0);
    pmic[0x22] = 6;
    // With a marker already present, mode, timing and readback are the
    // seventh through ninth reads. Failures must leave diagnostics intact.
    for (fail_read = 7; fail_read <= 9; ++fail_read) {
        pmic[0x27] = 0x14;
        capture(expected, fail_read == 9);
        assert(pmic[0x27] == (fail_read == 9 ? 0x1c : 0x14));
    }
    fail_read = 0;
    pmic[0x27] = 0x14;
    drop_write = true;
    capture(expected, 1);
    assert(reads == 10 && pmic[0x27] == 0x14);
    drop_write = false;
    fail_write = true;
    capture(expected, 1);
    assert(reads == 10 && pmic[0x27] == 0x1c);
    fail_write = false;
}

static void test_power_off(void)
{
    reads = writes = 0;
    missing_bus = true;
    assert(!board_power_off());
    missing_bus = false;
    fail_attach = 0x34;
    assert(!board_power_off());
    fail_attach = 0;
    pmic[3] = 0x42;
    assert(!board_power_off() && !attached);
    pmic[3] = 0x4a;
    pmic[0x10] = 0x32; // Do not replay a pending restart.
    assert(!board_power_off() && !attached);
    pmic[0x10] = 0x3c;
    for (fail_read = 1; fail_read <= 2; ++fail_read) {
        reads = 0;
        assert(!board_power_off() && !attached);
    }
    assert(!writes);
    fail_read = 0;
    fail_write = drop_write = true;
    assert(!board_power_off() && !attached && writes == 1 && pmic[0x10] == 0x3c);
    fail_write = drop_write = false;
    assert(board_power_off() && !attached && writes == 2 && pmic[0x10] == 0x3d);
}

int main(void)
{
    test_power_off();
    pmic[3] = 0x4a;
    pmic[0] = 0x31;
    pmic[1] = 0x02;
    pmic[0x20] = 4;
    pmic[0x21] = 8;
    pmic[0x22] = 6;
    pmic[0x27] = 0x1c;
    pmic[0x48] = 0x80;
    pmic[0x49] = 0xff;
    pmic[0x4a] = 0x20;
    pmic[0x16] = 1;
    memcpy(rtc, (uint8_t[]){0x20, 1, 2, 3, 0xd9, 0x58, 0x23, 0x31, 2, 0x12, 0x26}, sizeof(rtc));
    const uint8_t fresh[20] = {
        0xff, 0x4a, 0x31, 2, 4, 8, 0x80, 0xff, 0x20, 1, 0, 0xa7,
        0x20, 0xd9, 0x58, 0x23, 0x31, 2, 0x12, 0x26,
    };
    uint8_t expected[20];
    capture(fresh, 1);
    memcpy(expected, fresh, 20);
    expected[10] = 0xa7;
    capture(expected, 0);
    test_emergency_hold(expected);
    pmic[4] = 0x63;
    expected[0] = 0xbf;
    expected[10] = expected[11] = 0x63;
    capture(expected, 0);

    // Exercise each transfer independently, including an unreadable marker
    // after a successful write. The RTC remains useful during a PMIC failure.
    static const struct { uint8_t flags, offset, count, writes; } faults[] = {
        {0x80, 1, 11, 0}, {0xfd, 2, 2, 1}, {0xfb, 4, 2, 1}, {0xf7, 6, 3, 1},
        {0xef, 9, 1, 1}, {0x9f, 10, 2, 0}, {0xbf, 11, 1, 1}, {0x7f, 12, 8, 1},
    };
    for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); ++i) {
        pmic[4] = 0;
        fail_read = i == 7 ? 10 : i + 1; // Two timing checks precede the RTC.
        memcpy(expected, fresh, 20);
        expected[0] = faults[i].flags;
        memset(expected + faults[i].offset, 0xff, faults[i].count);
        capture(expected, faults[i].writes);
    }
    fail_read = 0;
    pmic[4] = 0;
    drop_write = true;
    memcpy(expected, fresh, 20);
    expected[0] = 0xbf;
    expected[11] = 0;
    capture(expected, 1);
    fail_write = true;
    capture(expected, 1);
    drop_write = false;
    capture(fresh, 1); // The PMIC latched the write before the timeout.
    fail_write = false;

    pmic[4] = 0;
    pmic[3] = 0x42;
    memset(expected + 2, 0xff, 10);
    expected[0] = 0x81;
    expected[1] = 0x42;
    capture(expected, 0);
    pmic[3] = 0x4a;
    fail_attach = 0x34;
    expected[0] = 0x80;
    expected[1] = 0xff;
    capture(expected, 0);
    fail_attach = 0x51;
    memcpy(expected, fresh, 12);
    expected[0] = 0x7f;
    memset(expected + 12, 0xff, 8);
    capture(expected, 1);
    missing_bus = true;
    memset(expected, 0xff, 20);
    expected[0] = 0;
    capture(expected, 0);
}
