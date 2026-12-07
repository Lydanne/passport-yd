#include "movement_backup.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t magic[] = {'P', 'A', 'S', 'S', 'T', 'D'};
enum { VERSION_LEGACY = 1, VERSION_TYPED = 2, LEGACY_BYTES = 4, RECORD_BYTES = 5 };

static uint32_t read_u32(const uint8_t *in)
{
    return (uint32_t)in[0] | (uint32_t)in[1] << 8 |
           (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24;
}

static void write_u32(uint8_t *out, uint32_t value)
{
    for (unsigned byte = 0; byte < 4; ++byte) {
        out[byte] = (uint8_t)(value >> (byte * 8));
    }
}

static uint32_t crc32(const uint8_t *data, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
        }
    }
    return ~crc;
}

static movement_record_t in_entry_order(const movement_log_t *log, unsigned index)
{
    return movement_log_record(log, log->count - 1 - index);
}

size_t movement_backup_size(const movement_log_t *log)
{
    return MOVEMENT_BACKUP_HEADER_SIZE + RECORD_BYTES * log->count;
}

bool movement_backup_write(const movement_log_t *log, uint8_t *data, size_t size)
{
    if (log->count > MOVEMENT_CAPACITY || size != movement_backup_size(log)) {
        return false;
    }
    uint8_t *payload = data + MOVEMENT_BACKUP_HEADER_SIZE;
    memcpy(data, magic, sizeof(magic));
    data[6] = VERSION_TYPED;
    data[7] = 0;
    write_u32(data + 8, log->count);
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = in_entry_order(log, i);
        write_u32(payload + RECORD_BYTES * i, record.stamp);
        payload[RECORD_BYTES * i + 4] = record.flags;
    }
    write_u32(data + 12, crc32(payload, size - MOVEMENT_BACKUP_HEADER_SIZE));
    return true;
}

bool movement_backup_read(const uint8_t *data, size_t size, movement_record_t *records,
                          unsigned capacity, unsigned *count)
{
    if (size < MOVEMENT_BACKUP_HEADER_SIZE || memcmp(data, magic, sizeof(magic))) {
        return false;
    }
    unsigned width;
    switch (data[6]) {
    case VERSION_LEGACY: width = LEGACY_BYTES; break;
    case VERSION_TYPED: width = RECORD_BYTES; break;
    default: return false;
    }
    uint32_t entries = read_u32(data + 8);
    if (entries > MOVEMENT_CAPACITY || entries > capacity ||
        size != MOVEMENT_BACKUP_HEADER_SIZE + width * entries) {
        return false;
    }
    const uint8_t *payload = data + MOVEMENT_BACKUP_HEADER_SIZE;
    if (crc32(payload, size - MOVEMENT_BACKUP_HEADER_SIZE) != read_u32(data + 12)) {
        return false;
    }
    if (width == LEGACY_BYTES && (const void *)records == data) {
        // In an in-place legacy decode, leave room for the new flags bytes so
        // expanding records cannot overwrite entries still to be read.
        uint8_t *packed = (uint8_t *)records + (RECORD_BYTES - LEGACY_BYTES) * entries;
        memmove(packed, payload, width * entries);
        payload = packed;
    }
    for (unsigned i = 0; i < entries; ++i) {
        movement_record_t record = {
            .stamp = read_u32(payload + width * i),
            .flags = width == RECORD_BYTES ? payload[width * i + 4] : 0,
        };
        if (!movement_record_valid(record)) {
            return false;
        }
        records[i] = record;
    }
    *count = entries;
    return true;
}

static int compare_records(const void *a, const void *b)
{
    const movement_record_t *left = a, *right = b;
    if (left->stamp != right->stamp) {
        return left->stamp > right->stamp ? 1 : -1;
    }
    return (int)left->flags - right->flags;
}

static unsigned record_lower_bound(const movement_record_t *sorted, unsigned count, movement_record_t record)
{
    unsigned first = 0;
    while (first < count) {
        unsigned mid = first + (count - first) / 2;
        if (compare_records(&sorted[mid], &record) < 0) {
            first = mid + 1;
        } else {
            count = mid;
        }
    }
    return first;
}

movement_backup_merge_t movement_backup_missing(const movement_log_t *log, movement_record_t *records,
                                                 unsigned count, unsigned *missing)
{
    *missing = 0;
    if (!count || !log->count) {
        *missing = count;
        return count <= MOVEMENT_CAPACITY ? MOVEMENT_BACKUP_MERGE_OK : MOVEMENT_BACKUP_MERGE_FULL;
    }

    movement_record_t *sorted = malloc(log->count * sizeof(*sorted));
    uint16_t *matched = calloc(log->count, sizeof(*matched));
    if (!sorted || !matched) {
        free(sorted);
        free(matched);
        return MOVEMENT_BACKUP_MERGE_NO_MEMORY;
    }
    for (unsigned i = 0; i < log->count; ++i) {
        sorted[i] = in_entry_order(log, i);
    }
    qsort(sorted, log->count, sizeof(*sorted), compare_records);

    unsigned added = 0;
    for (unsigned i = 0; i < count; ++i) {
        movement_record_t record = records[i];
        unsigned first = record_lower_bound(sorted, log->count, record);
        if (first < log->count) {
            unsigned next = first + matched[first];
            if (next < log->count && compare_records(&sorted[next], &record) == 0) {
                ++matched[first];
                continue;
            }
        }
        records[added++] = record;
    }
    free(matched);
    free(sorted);

    if (added > MOVEMENT_CAPACITY - log->count || added > UINT32_MAX - log->last_sequence) {
        return MOVEMENT_BACKUP_MERGE_FULL;
    }
    *missing = added;
    return MOVEMENT_BACKUP_MERGE_OK;
}
