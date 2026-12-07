#pragma once

#include "lvgl.h"
#include <stdbool.h>

typedef enum { ENTRY_NETWORK_NAME, ENTRY_PASSWORD, ENTRY_JOIN_CODE } entry_kind_t;

// Only an explicit Show exposes the current password draft. Join codes
// always stay hidden. The callback borrows the draft synchronously and
// navigates on success or returns an error. Clear on transitions, preserve on redraw.
typedef const char *(*password_submit_t)(const char *draft);
void password_ui_draw(lv_obj_t *screen, entry_kind_t kind, const char *subject,
                      bool return_to_name, password_submit_t submit, lv_event_cb_t back);
void password_ui_clear(void);
