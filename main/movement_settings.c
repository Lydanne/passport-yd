#include "movement_settings.h"

enum { SETTING_COUNT = MOVEMENT_SETTING_CLEAR + 1 };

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
        unsigned step = up ? SETTING_COUNT - 1 : 1;
        editor->field = (editor->field + step) % SETTING_COUNT;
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
    case MOVEMENT_SETTING_CLOCK:
    case MOVEMENT_SETTING_CLEAR:
        break;
    }
    return settings->theme != before.theme || settings->volume != before.volume ||
           settings->brightness != before.brightness || settings->record_guard_disabled != before.record_guard_disabled ||
           settings->hourly_reference != before.hourly_reference || settings->daily_reference != before.daily_reference;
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
    if (editor->field == MOVEMENT_SETTING_CLEAR) {
        return MOVEMENT_SETTINGS_OPEN_CLEAR;
    }
    editor->editing = true;
    return MOVEMENT_SETTINGS_STAY;
}
