#pragma once

#include "movement_clock.h"
#include "movement_log.h"
#include "movement_settings.h"
#include "movement_transfer.h"

typedef enum {
    MOVEMENT_HOME, MOVEMENT_TODAY, MOVEMENT_WEEK,
    MOVEMENT_TIMES, MOVEMENT_MENU, MOVEMENT_SETTINGS, MOVEMENT_CLEAR_RECORDS,
    MOVEMENT_CLOCK, MOVEMENT_UNDO, MOVEMENT_BACKUP,
} movement_page_t;

typedef enum {
    MOVEMENT_MENU_UNDO, MOVEMENT_MENU_TODAY, MOVEMENT_MENU_WEEK, MOVEMENT_MENU_BACKUP, MOVEMENT_MENU_SETTINGS,
} movement_menu_item_t;

enum { MOVEMENT_MENU_ITEM_COUNT = MOVEMENT_MENU_SETTINGS + 1 };

typedef enum {
    MOVEMENT_CLEAR_CANCEL, MOVEMENT_CLEAR_ACCEPT, MOVEMENT_CLEAR_RUNNING,
} movement_clear_view_t;

typedef enum {
    MOVEMENT_BACKUP_ONLINE, MOVEMENT_BACKUP_CLOSING, MOVEMENT_BACKUP_CONFIRM,
    MOVEMENT_BACKUP_SAVING, MOVEMENT_BACKUP_SENT, MOVEMENT_BACKUP_SAVED,
    MOVEMENT_BACKUP_NO_CHANGES, MOVEMENT_BACKUP_FULL, MOVEMENT_BACKUP_TIMEOUT,
    MOVEMENT_BACKUP_FAILED, MOVEMENT_BACKUP_CANCELLED,
} movement_backup_view_t;

typedef enum {
    MOVEMENT_NOTICE_NONE, MOVEMENT_NOTICE_SAVED, MOVEMENT_NOTICE_UNDONE,
    MOVEMENT_NOTICE_CLOCK_SET, MOVEMENT_NOTICE_NO_RECORD, MOVEMENT_NOTICE_INPUT_LOST,
    MOVEMENT_NOTICE_SETTINGS_SAVED, MOVEMENT_NOTICE_SETTINGS_SAVE_FAILED,
    MOVEMENT_NOTICE_CLEARED, MOVEMENT_NOTICE_RECORD_TOO_SOON,
} movement_notice_t;

typedef struct {
    movement_page_t page;
    movement_notice_t notice;
    bool store_ready, buttons_ready, clock_ready, has_latest, recent_chart;
    int battery;
    uint32_t now;
    movement_record_t latest;
    unsigned record_wait_seconds[MOVEMENT_KIND_COUNT];
    int selected_day, week_start, week_end;
    movement_filter_t filter;
    movement_history_t history;
    movement_menu_item_t menu_item;
    movement_settings_t settings;
    movement_settings_editor_t setting_editor;
    movement_clear_view_t clear;
    unsigned clear_count;
    movement_clock_editor_t clock_editor;
    movement_home_stats_t home;
    movement_range_t chart_range;
    movement_stats_t stats;
    movement_backup_view_t backup;
    bool phone_clock;
    char backup_ssid[MOVEMENT_TRANSFER_SSID_SIZE];
    unsigned backup_seconds, backup_count;
} movement_view_t;

// The caller owns the BSP LVGL lock for initialization and each frame.
void movement_ui_init(void);
void movement_ui_draw(const movement_view_t *view);
