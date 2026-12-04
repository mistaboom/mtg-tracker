#include "ui_alloc_faults.h"
#include "ui_theme.h"
#include <assert.h>

static struct {
    ui_alloc_fault_t kind;
    lv_obj_t *parent;
    unsigned remaining;
} fault;

void ui_alloc_decline(ui_alloc_fault_t kind, lv_obj_t *parent, unsigned times)
{
    assert(times && !fault.remaining);
    fault.kind = kind;
    fault.parent = parent;
    fault.remaining = times;
}

bool ui_alloc_declines_consumed(void)
{
    return fault.remaining == 0;
}

static bool decline(ui_alloc_fault_t kind, lv_obj_t *parent)
{
    if (!fault.remaining || fault.kind != kind || (fault.parent && fault.parent != parent)) return false;
    --fault.remaining;
    return true;
}

lv_obj_t *__real_lv_canvas_create(lv_obj_t *parent);
lv_obj_t *__wrap_lv_canvas_create(lv_obj_t *parent)
{
    if (decline(UI_ALLOC_CANVAS, parent)) return NULL;
    return __real_lv_canvas_create(parent);
}

lv_draw_buf_t *__real_lv_draw_buf_create(uint32_t width, uint32_t height, lv_color_format_t format, uint32_t stride);
lv_draw_buf_t *__wrap_lv_draw_buf_create(uint32_t width, uint32_t height, lv_color_format_t format, uint32_t stride)
{
    if (width == MTG_SCREEN_SIZE && height == MTG_SCREEN_SIZE && decline(UI_ALLOC_PAGE_BUFFER, NULL)) return NULL;
    return __real_lv_draw_buf_create(width, height, format, stride);
}

lv_obj_t *__real_lv_obj_create(lv_obj_t *parent);
lv_obj_t *__wrap_lv_obj_create(lv_obj_t *parent)
{
    if (decline(UI_ALLOC_PICKER_PAGE, parent)) return NULL;
    return __real_lv_obj_create(parent);
}

lv_event_dsc_t *__real_lv_obj_add_event_cb(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *data);
lv_event_dsc_t *__wrap_lv_obj_add_event_cb(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *data)
{
    if (fault.remaining && filter == LV_EVENT_DELETE) {
        if (cb == lv_event_free_user_data_cb && decline(UI_ALLOC_PICKER_CLEANUP, lv_obj_get_parent(obj))) return NULL;
        if (lv_obj_check_type(obj, &lv_canvas_class) && decline(UI_ALLOC_CANVAS_CLEANUP, lv_obj_get_parent(obj))) return NULL;
    }
    return __real_lv_obj_add_event_cb(obj, cb, filter, data);
}
