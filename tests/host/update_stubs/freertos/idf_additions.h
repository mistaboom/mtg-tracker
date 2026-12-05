#pragma once
#include "freertos/queue.h"
int xQueueOverwrite(QueueHandle_t, const void *);
unsigned uxQueueMessagesWaiting(QueueHandle_t);
#define xQueueCreateWithCaps(depth, size, caps) xQueueCreate(depth, size)
#define vQueueDeleteWithCaps(q) ((void)(q))
#define vQueueDelete(q) ((void)(q))
