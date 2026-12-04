#pragma once
#include <stdint.h>
int64_t esp_timer_get_time(void);

#include "esp_err.h"
typedef void *esp_timer_handle_t;
enum { ESP_TIMER_TASK };
typedef struct {
    void (*callback)(void *);
    int dispatch_method;
    const char *name;
} esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *timer);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t delay_us);
