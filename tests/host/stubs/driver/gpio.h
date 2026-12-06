#pragma once
#include <stdint.h>
#include "esp_err.h"
enum { GPIO_NUM_16 = 16, GPIO_PULLUP_DISABLE = 0, GPIO_NUM_18 = 18, GPIO_NUM_40 = 40, GPIO_MODE_INPUT = 0, GPIO_PULLUP_ENABLE = 1,
       GPIO_PULLDOWN_DISABLE = 0, GPIO_INTR_DISABLE = 0 };
typedef struct {
    uint64_t pin_bit_mask;
    int mode, pull_up_en, pull_down_en, intr_type;
} gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *config);
int gpio_get_level(int pin);
esp_err_t gpio_set_level(int pin, uint32_t level);
