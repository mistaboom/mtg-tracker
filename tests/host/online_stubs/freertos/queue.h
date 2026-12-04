#pragma once
#include "freertos/FreeRTOS.h"
#include <stddef.h>

typedef struct test_queue *QueueHandle_t;
QueueHandle_t xQueueCreate(unsigned depth, size_t size);
int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
