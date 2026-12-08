#include "movement_backup.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t magic[] = {'P', 'A', 'S', 'S', 'T', 'D'};
enum {
    VERSION_LEGACY = 1, VERSION_TYPED = 2, TD_MOTION_VERSION = 3, TD_REVIEWED_VERSION = 4,
    TD_DETAIL_ONLY_VERSION = 5, TD_HEART_STATUS_VERSION = 6, TD_HEART_ESTIMATED_VERSION = 7,
    VERSION_TYPED_HEART = 8, VERSION_SEPARATE = 9, LEGACY_BYTES = 4, TYPED_BYTES = 5, HEART_BYTES = 6,
};
#define TD_AUTOMATIC_FIELD UINT32_C(0xffffff00)
#define TD_DETAIL_ONLY_FIELD UINT32_C(0xfffffe00)
#define TD_HEART_STATUS_FIELD UINT32_C(0xfffff000)
#define TD_HEART_STATUS_MASK UINT32_C(0xfffff800)

_Static_assert(HEART_BYTES == sizeof(movement_record_t), "The in-place decoder uses six-byte records");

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

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
        }
    }
    return crc;
}

static uint32_t crc32(const uint8_t *data, size_t size)
{
    return ~crc32_update(UINT32_MAX, data, size);
}

static movement_record_t in_entry_order(const movement_log_t *log, unsigned index)
{
    return movement_log_record(log, log->count - 1 - index);
}

static unsigned record_width(const movement_log_t *log)
{
    for (unsigned i = 0; i < log->count; ++i) {
        if (movement_record_is_heart(in_entry_order(log, i))) {
            return HEART_BYTES;
        }
    }
    return TYPED_BYTES;
}

size_t movement_backup_size(const movement_log_t *log)
{
    return MOVEMENT_BACKUP_HEADER_SIZE + record_width(log) * log->count;
}

bool movement_backup_write(const movement_log_t *log, uint8_t *data, size_t size)
{
    if (log->count > MOVEMENT_CAPACITY) {
        return false;
    }
    unsigned width = record_width(log);
    if (size != MOVEMENT_BACKUP_HEADER_SIZE + width * log->count) {
        return false;
    }
    uint8_t *payload = data + MOVEMENT_BACKUP_HEADER_SIZE;
    memcpy(data, magic, sizeof(magic));
    data[6] = width == HEART_BYTES ? VERSION_TYPED_HEART : VERSION_TYPED;
    data[7] = 0;
    write_u32(data + 8, log->count);
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = in_entry_order(log, i);
        uint8_t *entry = payload + width * i;
        write_u32(entry, record.stamp);
        entry[4] = (uint8_t)record.flags;
        if (width == HEART_BYTES) {
            entry[5] = record.flags >> 8;
        }
    }
    write_u32(data + 12, crc32(payload, size - MOVEMENT_BACKUP_HEADER_SIZE));
    return true;
}

static bool typed_payload_valid(const uint8_t *payload, size_t size, unsigned entries)
{
    if (size != TYPED_BYTES * entries) {
        return false;
    }
    for (unsigned i = 0; i < entries; ++i) {
        const uint8_t *entry = payload + TYPED_BYTES * i;
        if (entry[4] > MOVEMENT_RECORD_FLAGS || !movement_stamp_valid(read_u32(entry))) {
            return false;
        }
    }
    return true;
}

static bool packed_payload_valid(const uint8_t *payload, size_t size, unsigned entries)
{
    if (size != HEART_BYTES * entries) {
        return false;
    }
    for (unsigned i = 0; i < entries; ++i) {
        const uint8_t *entry = payload + HEART_BYTES * i;
        movement_record_t record = {.stamp = read_u32(entry), .flags = entry[4] | (uint16_t)entry[5] << 8};
        if (!movement_record_valid(record)) {
            return false;
        }
    }
    return true;
}

static bool read_fixed_records(const uint8_t *payload, unsigned width, unsigned entries,
                               movement_record_t *records, bool in_place)
{
    if (in_place) {
        // Expand from the end once the packed payload starts at the output.
        memmove(records, payload, width * entries);
        payload = (const uint8_t *)records;
    }
    for (unsigned i = entries; i > 0; --i) {
        const uint8_t *entry = payload + width * (i - 1);
        movement_record_t record = {.stamp = read_u32(entry)};
        if (width > LEGACY_BYTES) {
            record.flags = entry[4];
        }
        if (width == HEART_BYTES) {
            record.flags |= (uint16_t)entry[5] << 8;
        }
        if (!movement_record_valid(record)) {
            return false;
        }
        records[i - 1] = record;
    }
    return true;
}

static bool read_td_heart_records(const uint8_t *payload, size_t size, unsigned entries, uint8_t version,
                                  movement_record_t *records, bool in_place)
{
    if (size < 4 * entries || size > 8 * entries) {
        return false;
    }
    // TD interleaves optional words with timestamps. For an in-place decode,
    // compact the stamps first and expand them with their flags after parsing.
    uint16_t *heart_data = in_place && entries ? malloc(entries * sizeof(*heart_data)) : NULL;
    if (in_place && entries && !heart_data) {
        return false;
    }
    uint8_t *stamps = (uint8_t *)records;
    size_t offset = 0;
    bool valid = true;
    for (unsigned i = 0; i < entries; ++i) {
        if (size - offset < 4) {
            valid = false;
            break;
        }
        uint32_t stamp = read_u32(payload + offset);
        offset += 4;
        uint16_t data = 0;
        uint32_t tag = stamp & TD_AUTOMATIC_FIELD;
        bool detail_only = version >= TD_DETAIL_ONLY_VERSION && tag == TD_DETAIL_ONLY_FIELD;
        bool heart_status = version >= TD_HEART_STATUS_VERSION && (stamp & TD_HEART_STATUS_MASK) == TD_HEART_STATUS_FIELD;
        if (tag == TD_AUTOMATIC_FIELD || detail_only || heart_status) {
            data = heart_status ? (uint16_t)(stamp & ~TD_HEART_STATUS_MASK) : (uint8_t)stamp;
            if (!data || size - offset < 4) {
                valid = false;
                break;
            }
            if (detail_only) {
                data |= MOVEMENT_RECORD_DETAIL_ONLY;
            }
            stamp = read_u32(payload + offset);
            offset += 4;
        }
        movement_record_t record = movement_record_from_data(stamp, data);
        movement_heart_record_t heart = movement_record_heart(record);
        if (!movement_record_valid(record) || (heart.suspected_movement && version < TD_MOTION_VERSION) ||
            (heart.movement_saved && version < TD_REVIEWED_VERSION) ||
            (heart.heart_quality != MOVEMENT_HEART_QUALITY_UNSPECIFIED) != heart_status ||
            (heart.heart_quality == MOVEMENT_HEART_QUALITY_ESTIMATED && version < TD_HEART_ESTIMATED_VERSION)) {
            valid = false;
            break;
        }
        if (in_place) {
            write_u32(stamps + LEGACY_BYTES * i, stamp);
            heart_data[i] = data;
        } else {
            records[i] = record;
        }
    }
    valid = valid && offset == size;
    if (valid && in_place) {
        for (unsigned i = entries; i > 0; --i) {
            records[i - 1] = movement_record_from_data(read_u32(stamps + LEGACY_BYTES * (i - 1)), heart_data[i - 1]);
        }
    }
    free(heart_data);
    return valid;
}

bool movement_backup_read(const uint8_t *data, size_t size, movement_record_t *records,
                          unsigned capacity, unsigned *count)
{
    if (size < MOVEMENT_BACKUP_HEADER_SIZE || size > MOVEMENT_BACKUP_MAX_SIZE ||
        memcmp(data, magic, sizeof(magic)) || data[7]) {
        return false;
    }
    uint8_t version = data[6];
    uint32_t entries = read_u32(data + 8);
    if (entries > MOVEMENT_CAPACITY || entries > capacity) {
        return false;
    }
    const uint8_t *payload = data + MOVEMENT_BACKUP_HEADER_SIZE;
    size_t payload_size = size - MOVEMENT_BACKUP_HEADER_SIZE;
    if (crc32(payload, payload_size) != read_u32(data + 12)) {
        return false;
    }
    bool in_place = (const void *)records == data;
    bool valid = false;
    if (version == VERSION_LEGACY) {
        valid = payload_size == LEGACY_BYTES * entries &&
                read_fixed_records(payload, LEGACY_BYTES, entries, records, in_place);
    } else if (version == VERSION_TYPED_HEART) {
        valid = payload_size == HEART_BYTES * entries &&
                read_fixed_records(payload, HEART_BYTES, entries, records, in_place);
    } else if (version == VERSION_TYPED && typed_payload_valid(payload, payload_size, entries)) {
        // The two apps share version 2. TD's marker words fail the typed timestamp/flag checks.
        valid = read_fixed_records(payload, TYPED_BYTES, entries, records, in_place);
    } else if (version >= VERSION_TYPED && version <= TD_HEART_ESTIMATED_VERSION) {
        valid = read_td_heart_records(payload, payload_size, entries, version, records, in_place);
    }
    if (!valid) {
        return false;
    }
    *count = entries;
    return true;
}

size_t movement_backup_buffer_size(const uint8_t header[MOVEMENT_BACKUP_HEADER_SIZE], size_t file_size)
{
    if (file_size < MOVEMENT_BACKUP_HEADER_SIZE || file_size > MOVEMENT_BACKUP_MAX_SIZE ||
        memcmp(header, magic, sizeof(magic)) || header[7] ||
        header[6] < VERSION_LEGACY || header[6] > VERSION_SEPARATE) {
        return 0;
    }
    uint32_t count = read_u32(header + 8);
    if (header[6] == VERSION_SEPARATE) {
        unsigned details = (uint16_t)count, monitor = count >> 16;
        if (details > MOVEMENT_CAPACITY || monitor > MOVEMENT_CAPACITY) {
            return 0;
        }
        count = details + monitor;
    }
    if (count > MOVEMENT_BACKUP_MAX_RECORDS || count * LEGACY_BYTES > file_size - MOVEMENT_BACKUP_HEADER_SIZE) {
        return 0;
    }
    size_t decoded_size = count * sizeof(movement_record_t);
    return file_size > decoded_size ? file_size : decoded_size;
}

bool movement_backup_read_bundle(uint8_t *data, size_t size, movement_backup_bundle_t *bundle)
{
    if (size < MOVEMENT_BACKUP_HEADER_SIZE || size > MOVEMENT_BACKUP_MAX_SIZE ||
        memcmp(data, magic, sizeof(magic)) || data[7]) {
        return false;
    }
    const uint8_t version = data[6];
    const uint8_t *payload = data + MOVEMENT_BACKUP_HEADER_SIZE;
    size_t payload_size = size - MOVEMENT_BACKUP_HEADER_SIZE;
    uint32_t count = read_u32(data + 8);
    if (crc32(payload, payload_size) != read_u32(data + 12)) {
        return false;
    }
    movement_record_t *records = (movement_record_t *)data;
    movement_backup_bundle_t result = {.details = records};
    if (version == VERSION_SEPARATE) {
        unsigned details = (uint16_t)count, monitor = count >> 16;
        if (details > MOVEMENT_CAPACITY || monitor > MOVEMENT_CAPACITY ||
            payload_size != (details + monitor) * HEART_BYTES ||
            !read_fixed_records(payload, HEART_BYTES, details + monitor, records, true)) {
            return false;
        }
        for (unsigned i = 0; i < details + monitor; ++i) {
            movement_record_t record = records[i];
            bool automatic = movement_record_is_heart(record);
            movement_heart_record_t heart = movement_record_heart(record);
            if (i < details ? automatic && (!heart.detail_only || !heart.movement_saved) :
                !automatic || heart.detail_only) {
                return false;
            }
        }
        result.detail_count = details;
        result.monitor_count = monitor;
        result.monitor = records + details;
    } else if (version == VERSION_TYPED_HEART &&
               (count > MOVEMENT_CAPACITY || !packed_payload_valid(payload, payload_size, count))) {
        // TD's version 8 is a tagged stream with details first. Its marker
        // words cannot pass the earlier fixed-width Yunji format checks.
        if (count > MOVEMENT_BACKUP_MAX_RECORDS ||
            !read_td_heart_records(payload, payload_size, count, version, records, true)) {
            return false;
        }
        unsigned split = count;
        for (unsigned i = 0; i < count; ++i) {
            movement_record_t record = records[i];
            movement_heart_record_t heart = movement_record_heart(record);
            if (movement_record_is_heart(record) && !heart.detail_only) {
                if (split == count) {
                    split = i;
                }
            } else {
                if (split != count) {
                    return false;
                }
                if (movement_record_visible_in_details(record)) {
                    records[result.detail_count++] = movement_record_is_heart(record) ?
                        movement_record_as_detail(record) : record;
                }
            }
        }
        result.monitor_count = count - split;
        result.monitor = records + split;
        if (split > MOVEMENT_CAPACITY || !result.monitor_count || result.monitor_count > MOVEMENT_CAPACITY) {
            return false;
        }
    } else {
        unsigned entries;
        if (!movement_backup_read(data, size, records, MOVEMENT_CAPACITY, &entries)) {
            return false;
        }
        unsigned samples = 0;
        for (unsigned i = 0; i < entries; ++i) {
            samples += movement_record_is_heart(records[i]) && !movement_record_heart(records[i]).detail_only;
        }
        if (samples) {
            result.monitor = malloc(samples * sizeof(*result.monitor));
            if (!result.monitor) {
                return false;
            }
            result.monitor_allocated = true;
        }
        for (unsigned i = 0; i < entries; ++i) {
            movement_record_t record = records[i];
            if (movement_record_is_heart(record) && !movement_record_heart(record).detail_only) {
                result.monitor[result.monitor_count++] = record;
            }
            if (movement_record_visible_in_details(record)) {
                records[result.detail_count++] = movement_record_is_heart(record) ?
                    movement_record_as_detail(record) : record;
            }
        }
    }
    *bundle = result;
    return true;
}

void movement_backup_free_bundle(movement_backup_bundle_t *bundle)
{
    if (bundle->monitor_allocated) {
        free(bundle->monitor);
    }
    free(bundle->details);
    *bundle = (movement_backup_bundle_t){0};
}

typedef struct {
    uint32_t crc;
    movement_backup_send_t send;
    void *context;
} backup_stream_t;

static bool stream_records(const movement_log_t *log, bool td, backup_stream_t *stream)
{
    uint8_t chunk[512];
    size_t used = 0;
    unsigned width = td ? 8 : HEART_BYTES;
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = in_entry_order(log, i);
        if (td) {
            movement_heart_record_t heart = movement_record_heart(record);
            uint32_t tag = heart.heart_quality == MOVEMENT_HEART_QUALITY_UNSPECIFIED ?
                TD_AUTOMATIC_FIELD : TD_HEART_STATUS_FIELD;
            write_u32(chunk + used, tag | movement_record_automatic_data(record));
            write_u32(chunk + used + 4, record.stamp);
        } else {
            write_u32(chunk + used, record.stamp);
            chunk[used + 4] = (uint8_t)record.flags;
            chunk[used + 5] = record.flags >> 8;
        }
        used += width;
        if (sizeof(chunk) - used < width || i + 1 == log->count) {
            if (stream->send) {
                if (!stream->send(stream->context, chunk, used)) {
                    return false;
                }
            } else {
                stream->crc = crc32_update(stream->crc, chunk, used);
            }
            used = 0;
        }
    }
    return true;
}

bool movement_backup_stream(const movement_log_t *details, const movement_log_t *monitor, bool td,
                            movement_backup_send_t send, void *context)
{
    backup_stream_t stream = {.crc = UINT32_MAX};
    if ((!td && !stream_records(details, false, &stream)) || !stream_records(monitor, td, &stream)) {
        return false;
    }
    uint8_t header[MOVEMENT_BACKUP_HEADER_SIZE] = {0};
    memcpy(header, magic, sizeof(magic));
    header[6] = td ? TD_HEART_ESTIMATED_VERSION : VERSION_SEPARATE;
    write_u32(header + 8, td ? monitor->count : details->count | (uint32_t)monitor->count << 16);
    write_u32(header + 12, ~stream.crc);
    if (!send(context, header, sizeof(header))) {
        return false;
    }
    stream.send = send;
    stream.context = context;
    return (td || stream_records(details, false, &stream)) && stream_records(monitor, td, &stream);
}

static movement_record_t match_record(movement_record_t record)
{
    if (!movement_record_is_heart(record)) {
        return record;
    }
    movement_heart_record_t heart = movement_record_heart(record);
    heart.movement_saved = false;
    heart.detail_only = false;
    if (heart.heart_quality != MOVEMENT_HEART_QUALITY_MISSING) {
        heart.heart_quality = MOVEMENT_HEART_QUALITY_UNSPECIFIED;
    }
    return movement_record_with_heart(record.stamp, heart);
}

static unsigned match_bucket(movement_record_t record)
{
    uint32_t hash = record.stamp * UINT32_C(2654435761) ^ (record.flags * UINT32_C(2246822519));
    return (hash ^ (hash >> 16)) & 511;
}

static bool confirmed_movement(movement_record_t record)
{
    return movement_record_heart(record).movement_saved;
}

static movement_backup_merge_t merge_missing(const movement_log_t *log, movement_record_t *records,
                                             unsigned count, unsigned *missing, movement_backup_reviews_t *reviews)
{
    *missing = 0;
    if (count > MOVEMENT_CAPACITY) {
        return MOVEMENT_BACKUP_MERGE_FULL;
    }
    unsigned added = count;
    if (count && log->count) {
        // Index the smaller input records without copying either journal. Match
        // each occurrence once, leaving the unmatched entries in input order.
        uint16_t *next = malloc(count * sizeof(*next));
        if (!next) {
            return MOVEMENT_BACKUP_MERGE_NO_MEMORY;
        }
        uint16_t buckets[512] = {0};
        for (unsigned i = count; i > 0; --i) {
            unsigned bucket = match_bucket(match_record(records[i - 1]));
            next[i - 1] = buckets[bucket];
            buckets[bucket] = i;
        }
        unsigned passes = reviews ? 2 : 1;
        for (unsigned pass = 0; pass < passes; ++pass) {
            for (unsigned i = 0; i < log->count; ++i) {
                movement_record_t entry = in_entry_order(log, i);
                bool local_saved = reviews && confirmed_movement(entry);
                if (reviews && local_saved != (pass == 0)) {
                    continue;
                }
                movement_record_t local = match_record(entry);
                uint16_t *link = &buckets[match_bucket(local)], *match = NULL;
                while (*link) {
                    unsigned index = *link - 1;
                    movement_record_t incoming = match_record(records[index]);
                    if (local.stamp == incoming.stamp && local.flags == incoming.flags) {
                        if (!match) {
                            match = link;
                        }
                        // Match confirmed monitoring entries first so a reversed pair of
                        // otherwise identical duplicates keeps its saved count.
                        if (!local_saved || confirmed_movement(records[index])) {
                            match = link;
                            break;
                        }
                    }
                    link = &next[index];
                }
                if (match) {
                    unsigned index = *match - 1;
                    *match = next[index];
                    next[index] = UINT16_MAX;
                    if (reviews && !local_saved && confirmed_movement(records[index])) {
                        unsigned slot = movement_slot(log->last_sequence - (log->count - 1 - i));
                        reviews->slots[slot / 8] |= UINT8_C(1) << (slot % 8);
                        ++reviews->count;
                    }
                }
            }
        }
        added = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (next[i] != UINT16_MAX) {
                records[added++] = records[i];
            }
        }
        free(next);
    }
    if (added > MOVEMENT_CAPACITY - log->count || added > UINT32_MAX - log->last_sequence) {
        return MOVEMENT_BACKUP_MERGE_FULL;
    }
    *missing = added;
    return MOVEMENT_BACKUP_MERGE_OK;
}

movement_backup_merge_t movement_backup_missing(const movement_log_t *log, movement_record_t *records,
                                                 unsigned count, unsigned *missing)
{
    return merge_missing(log, records, count, missing, NULL);
}

movement_backup_merge_t movement_backup_missing_monitor(const movement_log_t *log, movement_record_t *records,
                                                         unsigned count, unsigned *missing,
                                                         movement_backup_reviews_t *reviews)
{
    *reviews = (movement_backup_reviews_t){0};
    return merge_missing(log, records, count, missing, reviews);
}
