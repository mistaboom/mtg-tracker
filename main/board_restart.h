#pragma once
#include <stdbool.h>

bool board_restart_power_on(void);

// Call once at boot after device_settings_load has initialized NVS.
void board_restart_log(void);
