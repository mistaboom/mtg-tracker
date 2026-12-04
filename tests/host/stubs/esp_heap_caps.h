#pragma once
#include <stddef.h>
#include <stdint.h>
#define MALLOC_CAP_SPIRAM   1u
#define MALLOC_CAP_8BIT     2u
#define MALLOC_CAP_INTERNAL 4u
#define MALLOC_CAP_DMA      8u
void *heap_caps_malloc(size_t size, uint32_t caps);
void heap_caps_free(void *ptr);
