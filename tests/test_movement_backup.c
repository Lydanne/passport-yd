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
    size_t size = movement_backup_size(&log);
    assert(size == MOVEMENT_BACKUP_HEADER_SIZE + 5 * MOVEMENT_CAPACITY);
    assert(movement_backup_write(&log, data, size));
    assert(movement_backup_read(data, size, roundtrip, MOVEMENT_CAPACITY, &count));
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

static void reads_passport_td_heart_backups(void)
{
    // TD v2 with one tagged estimate is the same size as a typed four-entry Yunji v2 file.
    static const uint8_t td_v2[] = {
        0x50, 0x41, 0x53, 0x53, 0x54, 0x44, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00,
        0xaa, 0x3e, 0x6b, 0xce, 0x16, 0x00, 0x00, 0x00, 0x8c, 0xff, 0xff, 0xff,
        0x21, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x37, 0x00, 0x00, 0x00,
    };
    unsigned count;
    assert(movement_backup_read(td_v2, sizeof(td_v2), roundtrip, MOVEMENT_CAPACITY, &count));
    assert(count == 4 && roundtrip[1].stamp == 33 && movement_record_heart(roundtrip[1]).automatic_bpm == 140);
    assert(roundtrip[0].stamp == 22 && roundtrip[2].stamp == 44 && roundtrip[3].stamp == 55);

    static const uint8_t td_v7[] = {
        0x50, 0x41, 0x53, 0x53, 0x54, 0x44, 0x07, 0x00, 0x04, 0x00, 0x00, 0x00,
        0x37, 0x1f, 0x0f, 0xed, 0x58, 0x00, 0x00, 0x00, 0x6b, 0xf7, 0xff, 0xff,
        0x63, 0x00, 0x00, 0x00, 0xff, 0xf0, 0xff, 0xff, 0x6f, 0x00, 0x00, 0x00,
        0x1a, 0xf2, 0xff, 0xff, 0x7b, 0x00, 0x00, 0x00,
    };
    memcpy(roundtrip, td_v7, sizeof(td_v7));
    assert(movement_backup_read((const uint8_t *)roundtrip, sizeof(td_v7), roundtrip, MOVEMENT_CAPACITY, &count));
    assert(count == 4 && roundtrip[0].stamp == 88 && !roundtrip[0].flags);
    movement_heart_record_t saved = movement_record_heart(roundtrip[1]);
    assert(saved.automatic_bpm == 145 && saved.movement_saved && saved.detail_only);
    assert(saved.heart_quality == MOVEMENT_HEART_QUALITY_ESTIMATED);
    assert(movement_record_heart(roundtrip[2]).heart_quality == MOVEMENT_HEART_QUALITY_MISSING);
    movement_heart_record_t candidate = movement_record_heart(roundtrip[3]);
    assert(candidate.automatic_bpm == 140 && candidate.suspected_movement && !candidate.movement_saved);
}

static void preserves_review_on_mixed_backup_import(void)
{
    log = (movement_log_t){0};
    movement_heart_record_t heart = {
        .automatic_bpm = 145, .suspected_movement = true, .movement_saved = true, .detail_only = true,
        .heart_quality = MOVEMENT_HEART_QUALITY_ESTIMATED,
    };
    movement_record_t saved = movement_record_with_heart(50, heart);
    movement_record_t contraction = {50, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG};
    assert(movement_log_append(&log, saved));
    assert(movement_log_append(&log, contraction));
    size_t size = movement_backup_size(&log);
    assert(movement_backup_write(&log, data, size) && data[6] == 8);
    unsigned count;
    assert(movement_backup_read(data, size, (movement_record_t *)data, MOVEMENT_CAPACITY, &count));
    const movement_record_t expected[] = {saved, contraction};
    assert(count == 2 && !memcmp(data, expected, sizeof(expected)));

    heart.movement_saved = false;
    heart.detail_only = false;
    heart.heart_quality = MOVEMENT_HEART_QUALITY_MEASURED;
    roundtrip[0] = movement_record_with_heart(50, heart);
    roundtrip[1] = contraction;
    assert(movement_backup_missing(&log, roundtrip, 2, &count) == MOVEMENT_BACKUP_MERGE_OK && count == 0);
    assert(movement_log_record(&log, 1).flags == saved.flags);
}

static size_t stream_length;

static bool receive_stream(void *context, const uint8_t *chunk, size_t size)
{
    (void)context;
    assert(size <= sizeof(data) - stream_length);
    memcpy(data + stream_length, chunk, size);
    stream_length += size;
    return true;
}

typedef struct {
    const uint8_t *bytes;
    size_t size, offset, largest_read;
} backup_input_t;

static bool receive_bytes(void *context, uint8_t *bytes, size_t size)
{
    backup_input_t *input = context;
    if (size > input->size - input->offset) {
        return false;
    }
    memcpy(bytes, input->bytes + input->offset, size);
    input->offset += size;
    if (size > input->largest_read) {
        input->largest_read = size;
    }
    return true;
}

static movement_backup_bundle_t decode_bundle(const uint8_t *bytes, size_t size)
{
    backup_input_t input = {.bytes = bytes, .size = size};
    movement_backup_bundle_t bundle;
    assert(movement_backup_load(size, receive_bytes, &input, &bundle) == MOVEMENT_BACKUP_LOAD_OK);
    assert(input.offset == size);
    return bundle;
}

static void restores_journals_independently(void)
{
    log = (movement_log_t){0};
    static movement_log_t monitor;
    movement_record_t original = movement_record_with_heart(60, (movement_heart_record_t){
        .automatic_bpm = 154, .suspected_movement = true, .movement_saved = true,
        .heart_quality = MOVEMENT_HEART_QUALITY_ESTIMATED,
    });
    movement_record_t copy = movement_record_as_detail(original);
    copy.stamp = MOVEMENT_DAY + 81;
    assert(movement_log_append(&monitor, original));
    assert(movement_log_append(&log, (movement_record_t){23, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG}));
    assert(movement_log_append(&log, copy));
    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, false, receive_stream, NULL));
    movement_backup_bundle_t bundle = decode_bundle(data, stream_length);
    assert(bundle.detail_count == 2 && bundle.monitor_count == 1);
    assert(bundle.details[0].flags == (MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG));
    assert(bundle.details[1].stamp == copy.stamp && bundle.details[1].flags == copy.flags);
    assert(bundle.monitor[0].stamp == original.stamp && bundle.monitor[0].flags == original.flags);
    movement_backup_free_bundle(&bundle);

    assert(movement_log_undo(&log));
    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, false, receive_stream, NULL));
    bundle = decode_bundle(data, stream_length);
    assert(bundle.detail_count == 1 && bundle.monitor_count == 1);
    movement_backup_free_bundle(&bundle);

    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, true, receive_stream, NULL) && data[6] == 7);
    unsigned entries;
    assert(movement_backup_read(data, stream_length, roundtrip, MOVEMENT_CAPACITY, &entries) && entries == 1);
    assert(roundtrip[0].stamp == original.stamp && roundtrip[0].flags == original.flags);
}

static void distinguishes_the_two_version_eight_formats(void)
{
    // A TD split file can have exactly six payload bytes per entry on average.
    static const uint8_t td[] = {
        0x50, 0x41, 0x53, 0x53, 0x54, 0x44, 0x08, 0x00, 0x04, 0x00, 0x00, 0x00,
        0x70, 0xb3, 0x5f, 0xdb, 0x17, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00,
        0xc0, 0xfe, 0xff, 0xff, 0xb4, 0x00, 0x00, 0x00, 0xc0, 0xf6, 0xff, 0xff,
        0x3c, 0x00, 0x00, 0x00,
    };
    movement_backup_bundle_t bundle = decode_bundle(td, sizeof(td));
    assert(bundle.detail_count == 3 && bundle.monitor_count == 1);
    assert(bundle.details[2].stamp == 180 && movement_record_heart(bundle.details[2]).detail_only);
    movement_record_t original = bundle.monitor[0];
    assert(original.stamp == 60 && movement_record_heart(original).automatic_bpm == 154);
    assert(movement_record_heart(original).heart_quality == MOVEMENT_HEART_QUALITY_ESTIMATED);
    movement_backup_free_bundle(&bundle);

    log = (movement_log_t){0};
    assert(movement_log_append(&log, (movement_record_t){23, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG}));
    assert(movement_log_append(&log, original));
    size_t size = movement_backup_size(&log);
    assert(movement_backup_write(&log, data, size) && data[6] == 8);
    bundle = decode_bundle(data, size);
    assert(bundle.detail_count == 2 && bundle.monitor_count == 1);
    assert(bundle.details[0].flags == (MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG));
    assert(bundle.details[1].stamp == 60 && movement_record_heart(bundle.details[1]).detail_only);
    assert(bundle.monitor[0].flags == original.flags);
    movement_backup_free_bundle(&bundle);
}

typedef struct {
    const movement_backup_bundle_t *bundle;
    unsigned details, monitor;
} scan_check_t;

static bool matches_decoded_record(void *context, movement_record_t record, bool monitor, unsigned index,
                                   bool td_fetal_projection)
{
    scan_check_t *check = context;
    const movement_backup_bundle_t *bundle = check->bundle;
    assert(td_fetal_projection == bundle->td_fetal_projection);
    unsigned *seen = monitor ? &check->monitor : &check->details;
    assert(index == (*seen)++);
    assert(index < (monitor ? bundle->monitor_count : bundle->detail_count));
    movement_record_t expected = monitor ? bundle->monitor[index] : bundle->details[index];
    assert(record.stamp == expected.stamp && record.flags == expected.flags);
    return true;
}

static void verify_scan_matches_bundle(const uint8_t *bytes, size_t size, const movement_backup_bundle_t *bundle)
{
    scan_check_t check = {.bundle = bundle};
    assert(movement_backup_scan(bytes, size, matches_decoded_record, &check));
    assert(check.details == bundle->detail_count && check.monitor == bundle->monitor_count);
}

static void preserves_timed_events_in_full_backups(void)
{
    log = (movement_log_t){0};
    static movement_log_t monitor;
    const movement_record_t expected[] = {
        {10, MOVEMENT_RECORD_STRONG},
        movement_record_with_duration(20, MOVEMENT_FETAL, 0),
        movement_record_with_duration(30, MOVEMENT_CONTRACTION, 5000),
    };
    for (unsigned i = 0; i < sizeof(expected) / sizeof(*expected); ++i) {
        assert(movement_log_append(&log, expected[i]));
    }
    unsigned count;
    size_t size = movement_backup_size(&log);
    assert(movement_backup_write(&log, data, size));
    assert(movement_backup_read(data, size, roundtrip, MOVEMENT_CAPACITY, &count) && count == 3);
    assert(!memcmp(roundtrip, expected, sizeof(expected)));

    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, MOVEMENT_BACKUP_YUNJI, receive_stream, NULL));
    movement_backup_bundle_t bundle = decode_bundle(data, stream_length);
    assert(bundle.detail_count == 3 && !bundle.monitor_count && !memcmp(bundle.details, expected, sizeof(expected)));
    verify_scan_matches_bundle(data, stream_length, &bundle);
    unsigned missing;
    assert(movement_backup_missing(&log, bundle.details, bundle.detail_count, &missing) == MOVEMENT_BACKUP_MERGE_OK);
    assert(!missing);
    movement_backup_free_bundle(&bundle);

    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, MOVEMENT_BACKUP_TD, receive_stream, NULL));
    assert(movement_backup_read(data, stream_length, roundtrip, MOVEMENT_CAPACITY, &count) && count == 2);
    assert(roundtrip[1].stamp == 20 && movement_record_duration(roundtrip[1]) == MOVEMENT_DURATION_UNKNOWN);
}

static void merges_td_projections_by_occurrence(void)
{
    log = (movement_log_t){0};
    static movement_log_t source, monitor;
    const movement_record_t first = movement_record_with_duration(20, MOVEMENT_FETAL, 12);
    const movement_record_t second = movement_record_with_duration(20, MOVEMENT_FETAL, 25);
    const movement_record_t third = movement_record_with_duration(20, MOVEMENT_FETAL, 50);
    assert(movement_log_append(&log, first) && movement_log_append(&log, second));
    assert(movement_log_append(&source, first) && movement_log_append(&source, second));
    assert(movement_log_append(&source, third));

    stream_length = 0;
    assert(movement_backup_stream(&source, &monitor, MOVEMENT_BACKUP_TD, receive_stream, NULL));
    movement_backup_bundle_t bundle = decode_bundle(data, stream_length);
    assert(bundle.td_fetal_projection && bundle.detail_count == 3);
    verify_scan_matches_bundle(data, stream_length, &bundle);
    assert(movement_backup_missing_details(&log, &bundle) == MOVEMENT_BACKUP_MERGE_OK);
    assert(bundle.detail_count == 1 && bundle.details[0].stamp == 20 && bundle.details[0].flags == MOVEMENT_FETAL);
    movement_backup_free_bundle(&bundle);
    assert(movement_record_duration(movement_log_record(&log, 0)) == 25);
    assert(movement_record_duration(movement_log_record(&log, 1)) == 12);

    // A full backup can contain a distinct timed event and a point entry at the same second.
    assert(movement_log_append(&source, (movement_record_t){.stamp = 20, .flags = MOVEMENT_FETAL}));
    stream_length = 0;
    assert(movement_backup_stream(&source, &monitor, MOVEMENT_BACKUP_YUNJI, receive_stream, NULL));
    bundle = decode_bundle(data, stream_length);
    assert(!bundle.td_fetal_projection);
    assert(movement_backup_missing_details(&log, &bundle) == MOVEMENT_BACKUP_MERGE_OK);
    assert(bundle.detail_count == 2 && bundle.details[0].flags == third.flags && bundle.details[1].flags == MOVEMENT_FETAL);
    movement_backup_free_bundle(&bundle);
}

static void writes_td_compatible_details_and_monitor(void)
{
    static movement_log_t monitor;
    log = (movement_log_t){0};
    movement_record_t original = movement_record_with_heart(60, (movement_heart_record_t){
        .automatic_bpm = 154, .suspected_movement = true, .movement_saved = true,
    });
    movement_record_t copy = movement_record_as_detail(original);
    copy.stamp = 82;
    assert(movement_log_append(&monitor, original));
    assert(movement_log_append(&log, (movement_record_t){23, MOVEMENT_RECORD_STRONG}));
    assert(movement_log_append(&log, (movement_record_t){23, MOVEMENT_CONTRACTION}));
    assert(movement_log_append(&log, copy));

    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, MOVEMENT_BACKUP_TD, receive_stream, NULL) && data[6] == 8);
    movement_backup_bundle_t bundle = decode_bundle(data, stream_length);
    assert(bundle.detail_count == 2 && bundle.monitor_count == 1);
    assert(bundle.details[0].stamp == 23 && bundle.details[0].flags == MOVEMENT_FETAL);
    assert(bundle.details[1].stamp == copy.stamp && bundle.details[1].flags == copy.flags);
    assert(bundle.monitor[0].stamp == original.stamp && bundle.monitor[0].flags == original.flags);
    verify_scan_matches_bundle(data, stream_length, &bundle);
    assert(bundle.td_fetal_projection);
    assert(movement_backup_missing_details(&log, &bundle) == MOVEMENT_BACKUP_MERGE_OK && !bundle.detail_count);
    movement_backup_free_bundle(&bundle);

    assert(movement_log_undo(&log));
    stream_length = 0;
    assert(movement_backup_stream(&log, &monitor, MOVEMENT_BACKUP_TD, receive_stream, NULL) && data[6] == 8);
    bundle = decode_bundle(data, stream_length);
    assert(bundle.detail_count == 1 && bundle.monitor_count == 1);
    verify_scan_matches_bundle(data, stream_length, &bundle);
    movement_backup_free_bundle(&bundle);
}

static void write_fixture_word(uint8_t *bytes, uint32_t word)
{
    for (unsigned i = 0; i < 4; ++i) {
        bytes[i] = (uint8_t)(word >> (8 * i));
    }
}

static void receives_full_td_export_in_chunks(void)
{
    // A TD v8 export with 4,096 records per journal. The first manual
    // entry makes one heart tag and its timestamp span two reads.
    static const uint8_t header[] = {
        0x50, 0x41, 0x53, 0x53, 0x54, 0x44, 0x08, 0x00, 0x00, 0x20, 0x00, 0x00, 0x3e, 0xab, 0x7d, 0xef,
    };
    memcpy(data, header, sizeof(header));
    write_fixture_word(data + sizeof(header), 10000);
    size_t length = sizeof(header) + 4;
    for (unsigned i = 1; i < MOVEMENT_CAPACITY; ++i) {
        write_fixture_word(data + length, UINT32_C(0xfffffec0));
        write_fixture_word(data + length + 4, 10000 + i);
        length += 8;
    }
    for (unsigned i = 0; i < MOVEMENT_CAPACITY; ++i) {
        write_fixture_word(data + length, UINT32_C(0xfffff6c0));
        write_fixture_word(data + length + 4, 20000 + i);
        length += 8;
    }

    backup_input_t input = {.bytes = data, .size = length};
    movement_backup_bundle_t bundle;
    assert(movement_backup_load(length, receive_bytes, &input, &bundle) == MOVEMENT_BACKUP_LOAD_OK);
    assert(input.offset == length && input.largest_read <= 1024);
    assert(bundle.detail_count == MOVEMENT_CAPACITY && bundle.monitor_count == MOVEMENT_CAPACITY);
    assert(bundle.details[0].stamp == 10000 && bundle.details[0].flags == MOVEMENT_FETAL);
    assert(bundle.details[MOVEMENT_CAPACITY - 1].stamp == 10000 + MOVEMENT_CAPACITY - 1);
    assert(movement_record_heart(bundle.details[64]).detail_only && bundle.details[64].stamp == 10064);
    assert(bundle.monitor[0].stamp == 20000 && bundle.monitor[MOVEMENT_CAPACITY - 1].stamp == 20000 + MOVEMENT_CAPACITY - 1);
    assert(movement_record_heart(bundle.monitor[0]).movement_saved);
    assert(movement_record_heart(bundle.monitor[0]).automatic_bpm == 154);
    verify_scan_matches_bundle(data, length, &bundle);
    movement_backup_free_bundle(&bundle);

    input = (backup_input_t){.bytes = data, .size = length - 1};
    assert(movement_backup_load(length, receive_bytes, &input, &bundle) == MOVEMENT_BACKUP_LOAD_INCOMPLETE);
    data[12] ^= 1;
    input = (backup_input_t){.bytes = data, .size = length};
    assert(movement_backup_load(length, receive_bytes, &input, &bundle) == MOVEMENT_BACKUP_LOAD_INVALID);
    assert(!bundle.details && !bundle.monitor);
}

int main(void)
{
    preserves_timestamps_and_entry_order();
    rejects_invalid_backups();
    reads_legacy_in_place();
    merges_by_record_occurrence();
    handles_empty_and_wrapped_full_logs();
    reads_passport_td_heart_backups();
    preserves_review_on_mixed_backup_import();
    restores_journals_independently();
    preserves_timed_events_in_full_backups();
    merges_td_projections_by_occurrence();
    distinguishes_the_two_version_eight_formats();
    writes_td_compatible_details_and_monitor();
    receives_full_td_export_in_chunks();
    puts("Movement backup format and idempotent merge: PASS");
}
