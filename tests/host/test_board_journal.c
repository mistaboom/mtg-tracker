#include "board_journal.h"
#include "esp_partition.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { SECTOR = 4096, SECTORS = 64, SLOT = 64 };
static uint8_t flash[SECTOR * SECTORS], payload[52];
static esp_partition_t area;
static bool missing, corrupt_write;
static int fail_read, cut_write, cut_erase;
static unsigned erases[SECTORS];

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                               const char *label)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == 0x40 && !strcmp(label, "diagnostics"));
    return missing ? NULL : &area;
}

esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *data, size_t size)
{
    assert(partition == &area && offset + size <= area.size);
    if (fail_read > 0 && --fail_read == 0) return ESP_FAIL;
    memcpy(data, flash + offset, size);
    return ESP_OK;
}

esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *data, size_t size)
{
    assert(partition == &area && offset + size <= area.size && size == SLOT && offset % SLOT == 0);
    for (size_t i = 0; i < size; ++i) assert(flash[offset + i] == 0xff);
    memcpy(flash + offset, data, cut_write < 0 ? size : (size_t)cut_write);
    if (corrupt_write) flash[offset + 9] ^= 1;
    return cut_write < 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size)
{
    assert(partition == &area && offset + size <= area.size && size == SECTOR && offset % SECTOR == 0);
    ++erases[offset / SECTOR];
    memset(flash + offset, 0xff, cut_erase < 0 ? size : (size_t)cut_erase);
    return cut_erase < 0 ? ESP_OK : ESP_FAIL;
}

static void fresh(unsigned sectors)
{
    area = (esp_partition_t){.size = sectors * SECTOR, .erase_size = SECTOR};
    memset(flash, 0xff, area.size);
    memset(erases, 0, sizeof(erases));
    missing = corrupt_write = false;
    fail_read = 0;
    cut_write = cut_erase = -1;
}

static uint32_t word(size_t offset)
{
    uint32_t value;
    memcpy(&value, flash + offset, sizeof(value));
    return value;
}

// Independent expected checksums from Python zlib.crc32 on MTG1, a
// little-endian sequence number, and payload bytes 0 through 51.
static void check_record(size_t offset, uint32_t sequence, uint32_t crc)
{
    assert(!memcmp(flash + offset, "MTG1", 4));
    assert(word(offset + 4) == sequence);
    assert(!memcmp(flash + offset + 8, payload, sizeof(payload)));
    assert(word(offset + 60) == crc);
}

static void test_failures(void)
{
    fresh(2);
    assert(!board_journal_append(payload));
    missing = true;
    assert(!board_journal_open());
    missing = false;
    area.erase_size = 512;
    assert(!board_journal_open());
    area.erase_size = SECTOR;
    area.size = SECTOR;
    assert(!board_journal_open());
    area.size = 2 * SECTOR - 1;
    assert(!board_journal_open());
    area.size = 2 * SECTOR;
    assert(board_journal_open());
    assert(!board_journal_append(NULL));
    assert(board_journal_append(payload));
    fail_read = 3;
    assert(!board_journal_open());
    assert(!board_journal_append(payload));
    assert(board_journal_open());
    corrupt_write = true;
    assert(!board_journal_append(payload));
    corrupt_write = false;
    assert(board_journal_open());
    fail_read = 1; // The write completed before verification failed.
    assert(!board_journal_append(payload));
    assert(board_journal_open());
    assert(board_journal_append(payload));
    check_record(0, 1, 0xb1d0de33);
    check_record(2 * SLOT, 2, 0x976fea4a);
    check_record(3 * SLOT, 3, 0x8afaf99d);
    assert(erases[0] == 1);
}

static void test_torn_records(void)
{
    for (int cut = 0; cut <= SLOT; ++cut) {
        fresh(2);
        assert(board_journal_open());
        assert(board_journal_append(payload));
        cut_write = cut;
        assert(!board_journal_append(payload));
        cut_write = -1;
        assert(!board_journal_append(payload));
        assert(board_journal_open());
        assert(board_journal_append(payload));
        check_record(0, 1, 0xb1d0de33);
        if (cut == SLOT) {
            check_record(SLOT, 2, 0x976fea4a);
            check_record(2 * SLOT, 3, 0x8afaf99d);
        } else {
            check_record(cut ? 2 * SLOT : SLOT, 2, 0x976fea4a);
        }
    }
}

static void test_torn_rotation(void)
{
    fresh(2);
    assert(board_journal_open());
    for (int i = 0; i < 128; ++i) assert(board_journal_append(payload));
    uint8_t saved[2 * SECTOR];
    memcpy(saved, flash, sizeof(saved));
    for (int cut = 0; cut <= SECTOR; ++cut) {
        memcpy(flash, saved, sizeof(saved));
        assert(board_journal_open());
        cut_erase = cut;
        assert(!board_journal_append(payload));
        cut_erase = -1;
        assert(board_journal_open());
        assert(board_journal_append(payload));
        assert(!memcmp(flash + SECTOR, saved + SECTOR, SECTOR));
        check_record(0, 129, 0xa0d107bb);
    }
}

static void test_wrap(void)
{
    fresh(SECTORS);
    assert(board_journal_open());
    for (unsigned i = 0; i < 3 * sizeof(flash) / SLOT; ++i) {
        if (i % 137 == 0) assert(board_journal_open());
        assert(board_journal_append(payload));
        assert(word((i * SLOT) % sizeof(flash) + 4) == i + 1);
    }
    for (unsigned i = 0; i < SECTORS; ++i) assert(erases[i] == 3);

    // Place the last pre-wrap record at the physical end too. The following
    // zero must win even though the scanner sees UINT32_MAX later.
    fresh(2);
    size_t end = area.size - SLOT;
    memset(flash + end, 0xff, SLOT);
    memcpy(flash + end, "MTG1", 4);
    memcpy(flash + end + 8, payload, sizeof(payload));
    const uint32_t crc = 0x80729752;
    memcpy(flash + end + 60, &crc, 4);
    assert(board_journal_open());
    assert(board_journal_append(payload));
    check_record(0, 0, 0xac45cde4);
    assert(board_journal_open());
    assert(board_journal_append(payload));
    check_record(SLOT, 1, 0xb1d0de33);
}

int main(void)
{
    for (unsigned i = 0; i < sizeof(payload); ++i) payload[i] = (uint8_t)i;
    test_failures();
    test_torn_records();
    test_torn_rotation();
    test_wrap();
    puts("Journal passed write and erase cuts, read failures, CRC checks, wear rotation and sequence wrap.");
}
