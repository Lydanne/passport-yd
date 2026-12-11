#pragma once

#include "movement_clock.h"
#include "movement_heart.h"
#include "movement_log.h"
#include "movement_settings.h"
#include "movement_transfer.h"

typedef enum {
    MOVEMENT_HOME, MOVEMENT_TODAY, MOVEMENT_WEEK, MOVEMENT_DAY_CHART,
    MOVEMENT_TIMES, MOVEMENT_MENU, MOVEMENT_SETTINGS, MOVEMENT_CLEAR_RECORDS,
    MOVEMENT_CLOCK, MOVEMENT_UNDO, MOVEMENT_BACKUP, MOVEMENT_HEART_GUIDE, MOVEMENT_HEART_CHECK,
    MOVEMENT_HEART_HISTORY, MOVEMENT_HEART_TREND, MOVEMENT_HEART_WAVEFORM, MOVEMENT_HEART_CLEAR,
    MOVEMENT_HEART_REVIEW, MOVEMENT_HEART_EXIT, MOVEMENT_HEART_SETTINGS,
    MOVEMENT_RECORD_ACTIONS, MOVEMENT_RECORD_TIME, MOVEMENT_RECORD_DELETE,
} movement_page_t;

typedef enum {
    MOVEMENT_MENU_UNDO, MOVEMENT_MENU_TODAY, MOVEMENT_MENU_WEEK, MOVEMENT_MENU_BACKUP,
    MOVEMENT_MENU_HEART_CHECK, MOVEMENT_MENU_SETTINGS,
} movement_menu_item_t;

enum { MOVEMENT_MENU_ITEM_COUNT = MOVEMENT_MENU_SETTINGS + 1 };

typedef enum {
    MOVEMENT_HEART_READY, MOVEMENT_HEART_LISTENING, MOVEMENT_HEART_SAVED,
    MOVEMENT_HEART_MIC_ERROR, MOVEMENT_HEART_STOPPED, MOVEMENT_HEART_FINISHED,
    MOVEMENT_HEART_CLEARED, MOVEMENT_HEART_CLEAR_FAILED,
    MOVEMENT_HEART_MOVEMENT_SAVED, MOVEMENT_HEART_MOVEMENT_SAVE_FAILED,
    MOVEMENT_HEART_LOW_SIGNAL, MOVEMENT_HEART_STORAGE_FULL,
} movement_heart_view_t;

typedef enum {
    MOVEMENT_HEART_START, MOVEMENT_HEART_STOP, MOVEMENT_HEART_SHOW_TREND,
    MOVEMENT_HEART_SHOW_WAVEFORM, MOVEMENT_HEART_SAVE_MOVEMENT,
    MOVEMENT_HEART_SHOW_SETTINGS, MOVEMENT_HEART_ACTION_COUNT,
} movement_heart_action_t;

typedef enum {
    MOVEMENT_HEART_EXIT_CANCEL, MOVEMENT_HEART_EXIT_ACCEPT, MOVEMENT_HEART_EXIT_CLEARING, MOVEMENT_HEART_EXIT_FAILED,
} movement_heart_exit_view_t;

typedef enum {
    MOVEMENT_CLEAR_CANCEL, MOVEMENT_CLEAR_ACCEPT, MOVEMENT_CLEAR_RUNNING,
} movement_clear_view_t;

typedef enum {
    MOVEMENT_BACKUP_ONLINE, MOVEMENT_BACKUP_CLOSING, MOVEMENT_BACKUP_CONFIRM,
    MOVEMENT_BACKUP_SAVING, MOVEMENT_BACKUP_SENT, MOVEMENT_BACKUP_SAVED,
    MOVEMENT_BACKUP_NO_CHANGES, MOVEMENT_BACKUP_FULL,
    MOVEMENT_BACKUP_FAILED, MOVEMENT_BACKUP_CANCELLED,
} movement_backup_view_t;

typedef enum {
    MOVEMENT_NOTICE_NONE, MOVEMENT_NOTICE_SAVED, MOVEMENT_NOTICE_UNDONE,
    MOVEMENT_NOTICE_CLOCK_SET, MOVEMENT_NOTICE_NO_RECORD, MOVEMENT_NOTICE_INPUT_LOST,
    MOVEMENT_NOTICE_SETTINGS_SAVED, MOVEMENT_NOTICE_SETTINGS_SAVE_FAILED,
    MOVEMENT_NOTICE_CLEARED, MOVEMENT_NOTICE_RECORD_TOO_SOON,
    MOVEMENT_NOTICE_RECORD_CHANGED, MOVEMENT_NOTICE_RECORD_DELETED, MOVEMENT_NOTICE_EVENT_STARTED,
} movement_notice_t;

typedef struct {
    movement_page_t page;
    movement_notice_t notice;
    bool store_ready, buttons_ready, clock_ready, has_latest, recent_chart;
    int battery;
    uint32_t now;
    movement_record_t latest;
    unsigned record_wait_seconds[MOVEMENT_KIND_COUNT];
    bool timing[MOVEMENT_KIND_COUNT];
    uint32_t elapsed_seconds[MOVEMENT_KIND_COUNT];
    int selected_day, week_start, week_end;
    movement_filter_t filter;
    movement_history_t history;
    int history_selected;
    movement_record_t selected_record;
    bool record_delete_selected, record_saving;
    movement_menu_item_t menu_item;
    movement_settings_t settings;
    movement_settings_editor_t setting_editor;
    movement_clear_view_t clear;
    unsigned clear_count;
    movement_clock_editor_t clock_editor;
    movement_home_stats_t home;
    movement_range_t chart_range;
    movement_stats_t stats;
    movement_hour_reference_t hourly_forecast;
    int forecast_hour;
    movement_backup_view_t backup;
    movement_heart_view_t heart;
    movement_heart_action_t heart_selected;
    movement_heart_exit_view_t heart_exit;
    movement_heart_diagnostics_t heart_diagnostics;
    movement_heart_waveform_t heart_waveform;
    uint32_t heart_waveform_revision;
    unsigned heart_seconds_left;
    movement_record_t heart_history[MOVEMENT_HEART_TREND_POINTS];
    unsigned heart_offset, heart_count, heart_total, heart_pending, heart_movement_saved;
    bool heart_capturing, heart_paused, heart_saving;
    movement_settings_t settings_draft;
    bool phone_clock;
    char backup_ssid[MOVEMENT_TRANSFER_SSID_SIZE];
    unsigned backup_seconds, backup_count;
} movement_view_t;

static inline const movement_settings_t *movement_display_settings(const movement_view_t *view)
{
    return view->page == MOVEMENT_SETTINGS ? &view->settings_draft : &view->settings;
}

static inline bool movement_heart_running(const movement_view_t *view)
{
    return view->heart_seconds_left && !view->heart_paused;
}

static inline bool movement_heart_action_visible(const movement_view_t *view, movement_heart_action_t action)
{
    if (action == MOVEMENT_HEART_STOP) {
        return view->heart_seconds_left != 0;
    }
    if (action == MOVEMENT_HEART_SAVE_MOVEMENT) {
        return !movement_heart_running(view) && (view->heart_paused || view->heart_pending ||
            view->heart == MOVEMENT_HEART_STOPPED || view->heart == MOVEMENT_HEART_FINISHED ||
            view->heart == MOVEMENT_HEART_MOVEMENT_SAVED || view->heart == MOVEMENT_HEART_MOVEMENT_SAVE_FAILED);
    }
    return true;
}

// The caller owns the BSP LVGL lock for initialization and each frame.
void movement_ui_init(void);
void movement_ui_draw(const movement_view_t *view);
