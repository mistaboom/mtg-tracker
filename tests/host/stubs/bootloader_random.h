#pragma once
#include <assert.h>
#include <stdbool.h>

// The board exposes the SAR ADC to a single owner at a time.
extern bool host_entropy_active;
static inline void bootloader_random_enable(void)
{
    assert(!host_entropy_active);
    host_entropy_active = true;
}
static inline void bootloader_random_disable(void)
{
    assert(host_entropy_active);
    host_entropy_active = false;
}
