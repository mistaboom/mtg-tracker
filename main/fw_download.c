#include "fw_http.h"

uint32_t fw_download_floor(const fw_install_t *f)
{
    uint32_t floor = fw_version(&f->running);
    if (floor < f->record.accepted) floor = f->record.accepted;
    return floor < f->record.failed ? f->record.failed : floor;
}

static bool available(const fw_install_t *f)
{
    return f->healthy && !f->restarting && !f->writing && f->record.phase == FW_IDLE;
}

fw_result_t fw_download_accept(fw_download_t *d, fw_install_t *f, bool allowed,
                               const fw_delivery_t *msg)
{
    if (!allowed) return HTTP_CANCELLED;
    if (msg->manifest) {
        if (d->owns_writer || !available(f)) return HTTP_BUSY;
        if (!fw_offer(f, msg->manifest)) return HTTP_REJECTED;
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

bool fw_check_due(const fw_schedule_t *s, uint32_t now, const fw_install_t *f, bool allowed)
{
    return allowed && available(f) && now - s->last >= s->delay;
}

void fw_checked(fw_schedule_t *s, uint32_t now, fw_result_t result, uint32_t jitter)
{
    // Losing DHCP and rejoining must not reset the retry budget.
    static const unsigned seconds[] = {60, 300, 1800};
    bool normal = result == HTTP_EMPTY || result == HTTP_CURRENT || result == HTTP_STAGED;
    s->last = now;
    if (!normal && s->retries < sizeof seconds / sizeof seconds[0]) {
        s->delay = seconds[s->retries++] * 1000;
    } else {
        s->delay = 6 * 60 * 60 * 1000;
        s->retries = 0;
    }
    s->delay += jitter % 30000;
}
