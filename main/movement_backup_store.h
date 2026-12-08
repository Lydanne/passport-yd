#pragma once

#include "movement_backup.h"
#include "esp_err.h"

typedef struct {
    unsigned details, monitor;
    movement_backup_reviews_t reviews;
} movement_backup_plan_t;

// Older partition tables can still use the in-memory import path.
bool movement_backup_stage_available(void);
esp_err_t movement_backup_stage_begin(size_t size);
esp_err_t movement_backup_stage_write(size_t offset, const void *bytes, size_t size);
esp_err_t movement_backup_stage_prepare(size_t size, const movement_log_t *details, const movement_log_t *monitor,
                                        movement_backup_plan_t *plan);
esp_err_t movement_backup_stage_apply(movement_log_t *details, movement_log_t *monitor, movement_backup_plan_t *plan);
