#include "fw_esp.h"
#include "board_diagnostics.h"
#include "board_restart.h"
#include "esp_image_format.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifndef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "Rebuild and provision with bootloader application rollback enabled"
#endif

static const char *TAG = "firmware";
static const esp_partition_t *slot[2], *meta; // indexed by 'running'
static esp_ota_handle_t writer;
static esp_timer_handle_t deadline;
static bool trial, missing_seal;

bool fw_esp_missing_seal(void) { return missing_seal; }

static void expired(void *unused)
{
    ESP_LOGE(TAG, "First boot did not confirm in 45 seconds");
    esp_restart(); // bootloader aborts PENDING_VERIFY even if the app cannot mark it
}

void fw_esp_watch_boot(void)
{
    esp_ota_img_states_t state;
    const esp_partition_t *app = esp_ota_get_running_partition();
    trial = esp_ota_get_state_partition(app, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
    if (!trial) return;
    const esp_timer_create_args_t args = {.callback = expired, .name = "trial"};
    ESP_ERROR_CHECK(esp_timer_create(&args, &deadline));
    ESP_ERROR_CHECK(esp_timer_start_once(deadline, 45000000));
}

static size_t sector(bool running)
{
    return slot[running]->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 ? 0 : 4096;
}

static bool manifest(void *ctx, bool running, fw_manifest_t *m)
{
    if (esp_partition_read(meta, sector(running), m, sizeof *m) != ESP_OK) return false;
    if (running) {
        missing_seal = true;
        for (size_t j = 0; j < sizeof m->bytes; ++j)
            if (m->bytes[j] != 0xff) missing_seal = false;
    }
    return true;
}

static bool read_slot(void *ctx, bool running, uint32_t off, uint8_t *out, size_t n)
{
    return esp_partition_read(slot[running], off, out, n) == ESP_OK;
}

static bool inspect(void *ctx, bool running, uint32_t version, uint32_t length)
{
    esp_app_desc_t desc;
    esp_image_metadata_t image = {0};
    const esp_partition_t *p = slot[running];
    esp_partition_pos_t pos = {.offset = p->address, .size = p->size};
    char expected[sizeof desc.version] = {0};
    snprintf(expected, sizeof expected, "%" PRIu32, version);
    return esp_ota_get_partition_description(p, &desc) == ESP_OK &&
           !strncmp(desc.project_name, "lvgl_demo_v9", sizeof desc.project_name) &&
           !memcmp(desc.version, expected, sizeof expected) &&
           esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &image) == ESP_OK &&
           image.image.hash_appended && image.image_len == length;
}

static bool begin(void *ctx)
{
    // Remove any old seal first. IDF erases sectors on demand as bytes arrive.
    return esp_partition_erase_range(meta, sector(false), 4096) == ESP_OK &&
           esp_ota_begin(slot[false], OTA_WITH_SEQUENTIAL_WRITES, &writer) == ESP_OK;
}

static bool write_block(void *ctx, const uint8_t *data, size_t n)
{
    return esp_ota_write(writer, data, n) == ESP_OK;
}

static void cancel(void *ctx) { esp_ota_abort(writer); }
static bool finish(void *ctx) { return esp_ota_end(writer) == ESP_OK; }

static bool seal(void *ctx, const fw_manifest_t *m)
{
    fw_manifest_t check;
    return esp_partition_write(meta, sector(false), m, sizeof *m) == ESP_OK &&
           manifest(ctx, false, &check) && !memcmp(&check, m, sizeof check);
}

_Static_assert(sizeof(fw_record_t) == 48, "Version the NVS record when changing its layout");

static bool load(fw_record_t *r)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("mtg_ota", NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) return true;
    if (err != ESP_OK) return false;
    size_t n = sizeof *r;
    err = nvs_get_blob(h, "policy_v1", r, &n);
    nvs_close(h);
    return err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && n == sizeof *r);
}

static bool save(void *ctx, const fw_record_t *r)
{
    nvs_handle_t h;
    if (nvs_open("mtg_ota", NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, "policy_v1", r, sizeof *r);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return false;
    static const diagnostic_event_t events[] = {DIAG_FW_RUNNING, DIAG_FW_READY, DIAG_FW_DEFER, DIAG_FW_TRIAL};
    board_diagnostics_event(events[r->phase], r->phase == FW_IDLE ? r->accepted : r->candidate);
    return true;
}

static bool select_slot(void *ctx)
{
    if (esp_ota_set_boot_partition(slot[false]) == ESP_OK) return true;
    // A write error can be ambiguous. Release the handoff interlock only
    // when the original boot choice is still readable. Otherwise reboot
    // with the durable trial record intact and let IDF resolve the slot.
    return esp_ota_get_boot_partition() != slot[true];
}

static bool confirm(void *ctx)
{
    if (!esp_ota_check_rollback_is_possible() || esp_ota_mark_app_valid_cancel_rollback() != ESP_OK)
        return false;
    esp_timer_stop(deadline);
    esp_timer_delete(deadline);
    deadline = NULL;
    return true;
}

static void rollback(void *ctx)
{
    ESP_LOGE(TAG, "First boot failed, rolling back");
    esp_ota_mark_app_invalid_rollback_and_reboot();
    esp_restart();
}

bool fw_esp_start(fw_install_t *f, bool self_test_ok, bool safe, fw_read_progress_fn progress)
{
    slot[true] = esp_ota_get_running_partition();
    slot[false] = esp_ota_get_next_update_partition(slot[true]);
    meta = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "fw_meta");
    fw_record_t r = {0};
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    bool known = esp_ota_get_state_partition(slot[true], &state) == ESP_OK;
    if (!meta || meta->size != 8192 || !slot[false] || slot[false] == slot[true] ||
        slot[false]->size != slot[true]->size || !load(&r) ||
        !known ||
        state != (trial ? ESP_OTA_IMG_PENDING_VERIFY : ESP_OTA_IMG_VALID) ||
        esp_ota_get_boot_partition() != slot[true]) {
        if (trial || state == ESP_OTA_IMG_PENDING_VERIFY) rollback(NULL);
        return false;
    }
    fw_io_t io = {
        .capacity = slot[false]->size, .manifest = manifest, .read = read_slot, .inspect = inspect,
        .begin = begin, .write = write_block, .finish = finish, .abort = cancel, .seal = seal,
        .save = save, .select = select_slot, .confirm = confirm, .rollback = rollback,
        .read_progress = progress,
    };
    bool ok = fw_boot(f, io, r, trial, self_test_ok, board_restart_power_on(), safe);
    // A newly discovered seal normally comes from the offline USB seed tool.
    // A reset after sealing but before saving READY is indistinguishable.
    // Restored prompts, deferred choices and trial transitions are not imports.
    if (ok && r.phase == FW_IDLE && f->record.phase == FW_READY)
        board_diagnostics_fw(DIAG_SRC_USB, DIAG_UPDATE_STAGED);
    if (f->record.failed > r.failed) board_diagnostics_event(DIAG_FW_FAILED, f->record.failed);
    ESP_LOGI(TAG, "slot=%s verified=%d running=%.32s phase=%" PRIu32 " candidate=%" PRIu32
             " failed-through=%" PRIu32 " handoff-safe=%d", slot[true]->label, ok, esp_app_get_description()->version,
             f->record.phase, f->record.candidate, f->record.failed, safe);
    return ok;
}
