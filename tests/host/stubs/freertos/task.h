#pragma once
#include "freertos/FreeRTOS.h"

typedef void *TaskHandle_t;
int xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg,
                unsigned priority, TaskHandle_t *handle);
void xTaskNotifyGive(TaskHandle_t handle);
uint32_t ulTaskNotifyTake(int clear, TickType_t wait);
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t ticks);
