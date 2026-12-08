#pragma once

#include "movement_log.h"
#include "movement_backup.h"
#include "esp_err.h"

// Open the monitoring namespace and finish any interrupted copy or migration.
esp_err_t movement_monitor_store_open(movement_log_t *monitor, movement_log_t *details);
esp_err_t movement_monitor_store_append(movement_log_t *monitor, movement_record_t record);
esp_err_t movement_monitor_store_import(movement_log_t *monitor, const movement_record_t *records, unsigned count);
esp_err_t movement_monitor_store_clear(movement_log_t *monitor);
esp_err_t movement_monitor_store_save_movements(movement_log_t *monitor, movement_log_t *details,
                                               uint32_t through);
// Publish both journals together. Startup rolls back or finishes interrupted work.
esp_err_t movement_monitor_store_import_bundle(movement_log_t *monitor, movement_log_t *details,
                                              const movement_backup_bundle_t *bundle,
                                              const movement_backup_reviews_t *reviews);
typedef esp_err_t (*movement_backup_append_t)(movement_log_t *monitor, movement_log_t *details, void *context);
esp_err_t movement_monitor_store_import_transaction(movement_log_t *monitor, movement_log_t *details,
                                                   unsigned detail_count, unsigned monitor_count,
                                                   const movement_backup_reviews_t *reviews,
                                                   movement_backup_append_t append, void *context);
