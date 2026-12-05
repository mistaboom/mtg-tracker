#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BATTERY_HIDDEN, BATTERY_CRITICAL, BATTERY_LOW, BATTERY_CHARGING, BATTERY_PAUSED, BATTERY_FULL
} battery_kind_t;

typedef struct {
    battery_kind_t kind;
    uint8_t bars;
} battery_icon_t;

// Only classify a source when the hardware evidence agrees. UNKNOWN keeps
// warning history across gaps. ABSENT forgets it for the next cell.
typedef enum {
    BATTERY_UNKNOWN, BATTERY_ABSENT, BATTERY_UNPLUGGED, BATTERY_ACTIVE, BATTERY_IDLE, BATTERY_DONE
} battery_source_t;

battery_icon_t battery_indicator(bool *low_latched, battery_source_t source, int percent);
