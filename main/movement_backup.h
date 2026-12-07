#pragma once

#include "movement_log.h"

enum {
    MOVEMENT_BACKUP_HEADER_SIZE = 16,
    MOVEMENT_BACKUP_MAX_SIZE = MOVEMENT_BACKUP_HEADER_SIZE + sizeof(movement_record_t) * MOVEMENT_CAPACITY,
};

// The backup stores records in insertion order. Timestamp-only backups remain readable.
size_t movement_backup_size(const movement_log_t *log);
bool movement_backup_write(const movement_log_t *log, uint8_t *data, size_t size);
bool movement_backup_read(const uint8_t *data, size_t size, movement_record_t *records,
                          unsigned capacity, unsigned *count);

typedef enum {
    MOVEMENT_BACKUP_MERGE_OK,
    MOVEMENT_BACKUP_MERGE_FULL,
    MOVEMENT_BACKUP_MERGE_NO_MEMORY,
} movement_backup_merge_t;

// Compact the backup in place to the entries missing from the local log.
// Identical timestamp, type and strength in both lists keep the larger occurrence count.
movement_backup_merge_t movement_backup_missing(const movement_log_t *log, movement_record_t *records,
                                                 unsigned count, unsigned *missing);
