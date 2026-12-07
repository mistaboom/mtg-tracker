#include "fw_install.h"
#include "mbedtls/sha256.h"
#include <string.h>

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint32_t fw_version(const fw_manifest_t *m) { return le32(m->bytes + 4); }
uint32_t fw_length(const fw_manifest_t *m) { return le32(m->bytes + 8); }
static const uint8_t *digest(const fw_manifest_t *m) { return m->bytes + 48; }

static bool newer(const fw_install_t *f, const fw_manifest_t *m)
{
    return fw_version(m) > f->record.accepted && fw_version(m) > f->record.failed &&
           fw_version(m) > fw_version(&f->running);
}

// Hash what actually landed in flash, including the ESP checksum, padding
// and appended image hash. Never infer the stream length from erased bytes.
static bool matches(fw_install_t *f, fw_read_t image, const fw_manifest_t *m)
{
    uint8_t block[1024], hash[32];
    bool running = image == FW_READ_RUNNING;
    uint32_t length = fw_length(m);
    fw_read_progress_fn progress = f->io.read_progress;
    uint32_t next = 0;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    bool ok = !mbedtls_sha256_starts(&sha, 0);
    for (uint32_t pos = 0; ok && pos < length; ) {
        // Skip division and publication between whole percentages. Hold
        // the last step until both the hash and native image checks pass.
        if (progress && pos >= next) {
            unsigned percent = (uint64_t)pos * 100 / length;
            progress(f->io.ctx, image, percent);
            next = ((uint64_t)length * (percent + 1) + 99) / 100;
        }
        size_t n = length - pos;
        if (n > sizeof block) n = sizeof block;
        ok = f->io.read(f->io.ctx, running, pos, block, n) && !mbedtls_sha256_update(&sha, block, n);
        pos += n;
    }
    ok = ok && !mbedtls_sha256_finish(&sha, hash) && !memcmp(hash, digest(m), sizeof hash);
    mbedtls_sha256_free(&sha);
    ok = ok && f->io.inspect(f->io.ctx, running, fw_version(m), length);
    if (ok && progress) progress(f->io.ctx, image, 100);
    return ok;
}

static bool load_verified(fw_install_t *f, fw_read_t image, fw_manifest_t *m)
{
    bool running = image == FW_READ_RUNNING;
    return f->io.manifest(f->io.ctx, running, m) && (running || newer(f, m)) &&
           fw_authentic(m, f->io.capacity) && matches(f, image, m);
}

static bool persist(fw_install_t *f, fw_record_t r)
{
    if (!memcmp(&r, &f->record, sizeof r)) return true;
    if (!f->io.save(f->io.ctx, &r)) return false;
    f->record = r;
    return true;
}

static bool same_candidate(const fw_record_t *r, const fw_manifest_t *m)
{
    return r->candidate == fw_version(m) && !memcmp(r->digest, digest(m), 32);
}

static bool ready(fw_install_t *f, const fw_manifest_t *m)
{
    fw_record_t r = f->record;
    if (r.phase == FW_DEFERRED && same_candidate(&r, m)) return true;
    r.phase = FW_READY;
    r.candidate = fw_version(m);
    memcpy(r.digest, digest(m), 32);
    return persist(f, r);
}

static bool activate(fw_install_t *f)
{
    fw_record_t prior = f->record, trial = prior;
    fw_manifest_t m;
    if (!load_verified(f, FW_READ_RESTART, &m) || !same_candidate(&prior, &m)) return false;
    trial.phase = FW_TRIAL;
    if (!persist(f, trial)) return false;
    if (!f->io.select(f->io.ctx)) {
        persist(f, prior);
        return false;
    }
    f->restarting = true;
    return true;
}

bool fw_boot(fw_install_t *f, fw_io_t io, fw_record_t r, bool trial_boot,
             bool self_test_ok, bool power_on, bool safe)
{
    *f = (fw_install_t){.io = io, .record = r};
    if (!self_test_ok || r.phase > FW_TRIAL || !load_verified(f, FW_READ_RUNNING, &f->running) ||
        fw_version(&f->running) < r.accepted) goto bad;
    uint32_t version = fw_version(&f->running);
    bool expected = r.phase == FW_TRIAL && same_candidate(&r, &f->running);
    if (trial_boot && (!expected || version <= r.accepted || version <= r.failed ||
                       !io.confirm(io.ctx))) goto bad;

    // Reset before confirmation returns to the old slot. Reset between
    // IDF confirmation and the NVS commit instead finds the expected image.
    if (r.phase == FW_TRIAL) {
        if (!expected && version == r.accepted && r.candidate > version)
            f->failed_trial = r.candidate;
        if (!expected && r.candidate > r.failed) r.failed = r.candidate;
        r = (fw_record_t){.failed = r.failed};
    }
    r.accepted = version;
    if (!persist(f, r)) return false;
    fw_manifest_t m;
    if (load_verified(f, FW_READ_STAGED, &m)) {
        if (!ready(f, &m)) return false;
        if (f->record.phase == FW_DEFERRED && power_on && safe) activate(f);
    } else if (r.phase != FW_IDLE &&
               !persist(f, (fw_record_t){.accepted = version, .failed = r.failed})) return false;
    f->healthy = true;
    return true;
bad:
    if (trial_boot) io.rollback(io.ctx);
    return false;
}

bool fw_choose(fw_install_t *f, bool restart_now, bool safe)
{
    if (!f->healthy || f->restarting || f->record.phase != FW_READY) return false;
    if (restart_now) return safe && activate(f);
    fw_record_t r = f->record;
    r.phase = FW_DEFERRED;
    return persist(f, r);
}

bool fw_restart_deferred(fw_install_t *f, bool safe)
{
    return safe && f->healthy && !f->restarting && f->record.phase == FW_DEFERRED && activate(f);
}

int fw_progress(const fw_install_t *f)
{
    if (!f->healthy) return -1;
    if (f->writing) return (int)((uint64_t)100 * f->offset / fw_length(&f->incoming));
    return f->record.phase == FW_READY || f->record.phase == FW_DEFERRED ? 100 : -1;
}

bool fw_same_image(const fw_manifest_t *a, const fw_manifest_t *b)
{
    return a && b && !memcmp(a->bytes, b->bytes, FW_SIGNED);
}

bool fw_eligible(const fw_install_t *f, const fw_manifest_t *m)
{
    return m && f->healthy && !f->restarting && !f->writing && f->record.phase == FW_IDLE &&
           newer(f, m) && fw_authentic(m, f->io.capacity);
}

bool fw_offer(fw_install_t *f, const fw_manifest_t *m)
{
    if (!fw_eligible(f, m) || !f->io.begin(f->io.ctx)) return false;
    f->verification_failed = false;
    f->incoming = *m;
    f->offset = 0;
    f->writing = true;
    return true;
}

void fw_cancel(fw_install_t *f)
{
    if (f->writing) f->io.abort(f->io.ctx);
    f->writing = false;
    f->offset = 0;
}

bool fw_feed(fw_install_t *f, uint32_t offset, const uint8_t *bytes, size_t n)
{
    const fw_manifest_t *m = &f->incoming;
    if (!f->writing || offset != f->offset || !bytes || !n || n > FW_CHUNK ||
        n > fw_length(m) - offset) return false;
    if (!f->io.write(f->io.ctx, bytes, n)) {
        fw_cancel(f);
        return false;
    }
    f->offset += n;
    if (f->offset != fw_length(m)) return true;
    if (f->on_verify) f->on_verify();
    if (!matches(f, FW_READ_DOWNLOAD, m)) {
        f->verification_failed = true;
        fw_cancel(f);
        return false;
    }
    f->writing = false;
    f->verification_failed = !(f->io.finish(f->io.ctx) && f->io.seal(f->io.ctx, m) && ready(f, m));
    return !f->verification_failed;
}

bool fw_serve(fw_install_t *f, uint32_t offset, uint8_t *bytes, size_t n)
{
    return f->healthy && !f->restarting && bytes && n && n <= FW_CHUNK &&
           offset < fw_length(&f->running) && n <= fw_length(&f->running) - offset &&
           f->io.read(f->io.ctx, true, offset, bytes, n);
}
