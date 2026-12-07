#pragma once

#include "update_status.h"
#include <stdio.h>

typedef enum { LABEL_STARTUP, LABEL_SETTINGS, LABEL_UPDATE } update_label_t;

// Format the installed build only. Offers and rollback messages always name
// the actual candidate, and the updater keeps the numeric app descriptor.
static inline void update_build_label(char *out, size_t size, const update_snapshot_t *v, update_label_t where)
{
    if (v->development) {
        snprintf(out, size, "DEV");
    } else if (where == LABEL_STARTUP) {
        snprintf(out, size, "%s%s", *v->running ? "v" : "", v->running);
    } else {
        snprintf(out, size, "%s %s", where == LABEL_SETTINGS ? "Version" : "Running version",
                 *v->running ? v->running : "unavailable");
    }
}
