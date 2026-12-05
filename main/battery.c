#include "battery.h"

battery_icon_t battery_indicator(bool *low_latched, battery_source_t source, int percent)
{
    const battery_icon_t hidden = {BATTERY_HIDDEN, 0};
    if (source == BATTERY_ABSENT) *low_latched = false;
    if (source == BATTERY_UNKNOWN || source == BATTERY_ABSENT || percent < 0 || percent > 100)
        return hidden;

    if (percent >= 20) *low_latched = false;
    uint8_t bars = (percent + 19) / 20;
    switch (source) {
    case BATTERY_DONE:
        return (battery_icon_t){BATTERY_FULL, 5};
    case BATTERY_ACTIVE:
        return (battery_icon_t){BATTERY_CHARGING, bars ? bars : 1};
    case BATTERY_IDLE:
        return (battery_icon_t){BATTERY_PAUSED, bars};
    case BATTERY_UNPLUGGED:
        if (percent <= 15) *low_latched = true;
        if (percent <= 5) return (battery_icon_t){BATTERY_CRITICAL, 0};
        if (*low_latched) return (battery_icon_t){BATTERY_LOW, 1};
        return hidden;
    default:
        return hidden;
    }
}
