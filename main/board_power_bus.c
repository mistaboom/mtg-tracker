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
