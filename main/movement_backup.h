#pragma once

#include "movement_log.h"

enum {
    MOVEMENT_BACKUP_HEADER_SIZE = 16,
    MOVEMENT_BACKUP_MAX_RECORDS = 2 * MOVEMENT_CAPACITY,
    MOVEMENT_BACKUP_MAX_SIZE = MOVEMENT_BACKUP_HEADER_SIZE + 8 * MOVEMENT_BACKUP_MAX_RECORDS,
};

// The backup stores records in insertion order. Earlier Yunji and Passport-TD backups are readable.
size_t movement_backup_size(const movement_log_t *log);
bool movement_backup_write(const movement_log_t *log, uint8_t *data, size_t size);
bool movement_backup_read(const uint8_t *data, size_t size, movement_record_t *records,
                          unsigned capacity, unsigned *count);

typedef struct {
    movement_record_t *details;
    movement_record_t *monitor;
    unsigned detail_count, monitor_count;
    bool monitor_allocated, td_fetal_projection;
} movement_backup_bundle_t;

// Decodes in the received allocation and takes ownership only on success.
size_t movement_backup_buffer_size(const uint8_t header[MOVEMENT_BACKUP_HEADER_SIZE], size_t file_size);
bool movement_backup_read_bundle(uint8_t *data, size_t size, movement_backup_bundle_t *bundle);
void movement_backup_free_bundle(movement_backup_bundle_t *bundle);

typedef bool (*movement_backup_receive_t)(void *context, uint8_t *data, size_t size);
typedef enum {
    MOVEMENT_BACKUP_LOAD_OK, MOVEMENT_BACKUP_LOAD_INVALID,
    MOVEMENT_BACKUP_LOAD_INCOMPLETE, MOVEMENT_BACKUP_LOAD_NO_MEMORY,
} movement_backup_load_t;

// Receive exactly the requested bytes each time. Only a valid file yields an owned bundle.
movement_backup_load_t movement_backup_load(size_t size, movement_backup_receive_t receive, void *context,
                                            movement_backup_bundle_t *bundle);

// Read a validated backup in entry order without allocating a decoded journal.
typedef bool (*movement_backup_visit_t)(void *context, movement_record_t record, bool monitor,
                                        unsigned index, bool td_fetal_projection);
bool movement_backup_scan(const uint8_t *data, size_t size, movement_backup_visit_t visit, void *context);
movement_record_t movement_backup_match_key(movement_record_t record, bool td_fetal_projection);

typedef bool (*movement_backup_send_t)(void *context, const uint8_t *data, size_t size);
typedef enum {
    MOVEMENT_BACKUP_YUNJI, MOVEMENT_BACKUP_TD_HEART, MOVEMENT_BACKUP_TD,
} movement_backup_format_t;

// TD exports project fetal movements into the destination's single record type.
bool movement_backup_stream(const movement_log_t *details, const movement_log_t *monitor,
                            movement_backup_format_t format,
                            movement_backup_send_t send, void *context);

typedef enum {
    MOVEMENT_BACKUP_MERGE_OK,
    MOVEMENT_BACKUP_MERGE_FULL,
    MOVEMENT_BACKUP_MERGE_NO_MEMORY,
} movement_backup_merge_t;

typedef struct {
    uint8_t slots[MOVEMENT_CAPACITY / 8];
    unsigned count;
} movement_backup_reviews_t;

// Compact the backup in place to the entries missing from the local log.
// Identical entries keep the larger occurrence count and preserve local movement review decisions.
movement_backup_merge_t movement_backup_missing(const movement_log_t *log, movement_record_t *records,
                                                 unsigned count, unsigned *missing);
// TD keeps only the start of each manual fetal event. Match that projection without changing local details.
movement_backup_merge_t movement_backup_missing_details(const movement_log_t *log, movement_backup_bundle_t *bundle);
// Carry forward confirmed status for matching monitoring records without creating detail copies.
movement_backup_merge_t movement_backup_missing_monitor(const movement_log_t *log, movement_record_t *records,
                                                         unsigned count, unsigned *missing,
                                                         movement_backup_reviews_t *reviews);
