#pragma once

#include "movement_log.h"

enum { MOVEMENT_PHONE_TIME_MAX_DIGITS = 13 };

typedef struct {
    uint32_t stamp;
    int64_t started_at_us;
} movement_clock_sample_t;

typedef struct {
    movement_date_t date;
    movement_date_t before_field;
    movement_date_field_t field;
    bool editing, show_seconds;
} movement_clock_editor_t;

// The phone sends civil milliseconds since 2020-01-01 as decimal digits.
bool movement_clock_parse(const char *data, size_t length, int64_t received_at_us,
                          movement_clock_sample_t *sample);
bool movement_clock_at(movement_clock_sample_t sample, int64_t at_us, uint32_t *stamp);
// Returns the civil second and, when requested, the microseconds since it began.
bool movement_clock_read(movement_clock_sample_t sample, int64_t at_us, uint32_t *stamp, uint32_t *subsecond_us);

void movement_clock_arrow(movement_clock_editor_t *editor, bool up, bool held);
// Return true when OK activates the save row.
bool movement_clock_confirm(movement_clock_editor_t *editor);
void movement_clock_cancel_field(movement_clock_editor_t *editor);
