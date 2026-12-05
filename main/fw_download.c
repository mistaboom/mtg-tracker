#include "fw_http.h"

static bool available(const fw_install_t *f)
{
    return f->healthy && !f->restarting && !f->writing && f->record.phase == FW_IDLE;
}

fw_result_t fw_download_accept(fw_download_t *d, fw_install_t *f, const fw_manifest_t *approved,
                               const fw_delivery_t *msg)
{
    if (!approved) return HTTP_CANCELLED;
    if (msg->manifest) {
        if (d->owns_writer || !available(f)) return HTTP_BUSY;
        if (!fw_same_image(approved, msg->manifest) || !fw_offer(f, msg->manifest)) return HTTP_REJECTED;
        d->owns_writer = true;
        return HTTP_OK_MORE;
    }
    if (!d->owns_writer || !f->writing || !msg->len || !msg->bytes ||
        msg->offset != f->offset || msg->len > fw_length(&f->incoming) - f->offset)
        return HTTP_REJECTED;
    for (size_t pos = 0; pos < msg->len; ) {
        size_t n = msg->len - pos;
        if (n > FW_CHUNK) n = FW_CHUNK;
        if (!fw_feed(f, msg->offset + pos, msg->bytes + pos, n)) {
            fw_download_end(d, f);
            return HTTP_REJECTED;
        }
        pos += n;
    }
    d->owns_writer = f->writing;
    return f->writing ? HTTP_OK_MORE : HTTP_STAGED;
}

void fw_download_end(fw_download_t *d, fw_install_t *f)
{
    if (d->owns_writer) fw_cancel(f);
    d->owns_writer = false;
}
