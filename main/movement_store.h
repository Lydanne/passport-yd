#pragma once

#include "movement_log.h"
#include "movement_settings.h"
#include "esp_err.h"

esp_err_t movement_store_open(movement_log_t *log);
esp_err_t movement_store_get_clock(uint32_t *stamp);
esp_err_t movement_store_set_clock(uint32_t stamp);
// The output uses defaults when settings are absent or cannot be loaded.
esp_err_t movement_store_get_settings(movement_settings_t *settings);
esp_err_t movement_store_set_settings(movement_settings_t settings);
esp_err_t movement_store_append(movement_log_t *log, movement_record_t record);
esp_err_t movement_store_undo(movement_log_t *log);
esp_err_t movement_store_update_time(movement_log_t *log, uint32_t sequence, uint32_t stamp);
esp_err_t movement_store_delete(movement_log_t *log, uint32_t sequence);
// Erase all records and keep clock and settings. Startup resumes an interrupted clear.
esp_err_t movement_store_clear(movement_log_t *log);
// Finish separating the old mixed journal after monitoring records are durable.
esp_err_t movement_store_keep_details(movement_log_t *log);
esp_err_t movement_store_read_early_monitor(movement_record_t records[MOVEMENT_LEGACY_HEART_CAPACITY], unsigned *count);
esp_err_t movement_store_remove_early_monitor(void);
// Atomically append a validated batch that fits without overwriting existing entries.
esp_err_t movement_store_import(movement_log_t *log, const movement_record_t *records, unsigned count);
// Remove only the appended tail of an uncommitted two-journal import.
esp_err_t movement_store_rollback_append(movement_log_t *log, uint32_t before, unsigned count);

// Transaction layout used by TD's separate monitoring partition.
enum { MOVEMENT_TD_IMPORT_PREPARED = 1, MOVEMENT_TD_IMPORT_COMMITTED = 2 };
typedef struct {
    uint32_t phase;
    uint32_t details_before, details_count;
    uint32_t monitor_before, monitor_count;
} movement_td_import_t;

esp_err_t movement_store_read_td_import(movement_td_import_t *pending);
esp_err_t movement_store_finish_td_import(void);
