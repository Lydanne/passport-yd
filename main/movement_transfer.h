#pragma once

#include "esp_err.h"
#include "movement_backup.h"
#include "movement_clock.h"
#include "movement_log.h"

#define MOVEMENT_TRANSFER_HOST "192.168.4.1"

enum { MOVEMENT_TRANSFER_SSID_SIZE = sizeof("Passport-TD-000000") };

typedef enum {
    MOVEMENT_TRANSFER_ACTIVE,
    MOVEMENT_TRANSFER_EXPORTED,
    MOVEMENT_TRANSFER_UPLOADED,
    MOVEMENT_TRANSFER_IMPORT_CONFIRMED,
    MOVEMENT_TRANSFER_IMPORT_CANCELLED,
    MOVEMENT_TRANSFER_RECORD_CHANGE,
    MOVEMENT_TRANSFER_CLOCK_RECEIVED,
    MOVEMENT_TRANSFER_EXPIRED,
} movement_transfer_event_t;

typedef enum {
    MOVEMENT_IMPORT_IDLE, MOVEMENT_IMPORT_CHECKING, MOVEMENT_IMPORT_READY,
    MOVEMENT_IMPORT_SAVING, MOVEMENT_IMPORT_CANCELLING, MOVEMENT_IMPORT_SAVED,
    MOVEMENT_IMPORT_NO_CHANGES, MOVEMENT_IMPORT_FULL, MOVEMENT_IMPORT_FAILED,
    MOVEMENT_IMPORT_CANCELLED, MOVEMENT_IMPORT_INVALID,
} movement_import_status_t;

typedef struct {
    uint32_t sequence, stamp;
    bool remove;
} movement_record_change_t;

typedef struct {
    movement_backup_bundle_t bundle;
    size_t staged_size;
} movement_transfer_upload_t;

// These calls belong to the app task. Keep the log alive until stop succeeds.
// Only mutate it while the import status is SAVING, when log reads are blocked.
// A null log starts a clock-only session with a timeout.
esp_err_t movement_transfer_start(const movement_log_t *log, const movement_log_t *monitor, bool needs_clock,
                                  char ssid[MOVEMENT_TRANSFER_SSID_SIZE]);
movement_transfer_event_t movement_transfer_poll(int64_t now, unsigned *seconds_left);
bool movement_transfer_take_clock(movement_clock_sample_t *sample);
// After MOVEMENT_TRANSFER_UPLOADED, take ownership of the uploaded records.
movement_transfer_upload_t movement_transfer_take_upload(void);
movement_record_change_t movement_transfer_record_change(void);
void movement_transfer_finish_record_change(bool changed);
void movement_transfer_records_changed(void);
// Block access to the logs until startup has recovered them.
void movement_transfer_storage_failed(void);
// Publish the preview or terminal result after the app finishes preparing or saving an import.
void movement_transfer_set_import_status(movement_import_status_t status, unsigned count);
void movement_transfer_finish_import(movement_import_status_t status, unsigned count);
// Stop accepting requests. A false result means an accepted write must finish before stopping.
bool movement_transfer_request_stop(void);
esp_err_t movement_transfer_stop(void);
