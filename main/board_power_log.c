#include "board_power_log.h"
#include "bsp/esp-bsp.h"
#include "board_power_bus.h"
#include "esp_log.h"
#include <stdbool.h>
#include <string.h>

enum { PCF85063_ADDRESS = 0x51, SCRATCH_REGISTER = 0x04, MARKER = 0xa7 };

static void detach(i2c_master_dev_handle_t device)
{
    esp_err_t err = i2c_master_bus_rm_device(device);
    if (err != ESP_OK) ESP_LOGW("power", "I2C detach failed (%s)", esp_err_to_name(err));
}

static void capture_power(i2c_master_dev_handle_t pmic, uint8_t *data)
{
    if (!power_read(pmic, 0x03, data + 1, 1)) return;
    data[0] |= 1u << 0;
    if (data[1] != AXP2101_ID) return;

    if (power_read(pmic, 0x00, data + 2, 2)) data[0] |= 1u << 1;
    if (power_read(pmic, 0x20, data + 4, 2)) data[0] |= 1u << 2;
    if (power_read(pmic, 0x48, data + 6, 3)) data[0] |= 1u << 3;
    if (power_read(pmic, 0x16, data + 9, 1)) data[0] |= 1u << 4;
    if (!power_read(pmic, SCRATCH_REGISTER, data + 10, 1)) return;
    data[0] |= 1u << 5;
    data[11] = data[10];
    // Register 04 resets to zero on PMIC power-up. Preserve any other owner's
    // value and leave the power configuration and latched IRQs untouched.
    if (data[10] == 0) {
        const uint8_t command[] = {SCRATCH_REGISTER, MARKER};
        esp_err_t err = i2c_master_transmit(pmic, command, sizeof(command), POWER_TIMEOUT_MS);
        if (err != ESP_OK) ESP_LOGW("power", "Marker write failed (%s)", esp_err_to_name(err));
        // Even a timed-out transaction may have reached the controller.
        if (!power_read(pmic, SCRATCH_REGISTER, data + 11, 1)) return;
    }
    if (data[11] == MARKER) data[0] |= 1u << 6;
}

void board_power_log(uint8_t data[20])
{
    memset(data, 0xff, 20);
    data[0] = 0;
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    i2c_master_dev_handle_t pmic = power_attach(bus, AXP2101_ADDRESS);
    if (pmic) {
        capture_power(pmic, data);
        detach(pmic);
    }
    i2c_master_dev_handle_t rtc = power_attach(bus, PCF85063_ADDRESS);
    if (rtc) {
        uint8_t registers[11];
        // A single burst keeps the calendar fields coherent across a rollover.
        if (power_read(rtc, 0, registers, sizeof(registers))) {
            data[12] = registers[0];
            memcpy(data + 13, registers + 4, 7);
            data[0] |= 1u << 7;
        }
        detach(rtc);
    }
    ESP_LOGI("power", "flags=%02x id=%02x status=%02x/%02x on/off=%02x/%02x irq=%02x/%02x/%02x "
             "limit=%02x scratch=%02x->%02x", data[0], data[1], data[2], data[3], data[4], data[5],
             data[6], data[7], data[8], data[9], data[10], data[11]);
    ESP_LOGI("power", "RTC control=%02x raw sec..year=%02x %02x %02x %02x %02x %02x %02x",
             data[12], data[13], data[14], data[15], data[16], data[17], data[18], data[19]);
}
