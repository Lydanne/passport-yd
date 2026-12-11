#include "movement_clock.h"

bool movement_clock_parse(const char *data, size_t length, int64_t received_at_us,
                          movement_clock_sample_t *sample)
{
    if (!length || length > MOVEMENT_PHONE_TIME_MAX_DIGITS || received_at_us < 0) {
        return false;
    }

    uint64_t milliseconds = 0;
    for (size_t i = 0; i < length; ++i) {
        if (data[i] < '0' || data[i] > '9') {
            return false;
        }
        milliseconds = milliseconds * 10 + (unsigned)(data[i] - '0');
    }
    uint64_t stamp = milliseconds / 1000;
    if (stamp > UINT32_MAX || !movement_stamp_valid((uint32_t)stamp)) {
        return false;
    }

    // Align the monotonic anchor to the beginning of the reported second.
    sample->stamp = (uint32_t)stamp;
    sample->started_at_us = received_at_us - (int64_t)(milliseconds % 1000) * 1000;
    return true;
}

bool movement_clock_read(movement_clock_sample_t sample, int64_t at_us, uint32_t *stamp, uint32_t *subsecond_us)
{
    if (at_us < sample.started_at_us) {
        return false;
    }
    uint64_t elapsed_us = (uint64_t)at_us - (uint64_t)sample.started_at_us;
    uint64_t current = sample.stamp + elapsed_us / UINT64_C(1000000);
    if (current > UINT32_MAX || !movement_stamp_valid((uint32_t)current)) {
        return false;
    }
    *stamp = (uint32_t)current;
    if (subsecond_us) {
        *subsecond_us = elapsed_us % UINT64_C(1000000);
    }
    return true;
}

bool movement_clock_at(movement_clock_sample_t sample, int64_t at_us, uint32_t *stamp)
{
    return movement_clock_read(sample, at_us, stamp, NULL);
}

void movement_clock_arrow(movement_clock_editor_t *editor, bool up, bool held)
{
    if (!editor->editing) {
        enum { field_count = MOVEMENT_CONFIRM_TIME + 1 };
        unsigned step = up ? field_count - 1 : 1;
        editor->field = (editor->field + step) % field_count;
        if (!editor->show_seconds && editor->field == MOVEMENT_SECONDS) {
            editor->field = up ? MOVEMENT_MINUTES : MOVEMENT_CONFIRM_TIME;
        }
        return;
    }

    bool fast = held && (editor->field == MOVEMENT_YEAR || editor->field == MOVEMENT_MINUTES);
    int step = fast ? 5 : 1;
    movement_date_adjust(&editor->date, editor->field, up ? step : -step);
}

bool movement_clock_confirm(movement_clock_editor_t *editor)
{
    if (editor->editing) {
        editor->editing = false;
        return false;
    }
    if (editor->field == MOVEMENT_CONFIRM_TIME) {
        return true;
    }
    editor->before_field = editor->date;
    editor->editing = true;
    return false;
}

void movement_clock_cancel_field(movement_clock_editor_t *editor)
{
    // Changing the year or month can also shorten the current day.
    editor->date = editor->before_field;
    editor->editing = false;
}
