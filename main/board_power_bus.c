#include "board_power_bus.h"
#include "bsp/esp-bsp.h"
#include <string.h>

i2c_master_dev_handle_t power_attach(i2c_master_bus_handle_t bus, uint8_t address)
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

bool power_read(i2c_master_dev_handle_t device, uint8_t reg, uint8_t *out, size_t count)
{
    if (i2c_master_transmit_receive(device, &reg, 1, out, count, POWER_TIMEOUT_MS) == ESP_OK) return true;
    memset(out, 0xff, count); // A failed transaction can have filled part of the buffer.
    return false;
}

bool board_power_off(void)
{
    enum { COMMON = 0x10, RESTART = 1u << 1, POWER_OFF = 1u << 0 };
    i2c_master_dev_handle_t pmic = power_attach(bsp_i2c_get_handle(), AXP2101_ADDRESS);
    if (!pmic) return false;

    // Preserve configuration and never replay a pending restart command.
    uint8_t id, config;
    bool sent = false;
    if (power_read(pmic, 0x03, &id, 1) && id == AXP2101_ID &&
        power_read(pmic, COMMON, &config, 1) && !(config & RESTART)) {
        const uint8_t command[] = {COMMON, config | POWER_OFF};
        sent = i2c_master_transmit(pmic, command, sizeof(command), POWER_TIMEOUT_MS) == ESP_OK;
    }
    return i2c_master_bus_rm_device(pmic) == ESP_OK && sent;
}
