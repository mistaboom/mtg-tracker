#pragma once
#include "../../stubs/freertos/task.h"
void vTaskDelete(TaskHandle_t task);
static inline unsigned uxTaskGetStackHighWaterMark(TaskHandle_t task) { (void)task; return 0; }
