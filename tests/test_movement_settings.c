#include "movement_settings.h"

#include <assert.h>
#include <stdio.h>

static void test_selection(void)
{
    movement_settings_editor_t editor = {.field = MOVEMENT_SETTING_THEME};
    movement_settings_t settings = MOVEMENT_SETTINGS_DEFAULT;
    const movement_setting_field_t down[] = {
        MOVEMENT_SETTING_VOLUME, MOVEMENT_SETTING_BRIGHTNESS, MOVEMENT_SETTING_RECORD_GUARD,
        MOVEMENT_SETTING_HOURLY_REFERENCE, MOVEMENT_SETTING_DAILY_REFERENCE,
        MOVEMENT_SETTING_SAVE, MOVEMENT_SETTING_CLEAR, MOVEMENT_SETTING_CLOCK, MOVEMENT_SETTING_THEME,
    };
    const movement_setting_field_t up[] = {
        MOVEMENT_SETTING_CLOCK, MOVEMENT_SETTING_CLEAR, MOVEMENT_SETTING_SAVE, MOVEMENT_SETTING_DAILY_REFERENCE,
        MOVEMENT_SETTING_HOURLY_REFERENCE, MOVEMENT_SETTING_RECORD_GUARD,
        MOVEMENT_SETTING_BRIGHTNESS, MOVEMENT_SETTING_VOLUME, MOVEMENT_SETTING_THEME,
    };
    for (unsigned i = 0; i < sizeof(down) / sizeof(down[0]); ++i) {
        movement_settings_arrow(&editor, &settings, false, false);
        assert(editor.field == down[i] && !editor.editing);
    }
    for (unsigned i = 0; i < sizeof(up) / sizeof(up[0]); ++i) {
        movement_settings_arrow(&editor, &settings, true, true);
        assert(editor.field == up[i] && !editor.editing);
    }
    assert(settings.theme == MOVEMENT_THEME_PINK && settings.volume == 70 && settings.brightness == 65);
    assert(!settings.record_guard_disabled);
    assert(!settings.hourly_reference && !settings.daily_reference);
}

static void test_live_edit(void)
{
    movement_settings_t settings = MOVEMENT_SETTINGS_DEFAULT;
    movement_settings_editor_t editor = {.field = MOVEMENT_SETTING_THEME};
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(editor.editing && settings.theme == MOVEMENT_THEME_PINK);
    movement_settings_arrow(&editor, &settings, true, false);
    assert(editor.field == MOVEMENT_SETTING_THEME && settings.theme == MOVEMENT_THEME_DARK);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(!editor.editing && settings.theme == MOVEMENT_THEME_DARK);

    movement_settings_arrow(&editor, &settings, false, false);
    assert(editor.field == MOVEMENT_SETTING_VOLUME && settings.volume == 70);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(movement_settings_arrow(&editor, &settings, false, false));
    assert(editor.editing && settings.volume == 60);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(!editor.editing && editor.field == MOVEMENT_SETTING_VOLUME && settings.volume == 60);
    assert(settings.theme == MOVEMENT_THEME_DARK);
}

static void test_values_and_actions(void)
{
    movement_settings_t settings = {.theme = MOVEMENT_THEME_DARK, .volume = 97, .brightness = 98};
    movement_settings_editor_t editor = {.field = MOVEMENT_SETTING_VOLUME};
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(movement_settings_arrow(&editor, &settings, true, false));
    assert(!movement_settings_arrow(&editor, &settings, true, false));
    assert(settings.volume == 100);
    for (unsigned i = 0; i < 11; ++i) {
        movement_settings_arrow(&editor, &settings, false, false);
    }
    assert(settings.volume == 0);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);

    movement_settings_arrow(&editor, &settings, false, false);
    assert(editor.field == MOVEMENT_SETTING_BRIGHTNESS);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    movement_settings_arrow(&editor, &settings, true, false);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(settings.brightness == 95);
    for (unsigned i = 0; i < 16; ++i) {
        movement_settings_arrow(&editor, &settings, false, false);
    }
    assert(settings.brightness == MOVEMENT_BRIGHTNESS_MIN);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);

    movement_settings_arrow(&editor, &settings, false, false);
    assert(editor.field == MOVEMENT_SETTING_RECORD_GUARD);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(editor.editing && !settings.record_guard_disabled);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(settings.record_guard_disabled);
    movement_settings_arrow(&editor, &settings, true, false);
    assert(!settings.record_guard_disabled);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(!editor.editing && settings.record_guard_disabled);

    editor.field = MOVEMENT_SETTING_CLOCK;
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_OPEN_CLOCK && !editor.editing);
    movement_settings_arrow(&editor, &settings, true, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_OPEN_CLEAR && !editor.editing);
    assert(settings.volume == 0 && settings.brightness == MOVEMENT_BRIGHTNESS_MIN && settings.record_guard_disabled);
    movement_settings_arrow(&editor, &settings, true, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_SAVE && !editor.editing);
}

static void test_references(void)
{
    movement_settings_t settings = MOVEMENT_SETTINGS_DEFAULT;
    movement_settings_editor_t editor = {.field = MOVEMENT_SETTING_HOURLY_REFERENCE};
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    movement_settings_arrow(&editor, &settings, false, true);
    assert(!settings.hourly_reference);
    movement_settings_arrow(&editor, &settings, true, false);
    movement_settings_arrow(&editor, &settings, true, true);
    assert(editor.editing && settings.hourly_reference == 11 && !settings.daily_reference);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY && !editor.editing);

    movement_settings_arrow(&editor, &settings, false, false);
    assert(editor.field == MOVEMENT_SETTING_DAILY_REFERENCE);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    movement_settings_arrow(&editor, &settings, true, true);
    assert(settings.daily_reference == 10);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    assert(!editor.editing && settings.hourly_reference == 11 && settings.daily_reference == 10);

    settings.daily_reference = MOVEMENT_REFERENCE_MAX - 1;
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY);
    movement_settings_arrow(&editor, &settings, true, true);
    assert(settings.daily_reference == MOVEMENT_REFERENCE_MAX);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(settings.daily_reference == MOVEMENT_REFERENCE_MAX - 1);
    assert(settings.hourly_reference == 11);
}

static void test_heart_settings(void)
{
    movement_settings_t settings = MOVEMENT_SETTINGS_DEFAULT;
    movement_settings_editor_t editor = {.field = MOVEMENT_SETTING_HEART_ANALYSIS_RATE};
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY && editor.editing);
    assert(movement_settings_arrow(&editor, &settings, true, true) && settings.heart_analysis_rate == 3);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY && !editor.editing);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY && editor.editing);
    assert(movement_settings_arrow(&editor, &settings, true, false));
    assert(settings.heart_movement_min_bpm == MOVEMENT_HEART_MIN_BPM);
    assert(movement_settings_arrow(&editor, &settings, false, false) && !settings.heart_movement_min_bpm);
    movement_settings_confirm(&editor);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_STAY && editor.editing);
    assert(movement_settings_arrow(&editor, &settings, true, true) && settings.heart_min_coverage_seconds == 20);
    movement_settings_confirm(&editor);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_SAVE && !editor.editing);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(movement_settings_confirm(&editor) == MOVEMENT_SETTINGS_OPEN_CLEAR && !editor.editing);
    movement_settings_arrow(&editor, &settings, false, false);
    assert(editor.field == MOVEMENT_SETTING_HEART_ANALYSIS_RATE);
}

int main(void)
{
    test_heart_settings();
    test_selection();
    test_live_edit();
    test_values_and_actions();
    test_references();
    puts("Movement settings navigation, edits, protection and count references: PASS");
    return 0;
}
