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
// Erase all records and keep clock and settings. Startup resumes an interrupted clear.
esp_err_t movement_store_clear(movement_log_t *log);
// Atomically append a validated batch that fits without overwriting existing entries.
esp_err_t movement_store_import(movement_log_t *log, const movement_record_t *records, unsigned count);
