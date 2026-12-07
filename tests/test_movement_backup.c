#include "movement_backup.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static movement_log_t log;
static movement_record_t roundtrip[MOVEMENT_CAPACITY];
static uint8_t data[MOVEMENT_BACKUP_MAX_SIZE];

static void preserves_timestamps_and_entry_order(void)
{
    movement_date_t date = {.year = 2099, .month = 12, .day = 31, .hour = 23,
                            .minute = 59, .second = 59};
    uint32_t last;
    assert(movement_date_encode(date, &last));
    const movement_record_t expected[] = {
        {last, MOVEMENT_CONTRACTION}, {0, 0}, {450, MOVEMENT_RECORD_STRONG},
        {450, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG}, {2, 0},
    };
    for (unsigned i = 0; i < sizeof(expected) / sizeof(*expected); ++i) {
        assert(movement_log_append(&log, expected[i]));
    }

    size_t size = movement_backup_size(&log);
    assert(movement_backup_write(&log, data, size));
    unsigned count;
    assert(movement_backup_read(data, size, roundtrip, MOVEMENT_CAPACITY, &count));
    assert(count == sizeof(expected) / sizeof(*expected));
    assert(memcmp(roundtrip, expected, sizeof(expected)) == 0);

    // The HTTP receiver decodes into the same aligned heap allocation.
    void *buffer = malloc(size);
    assert(buffer);
    memcpy(buffer, data, size);
    assert(movement_backup_read(buffer, size, buffer, MOVEMENT_CAPACITY, &count));
    assert(memcmp(buffer, expected, sizeof(expected)) == 0);
    free(buffer);
}

static void rejects_invalid_backups(void)
{
    unsigned count = 0;
    size_t size = movement_backup_size(&log);
    assert(!movement_backup_read(data, size - 1, roundtrip, MOVEMENT_CAPACITY, &count));
    assert(!movement_backup_read(data, size + 1, roundtrip, MOVEMENT_CAPACITY, &count));
    assert(!movement_backup_read(data, size, roundtrip, 1, &count));
    ++data[6];
    assert(!movement_backup_read(data, size, roundtrip, MOVEMENT_CAPACITY, &count));
    --data[6];
    data[size - 1] ^= 1;
    assert(!movement_backup_read(data, size, roundtrip, MOVEMENT_CAPACITY, &count));

    // Even a file with a valid CRC must contain supported timestamps.
    unsigned slot = movement_slot(log.last_sequence);
    movement_record_t saved = log.slots[slot];
    log.slots[slot].stamp = UINT32_MAX;
    assert(movement_backup_write(&log, data, size));
    assert(!movement_backup_read(data, size, roundtrip, MOVEMENT_CAPACITY, &count));
    log.slots[slot] = saved;
}

static void reads_legacy_in_place(void)
{
    // More than sixteen entries activate the expansion path of a v1 upload.
    static const uint8_t legacy[] = {
        0x50, 0x41, 0x53, 0x53, 0x54, 0x44, 0x01, 0x00, 0x1a, 0x00, 0x00, 0x00,
        0x0c, 0x5e, 0x64, 0xf8, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
        0x05, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00,
        0x08, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00,
        0x0b, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x0d, 0x00, 0x00, 0x00,
        0x0e, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,
        0x11, 0x00, 0x00, 0x00, 0x12, 0x00, 0x00, 0x00, 0x13, 0x00, 0x00, 0x00,
        0x14, 0x00, 0x00, 0x00, 0x15, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00,
        0x17, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x19, 0x00, 0x00, 0x00,
    };
    movement_record_t records[26];
    memcpy(records, legacy, sizeof(legacy));
    unsigned count;
    assert(movement_backup_read((const uint8_t *)records, sizeof(legacy), records, 26, &count));
    assert(count == 26);
    for (unsigned i = 0; i < count; ++i) {
        assert(records[i].stamp == i && !records[i].flags);
    }
}

static void merges_by_record_occurrence(void)
{
    log = (movement_log_t){0};
    assert(movement_log_append(&log, (movement_record_t){40, 0}));
    assert(movement_log_append(&log, (movement_record_t){30, MOVEMENT_CONTRACTION}));
    assert(movement_log_append(&log, (movement_record_t){40, 0}));
    const movement_record_t incoming[] = {
        {10, 0}, {40, 0}, {40, 0}, {30, MOVEMENT_CONTRACTION}, {40, MOVEMENT_CONTRACTION}, {20, 0}, {10, 0},
    };
    const movement_record_t expected[] = {{10, 0}, {40, MOVEMENT_CONTRACTION}, {20, 0}, {10, 0}};
    memcpy(roundtrip, incoming, sizeof(incoming));
    unsigned count;
    assert(movement_backup_missing(&log, roundtrip, 7, &count) == MOVEMENT_BACKUP_MERGE_OK);
    assert(count == 4 && !memcmp(roundtrip, expected, sizeof(expected)));
    for (unsigned i = 0; i < count; ++i) {
        assert(movement_log_append(&log, roundtrip[i]));
    }
    memcpy(roundtrip, incoming, sizeof(incoming));
    assert(movement_backup_missing(&log, roundtrip, 7, &count) == MOVEMENT_BACKUP_MERGE_OK);
    assert(count == 0 && log.count == 7);
}

static void handles_empty_and_wrapped_full_logs(void)
{
    log = (movement_log_t){0};
    unsigned count;
    assert(movement_backup_write(&log, data, MOVEMENT_BACKUP_HEADER_SIZE));
    assert(movement_backup_read(data, MOVEMENT_BACKUP_HEADER_SIZE, roundtrip, 0, &count));
    assert(count == 0);
    for (uint32_t i = 0; i < MOVEMENT_CAPACITY + 5; ++i) {
        assert(movement_log_append(&log, (movement_record_t){i, i % 4}));
    }
    assert(movement_backup_size(&log) == sizeof(data));
    assert(movement_backup_write(&log, data, sizeof(data)));
    assert(movement_backup_read(data, sizeof(data), roundtrip, MOVEMENT_CAPACITY, &count));
    assert(count == MOVEMENT_CAPACITY);
    for (unsigned i = 0; i < count; ++i) {
        assert(roundtrip[i].stamp == i + 5 && roundtrip[i].flags == (i + 5) % 4);
    }
    assert(movement_backup_missing(&log, roundtrip, count, &count) == MOVEMENT_BACKUP_MERGE_OK);
    assert(count == 0);
    roundtrip[0] = (movement_record_t){0};
    assert(movement_backup_missing(&log, roundtrip, 1, &count) == MOVEMENT_BACKUP_MERGE_FULL);
    assert(!count && log.count == MOVEMENT_CAPACITY && log.last_sequence == MOVEMENT_CAPACITY + 5);
}

int main(void)
{
    preserves_timestamps_and_entry_order();
    rejects_invalid_backups();
    reads_legacy_in_place();
    merges_by_record_occurrence();
    handles_empty_and_wrapped_full_logs();
    puts("Movement backup format and idempotent merge: PASS");
}
