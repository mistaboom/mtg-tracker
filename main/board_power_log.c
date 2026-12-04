#include "board_power_log.h"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include <stdbool.h>
#include <string.h>

enum {
    AXP2101_ADDRESS = 0x34, AXP2101_ID = 0x4a, PCF85063_ADDRESS = 0x51,
    SCRATCH_REGISTER = 0x04, MARKER = 0xa7, TIMEOUT_MS = 10,
};

static i2c_master_dev_handle_t attach(i2c_master_bus_handle_t bus, uint8_t address)
{
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = CONFIG_BSP_I2C_CLK_SPEED_HZ,
    };
    i2c_master_dev_handle_t device;
    if (!bus || i2c_master_bus_add_device(bus, &config, &device) != ESP_OK) return NULL;
    return device;
}

static void detach(i2c_master_dev_handle_t device)
{
    esp_err_t err = i2c_master_bus_rm_device(device);
    if (err != ESP_OK) ESP_LOGW("power", "I2C detach failed (%s)", esp_err_to_name(err));
}

static bool read_registers(i2c_master_dev_handle_t device, uint8_t reg, uint8_t *out, size_t count)
{
    if (i2c_master_transmit_receive(device, &reg, 1, out, count, TIMEOUT_MS) == ESP_OK) return true;
    memset(out, 0xff, count); // A failed transaction can have filled part of the buffer.
    return false;
}

static void capture_power(i2c_master_dev_handle_t pmic, uint8_t *data)
{
    if (!read_registers(pmic, 0x03, data + 1, 1)) return;
    data[0] |= 1u << 0;
    if (data[1] != AXP2101_ID) return;

    if (read_registers(pmic, 0x00, data + 2, 2)) data[0] |= 1u << 1;
    if (read_registers(pmic, 0x20, data + 4, 2)) data[0] |= 1u << 2;
    if (read_registers(pmic, 0x48, data + 6, 3)) data[0] |= 1u << 3;
    if (read_registers(pmic, 0x16, data + 9, 1)) data[0] |= 1u << 4;
    if (!read_registers(pmic, SCRATCH_REGISTER, data + 10, 1)) return;
    data[0] |= 1u << 5;
    data[11] = data[10];
    // Register 04 resets to zero on PMIC power-up. Preserve any other owner's
    // value and leave the power configuration and latched IRQs untouched.
    if (data[10] == 0) {
        const uint8_t command[] = {SCRATCH_REGISTER, MARKER};
        esp_err_t err = i2c_master_transmit(pmic, command, sizeof(command), TIMEOUT_MS);
        if (err != ESP_OK) ESP_LOGW("power", "Marker write failed (%s)", esp_err_to_name(err));
        // Even a timed-out transaction may have reached the controller.
        if (!read_registers(pmic, SCRATCH_REGISTER, data + 11, 1)) return;
    }
    if (data[11] == MARKER) data[0] |= 1u << 6;
}

void board_power_log(uint8_t data[20])
{
    memset(data, 0xff, 20);
    data[0] = 0;
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    i2c_master_dev_handle_t pmic = attach(bus, AXP2101_ADDRESS);
    if (pmic) {
        capture_power(pmic, data);
        detach(pmic);
    }
    i2c_master_dev_handle_t rtc = attach(bus, PCF85063_ADDRESS);
    if (rtc) {
        uint8_t registers[11];
        // A single burst keeps the calendar fields coherent across a rollover.
        if (read_registers(rtc, 0, registers, sizeof(registers))) {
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
