#include "board_journal.h"
#include "esp_partition.h"
#include <stddef.h>
#include <string.h>

// Little-endian ESP32-S3 wire format. Each flash page holds four records.
typedef struct {
    uint32_t magic, sequence;
    uint8_t payload[52];
    uint32_t crc;
} record_t;
_Static_assert(sizeof(record_t) == 64, "Journal record size changed");

enum { SECTOR_BYTES = 4096 };
static const uint32_t magic = UINT32_C(0x3147544d); // MTG1
static const esp_partition_t *partition;
static size_t next_offset;
static uint32_t next_sequence;

// Standard reflected CRC-32 over the first 60 bytes, matching zlib.crc32.
static uint32_t checksum(const record_t *record)
{
    const uint8_t *bytes = (const uint8_t *)record;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < offsetof(record_t, crc); ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~crc;
}

static bool erased(const record_t *record)
{
    const uint8_t *bytes = (const uint8_t *)record;
    for (size_t i = 0; i < sizeof(*record); ++i)
        if (bytes[i] != 0xff) return false;
    return true;
}

bool board_journal_open(void)
{
    partition = NULL;
    const esp_partition_t *flash = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "diagnostics");
    if (!flash || flash->erase_size != SECTOR_BYTES || flash->size < 2 * SECTOR_BYTES ||
        flash->size % SECTOR_BYTES) return false;

    // Records never wrap within a sector. Its last valid sequence is enough
    // to order sectors, but skip every dirty slot left by a torn write.
    bool found = false;
    uint32_t newest = 0;
    next_offset = 0;
    for (size_t start = 0; start < flash->size; start += SECTOR_BYTES) {
        record_t batch[8];
        size_t end = 0;
        bool valid = false;
        for (size_t pos = start + SECTOR_BYTES; pos > start && !valid; ) {
            pos -= sizeof(batch);
            if (esp_partition_read(flash, pos, batch, sizeof(batch)) != ESP_OK) return false;
            for (size_t count = sizeof(batch) / sizeof(*batch); count > 0; --count) {
                const record_t *record = &batch[count - 1];
                if (!end && !erased(record)) end = pos + count * sizeof(*record);
                if (record->magic != magic || record->crc != checksum(record)) continue;
                valid = true;
                // The live ring spans far less than half the sequence space.
                uint32_t distance = record->sequence - newest;
                if (!found || (distance && distance <= INT32_MAX)) {
                    found = true;
                    newest = record->sequence;
                    next_offset = end % flash->size;
                }
                break;
            }
        }
    }
    next_sequence = newest + 1;
    partition = flash;
    return true;
}

bool board_journal_append(const uint8_t payload[52])
{
    if (!partition || !payload) return false;
    record_t record = {.magic = magic, .sequence = next_sequence};
    memcpy(record.payload, payload, sizeof(record.payload));
    record.crc = checksum(&record);

    // Erase only when entering the next sector, leaving the latest good
    // record in the preceding sector throughout a power loss. A failed write
    // may already have reached flash, so rescan before choosing another slot.
    record_t check;
    if ((next_offset % SECTOR_BYTES == 0 &&
         esp_partition_erase_range(partition, next_offset, SECTOR_BYTES) != ESP_OK) ||
        esp_partition_write(partition, next_offset, &record, sizeof(record)) != ESP_OK ||
        esp_partition_read(partition, next_offset, &check, sizeof(check)) != ESP_OK ||
        memcmp(&record, &check, sizeof(record)) != 0) {
        partition = NULL;
        return false;
    }
    next_offset = (next_offset + sizeof(record)) % partition->size;
    ++next_sequence;
    return true;
}
