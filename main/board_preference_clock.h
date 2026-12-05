#pragma once
#include "wifi_sync.h"

// Start after the boot power log and shared I2C initialization.
void board_preference_clock_start(void);
// LVGL owner only. Bind after settings load, including recovery reloads.
void board_preference_clock_service(wifi_sync_t *w);
void board_preference_clock_created(wifi_sync_t *w);
uint64_t board_preference_time(void *unused);
// Network worker, only for an already authenticated HTTPS response.
void board_preference_date(const char *date);
