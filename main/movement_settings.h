#pragma once

#include "movement_heart.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MOVEMENT_THEME_PINK,
    MOVEMENT_THEME_DARK,
} movement_theme_t;

typedef struct {
    movement_theme_t theme;
    uint8_t volume;
    uint8_t brightness;
    bool record_guard_disabled;
    uint16_t hourly_reference;
    uint16_t daily_reference;
    uint8_t heart_movement_min_bpm;
    uint8_t heart_analysis_rate;
    uint8_t heart_min_coverage_seconds;
} movement_settings_t;

enum { MOVEMENT_BRIGHTNESS_MIN = 20, MOVEMENT_REFERENCE_MAX = 999 };

#define MOVEMENT_SETTINGS_DEFAULT { .theme = MOVEMENT_THEME_PINK, .volume = 70, .brightness = 65, \
                                    .heart_analysis_rate = MOVEMENT_HEART_ANALYSIS_RATE_DEFAULT, \
                                    .heart_min_coverage_seconds = MOVEMENT_HEART_COVERAGE_SECONDS_DEFAULT }

typedef enum {
    MOVEMENT_SETTING_CLOCK, MOVEMENT_SETTING_THEME, MOVEMENT_SETTING_VOLUME, MOVEMENT_SETTING_BRIGHTNESS,
    MOVEMENT_SETTING_RECORD_GUARD, MOVEMENT_SETTING_HOURLY_REFERENCE,
    MOVEMENT_SETTING_DAILY_REFERENCE, MOVEMENT_SETTING_SAVE, MOVEMENT_SETTING_CLEAR,
    MOVEMENT_SETTING_HEART_ANALYSIS_RATE, MOVEMENT_SETTING_HEART_MOVEMENT_MIN_BPM,
    MOVEMENT_SETTING_HEART_MIN_COVERAGE, MOVEMENT_SETTING_HEART_SAVE, MOVEMENT_SETTING_HEART_CLEAR,
} movement_setting_field_t;

typedef struct {
    movement_setting_field_t field;
    bool editing;
} movement_settings_editor_t;

typedef enum {
    MOVEMENT_SETTINGS_STAY, MOVEMENT_SETTINGS_OPEN_CLOCK, MOVEMENT_SETTINGS_OPEN_CLEAR,
    MOVEMENT_SETTINGS_SAVE,
} movement_setting_action_t;

// Return true only when a setting value changed.
bool movement_settings_arrow(movement_settings_editor_t *editor, movement_settings_t *settings, bool up, bool held);
movement_setting_action_t movement_settings_confirm(movement_settings_editor_t *editor);
