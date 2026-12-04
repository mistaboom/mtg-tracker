#pragma once

#include "lvgl.h"

// No text widget ever receives the secret. The submit callback borrows the
// draft synchronously, navigates on success and returns an error otherwise.
typedef const char *(*password_submit_t)(const char *draft);
void password_ui_draw(lv_obj_t *screen, const char *subject, bool join_code,
                      password_submit_t submit, lv_event_cb_t cancel);
void password_ui_clear(void);
