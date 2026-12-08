#include "movement_settings.h"

static int adjust_value(int current, int minimum, int maximum, int delta)
{
    int value = current + delta;
    if (value < minimum) {
        return minimum;
    }
    return value > maximum ? maximum : value;
}

bool movement_settings_arrow(movement_settings_editor_t *editor, movement_settings_t *settings, bool up, bool held)
{
    if (!editor->editing) {
        bool heart = editor->field >= MOVEMENT_SETTING_HEART_ANALYSIS_RATE;
        unsigned first = heart ? MOVEMENT_SETTING_HEART_ANALYSIS_RATE : MOVEMENT_SETTING_CLOCK;
        unsigned last = heart ? MOVEMENT_SETTING_HEART_CLEAR : MOVEMENT_SETTING_CLEAR;
        unsigned count = last - first + 1;
        unsigned step = up ? count - 1 : 1;
        editor->field = first + (editor->field - first + step) % count;
        return false;
    }

    int direction = up ? 1 : -1;
    int reference_step = held ? 10 : 1;
    movement_settings_t before = *settings;
    switch (editor->field) {
    case MOVEMENT_SETTING_THEME:
        settings->theme = settings->theme == MOVEMENT_THEME_DARK ? MOVEMENT_THEME_PINK : MOVEMENT_THEME_DARK;
        break;
    case MOVEMENT_SETTING_VOLUME:
        settings->volume = adjust_value(settings->volume, 0, 100, direction * 10);
        break;
    case MOVEMENT_SETTING_BRIGHTNESS:
        settings->brightness = adjust_value(settings->brightness, MOVEMENT_BRIGHTNESS_MIN, 100, direction * 5);
        break;
    case MOVEMENT_SETTING_RECORD_GUARD:
        settings->record_guard_disabled = !settings->record_guard_disabled;
        break;
    case MOVEMENT_SETTING_HOURLY_REFERENCE:
        settings->hourly_reference = adjust_value(settings->hourly_reference, 0, MOVEMENT_REFERENCE_MAX,
                                                  direction * reference_step);
        break;
    case MOVEMENT_SETTING_DAILY_REFERENCE:
        settings->daily_reference = adjust_value(settings->daily_reference, 0, MOVEMENT_REFERENCE_MAX,
                                                 direction * reference_step);
        break;
    case MOVEMENT_SETTING_HEART_ANALYSIS_RATE:
        settings->heart_analysis_rate = adjust_value(settings->heart_analysis_rate, MOVEMENT_HEART_ANALYSIS_RATE_MIN,
                                                     MOVEMENT_HEART_ANALYSIS_RATE_MAX, direction);
        break;
    case MOVEMENT_SETTING_HEART_MOVEMENT_MIN_BPM: {
        const int off = MOVEMENT_HEART_MIN_BPM - 1;
        int current = settings->heart_movement_min_bpm ? settings->heart_movement_min_bpm : off;
        int next = adjust_value(current, off, MOVEMENT_HEART_MAX_BPM, direction * reference_step);
        settings->heart_movement_min_bpm = next == off ? 0 : next;
        break;
    }
    case MOVEMENT_SETTING_HEART_MIN_COVERAGE:
        settings->heart_min_coverage_seconds = adjust_value(settings->heart_min_coverage_seconds,
            MOVEMENT_HEART_COVERAGE_SECONDS_MIN, MOVEMENT_HEART_COVERAGE_SECONDS_MAX, direction * reference_step);
        break;
    case MOVEMENT_SETTING_CLOCK:
    case MOVEMENT_SETTING_SAVE:
    case MOVEMENT_SETTING_CLEAR:
    case MOVEMENT_SETTING_HEART_SAVE:
    case MOVEMENT_SETTING_HEART_CLEAR:
        break;
    }
    return settings->theme != before.theme || settings->volume != before.volume ||
           settings->brightness != before.brightness || settings->record_guard_disabled != before.record_guard_disabled ||
           settings->hourly_reference != before.hourly_reference || settings->daily_reference != before.daily_reference ||
           settings->heart_analysis_rate != before.heart_analysis_rate ||
           settings->heart_movement_min_bpm != before.heart_movement_min_bpm ||
           settings->heart_min_coverage_seconds != before.heart_min_coverage_seconds;
}

movement_setting_action_t movement_settings_confirm(movement_settings_editor_t *editor)
{
    if (editor->editing) {
        editor->editing = false;
        return MOVEMENT_SETTINGS_STAY;
    }
    if (editor->field == MOVEMENT_SETTING_CLOCK) {
        return MOVEMENT_SETTINGS_OPEN_CLOCK;
    }
    if (editor->field == MOVEMENT_SETTING_SAVE || editor->field == MOVEMENT_SETTING_HEART_SAVE) {
        return MOVEMENT_SETTINGS_SAVE;
    }
    if (editor->field == MOVEMENT_SETTING_CLEAR || editor->field == MOVEMENT_SETTING_HEART_CLEAR) {
        return MOVEMENT_SETTINGS_OPEN_CLEAR;
    }
    editor->editing = true;
    return MOVEMENT_SETTINGS_STAY;
}
