#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    MOVEMENT_FIRST_YEAR = 2020,
    MOVEMENT_LAST_YEAR = 2099,
    MOVEMENT_DAY = 86400,
    MOVEMENT_HOUR = 3600,
    MOVEMENT_RECORD_GUARD_SECONDS = 60,
    MOVEMENT_HOURS_PER_DAY = MOVEMENT_DAY / MOVEMENT_HOUR,
    MOVEMENT_WEEK_DAYS = 7,
    MOVEMENT_CAPACITY = 4096,
    MOVEMENT_HISTORY_ROWS = 5,
    MOVEMENT_WEB_HISTORY_ROWS = 8,
    MOVEMENT_RECENT_BINS = 6,
    MOVEMENT_REFERENCE_LOOKBACK_DAYS = 14,
};

typedef struct {
    int year, month, day, hour, minute, second;
} movement_date_t;

typedef enum {
    MOVEMENT_YEAR, MOVEMENT_MONTH, MOVEMENT_DATE, MOVEMENT_HOURS,
    MOVEMENT_MINUTES, MOVEMENT_SECONDS, MOVEMENT_CONFIRM_TIME,
} movement_date_field_t;

// Civil seconds since 2020-01-01 in the device's manually set local time.
bool movement_date_encode(movement_date_t date, uint32_t *stamp);
bool movement_stamp_valid(uint32_t stamp);
movement_date_t movement_date_decode(uint32_t stamp);
void movement_date_adjust(movement_date_t *date, movement_date_field_t field, int step);

typedef enum {
    MOVEMENT_FETAL, MOVEMENT_CONTRACTION, MOVEMENT_KIND_COUNT,
} movement_kind_t;

enum {
    MOVEMENT_KIND_BIT = 1,
    MOVEMENT_RECORD_STRONG = 2,
    MOVEMENT_RECORD_FLAGS = 3,
    MOVEMENT_RECORD_HEART_SHIFT = 2,
    MOVEMENT_RECORD_HEART_DATA_MASK = 0x7ff,
    MOVEMENT_RECORD_DETAIL_ONLY = 1 << 8,
    MOVEMENT_RECORD_NO_SIGNAL_DATA = UINT8_MAX,
    MOVEMENT_RECORD_TIMED = 1 << 15,
    // The all-ones duration indicates an elapsed time at or above this limit.
    MOVEMENT_DURATION_LIMIT = (1 << 14) - 1,
    MOVEMENT_DURATION_UNKNOWN = UINT16_MAX,
};

// Keep 4,096 records and the in-place backup decoder economical on a board without PSRAM.
typedef struct __attribute__((packed)) {
    uint32_t stamp;
    // Timed records use bit 0 for the kind and bits 1–14 for elapsed seconds.
    // Earlier records use the low two bits for manual flags or bits 2–12 for heart data.
    uint16_t flags;
} movement_record_t;

typedef enum {
    MOVEMENT_HEART_QUALITY_UNSPECIFIED, MOVEMENT_HEART_QUALITY_MEASURED,
    MOVEMENT_HEART_QUALITY_INFERRED, MOVEMENT_HEART_QUALITY_MISSING, MOVEMENT_HEART_QUALITY_ESTIMATED,
} movement_heart_quality_t;

typedef struct {
    uint8_t automatic_bpm;
    bool suspected_movement, movement_saved, detail_only;
    movement_heart_quality_t heart_quality;
} movement_heart_record_t;

static inline movement_kind_t movement_record_kind(movement_record_t record)
{
    return (movement_kind_t)(record.flags & MOVEMENT_KIND_BIT);
}

static inline bool movement_record_is_timed(movement_record_t record)
{
    return (record.flags & MOVEMENT_RECORD_TIMED) != 0;
}

static inline uint16_t movement_record_automatic_data(movement_record_t record)
{
    return movement_record_is_timed(record) ? 0 : record.flags >> MOVEMENT_RECORD_HEART_SHIFT;
}

static inline movement_record_t movement_record_from_data(uint32_t stamp, uint16_t data)
{
    return (movement_record_t){
        .stamp = stamp,
        .flags = data <= MOVEMENT_RECORD_HEART_DATA_MASK ?
                 data << MOVEMENT_RECORD_HEART_SHIFT : MOVEMENT_RECORD_TIMED - 1,
    };
}

static inline bool movement_record_is_heart(movement_record_t record)
{
    return movement_record_automatic_data(record) != 0;
}

movement_heart_record_t movement_record_heart(movement_record_t record);
movement_record_t movement_record_with_heart(uint32_t stamp, movement_heart_record_t heart);
movement_record_t movement_record_as_detail(movement_record_t record);
bool movement_record_visible_in_details(movement_record_t record);
bool movement_record_valid(movement_record_t record);
uint16_t movement_record_duration(movement_record_t record);
movement_record_t movement_record_with_duration(uint32_t stamp, movement_kind_t kind, uint32_t seconds);

typedef struct {
    int64_t at_us;
    uint32_t stamp;
    uint32_t subsecond_us;
} movement_event_time_t;

typedef struct {
    movement_event_time_t start;
    bool active;
} movement_event_t;

typedef enum {
    MOVEMENT_EVENT_BLOCKED, MOVEMENT_EVENT_STARTED, MOVEMENT_EVENT_IN_PROGRESS, MOVEMENT_EVENT_SAVE,
} movement_event_action_t;

uint32_t movement_event_elapsed(const movement_event_t *event, int64_t at_us);
// A save action leaves any timer active until the caller commits the one completed record.
movement_event_action_t movement_event_press(movement_event_t *event, movement_kind_t kind, bool held,
                                             movement_event_time_t time, unsigned wait,
                                             movement_record_t *record);

typedef struct {
    // A zero slot is empty; occupied slots store the timestamp plus one.
    movement_record_t slots[MOVEMENT_CAPACITY];
    uint32_t last_sequence;
    unsigned count;
} movement_log_t;

typedef struct {
    uint32_t first_sequence, last_sequence;
    unsigned count;
} movement_restore_t;

unsigned movement_slot(uint32_t sequence);
bool movement_restore_add(movement_log_t *log, movement_restore_t *restore,
                          uint32_t sequence, movement_record_t record);
bool movement_restore_finish(movement_log_t *log, const movement_restore_t *restore);
bool movement_log_append(movement_log_t *log, movement_record_t record);
bool movement_log_undo(movement_log_t *log);
// The caller supplies an offset smaller than log->count, newest entry first.
movement_record_t movement_log_record(const movement_log_t *log, unsigned offset);
bool movement_log_contains(const movement_log_t *log, uint32_t sequence);
// Most recent entry visible in the general record details.
bool movement_log_latest_entry(const movement_log_t *log, movement_record_t *record, uint32_t *sequence);
// Seconds left in the guard window after a recording in this boot.
unsigned movement_record_wait_elapsed(int64_t elapsed_us);
// Seconds left before another entry is allowed based on the stored local times.
unsigned movement_log_record_wait(const movement_log_t *log, uint32_t now, movement_kind_t kind);

typedef struct {
    unsigned today[MOVEMENT_KIND_COUNT], yesterday[MOVEMENT_KIND_COUNT], recent_hour[MOVEMENT_KIND_COUNT];
    movement_record_t latest[MOVEMENT_KIND_COUNT];
    bool has_latest[MOVEMENT_KIND_COUNT];
} movement_home_stats_t;

typedef struct {
    uint32_t start, end; // Inclusive start, exclusive end.
} movement_range_t;

typedef struct {
    uint32_t seconds;
    uint16_t count, shortest, longest;
} movement_duration_stats_t;

uint32_t movement_duration_mean_tenths(movement_duration_stats_t stats);

typedef struct {
    unsigned bins[MOVEMENT_KIND_COUNT][MOVEMENT_HOURS_PER_DAY];
    unsigned total[MOVEMENT_KIND_COUNT];
    unsigned fetal_peak, fetal_peak_bin;
    uint32_t first[MOVEMENT_KIND_COUNT], last[MOVEMENT_KIND_COUNT];
    uint32_t contraction_interval;
    bool has_interval;
    movement_duration_stats_t duration[MOVEMENT_KIND_COUNT];
} movement_stats_t;

typedef struct {
    uint16_t mean_tenths[MOVEMENT_HOURS_PER_DAY];
} movement_hour_reference_t;

typedef enum {
    MOVEMENT_FILTER_ALL, MOVEMENT_FILTER_FETAL, MOVEMENT_FILTER_CONTRACTION, MOVEMENT_FILTER_COUNT,
} movement_filter_t;

typedef struct {
    movement_record_t records[MOVEMENT_WEB_HISTORY_ROWS];
    uint32_t sequences[MOVEMENT_WEB_HISTORY_ROWS];
    unsigned ordinal[MOVEMENT_WEB_HISTORY_ROWS]; // One-based within the record's day and type.
    unsigned page, total, count;
    movement_duration_stats_t duration[MOVEMENT_KIND_COUNT];
} movement_history_t;

movement_range_t movement_day_range(int day);
movement_range_t movement_recent_range(uint32_t now);
movement_home_stats_t movement_home_stats(const movement_log_t *log, uint32_t now);
movement_stats_t movement_range_stats(const movement_log_t *log, movement_range_t range, unsigned bin_seconds);
movement_hour_reference_t movement_today_hour_reference(const movement_log_t *log, uint32_t now);
bool movement_date_bounds(const movement_log_t *log, int *oldest, int *newest);
bool movement_adjacent_day(const movement_log_t *log, int day, bool forward, int *next);
movement_history_t movement_history(const movement_log_t *log, movement_range_t range,
                                    movement_filter_t filter, unsigned page);
movement_history_t movement_web_history(const movement_log_t *log, movement_range_t range,
                                        movement_filter_t filter, unsigned page);
unsigned movement_heart_history(const movement_log_t *log, bool pending_only, unsigned offset,
                                movement_record_t *entries, unsigned limit, unsigned *total);
