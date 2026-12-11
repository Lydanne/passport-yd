#include "movement_backup.h"
#include "movement_backup_store.h"
#include "movement_clock.h"
#include "movement_idle.h"
#include "movement_log.h"
#include "movement_monitor_store.h"
#include "movement_sound.h"
#include "movement_store.h"
#include "movement_transfer.h"
#include "movement_ui.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_pins.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lvgl.h"

#define SECOND_US INT64_C(1000000)
#define INPUT_POLL_MS 150
#define DIM_PERCENT 12
#define HEART_RETRY_US (2 * SECOND_US)
#define HEART_FINISH_WAIT_US SECOND_US
#define HEART_SESSION_SECONDS (MOVEMENT_HEART_SESSION_MINUTES * MOVEMENT_HEART_MINUTE_SECONDS)

_Static_assert(BSP_BTN_COUNT <= 32, "Movement idle state stores buttons as bits");

typedef struct {
    bsp_btn_t button;
    movement_key_event_t event;
    int64_t received_at;
} key_input_t;

typedef struct {
    bsp_btn_t button;
    bool held;
    int64_t received_at;
} key_action_t;

static const char *const TAG = "movement";
static QueueHandle_t s_input;
static atomic_bool s_input_lost;
static atomic_bool s_wake_redraw_pending;
static movement_log_t s_log;
static movement_log_t s_monitor;
static movement_view_t s_view = {
    .battery = -1, .selected_day = -1, .forecast_hour = -1, .settings = MOVEMENT_SETTINGS_DEFAULT,
};
static uint32_t s_selected_sequence;
static struct {
    uint32_t sequence;
    int64_t at;
} s_last_manual_record[MOVEMENT_KIND_COUNT];
static movement_event_t s_events[MOVEMENT_KIND_COUNT];
static uint32_t s_clock_seed;
static movement_clock_sample_t s_clock;
static movement_heart_session_t s_heart_session;
static bool s_heart_waiting_start;
static int64_t s_heart_retry_at, s_heart_saved_until;
static uint32_t s_heart_review_through;
static movement_page_t s_heart_exit_from, s_heart_exit_to;
static movement_settings_t s_settings_before_field;
static int64_t s_notice_until;
static int s_week_first, s_week_latest;
static movement_page_t s_details_return_page;
static movement_page_t s_clock_return_page;
static movement_transfer_upload_t s_pending_backup;
static movement_backup_plan_t s_import_plan;
static movement_page_t s_transfer_exit_page;
static bool s_transfer_exit_requested;
static movement_backup_view_t s_after_close;
static int64_t s_close_retry_at;

static void on_button(bsp_btn_t button, bsp_btn_ev_t event, void *context)
{
    (void)context;
    key_input_t input = {.button = button, .received_at = esp_timer_get_time()};
    switch (event) {
    case BSP_BTN_PRESS: input.event = MOVEMENT_KEY_PRESS; break;
    case BSP_BTN_LONG: input.event = MOVEMENT_KEY_LONG; break;
    case BSP_BTN_RELEASE: input.event = MOVEMENT_KEY_RELEASE; break;
    default: return;
    }
    if (xQueueSend(s_input, &input, 0) != pdTRUE) {
        atomic_store(&s_input_lost, true);
    }
}

static void notice(movement_notice_t message)
{
    s_view.notice = message;
    s_notice_until = esp_timer_get_time() + 3 * SECOND_US;
}

static bool store_result(esp_err_t error)
{
    if (error == ESP_OK) {
        return true;
    }
    // An interrupted NVS operation can have committed on Flash despite an error.
    // Reopen from Flash at the next startup before accepting another mutation.
    s_view.store_ready = false;
    movement_transfer_storage_failed();
    ESP_LOGE(TAG, "Local storage unavailable: %s", esp_err_to_name(error));
    return false;
}

static bool clock_read(int64_t at, uint32_t *stamp, uint32_t *subsecond_us)
{
    if (!s_view.clock_ready || at < s_clock.started_at_us) {
        return false;
    }
    if (!movement_clock_read(s_clock, at, stamp, subsecond_us)) {
        s_view.clock_ready = false;
        return false;
    }
    return true;
}

static bool clock_at(int64_t at, uint32_t *stamp)
{
    return clock_read(at, stamp, NULL);
}

static bool set_clock(movement_clock_sample_t sample, int64_t at)
{
    uint32_t stamp;
    if (!movement_clock_at(sample, at, &stamp) || !store_result(movement_store_set_clock(stamp))) {
        return false;
    }
    s_clock_seed = stamp;
    s_clock = sample;
    s_view.clock_ready = true;
    notice(MOVEMENT_NOTICE_CLOCK_SET);
    return true;
}

static bool save_heart_estimates(int64_t now)
{
    bool saved = false;
    bool audible = false;
    int64_t cutoff = now < s_heart_session.end_us ? now : s_heart_session.end_us;
    movement_heart_estimate_t estimate;
    while (s_view.store_ready && movement_sound_take_heart_estimate(cutoff, &estimate)) {
        uint32_t stamp;
        if (!clock_at(estimate.at_us, &stamp)) {
            continue;
        }
        movement_heart_quality_t quality = MOVEMENT_HEART_QUALITY_MEASURED;
        if (!estimate.bpm) {
            quality = MOVEMENT_HEART_QUALITY_MISSING;
        } else if (estimate.estimated) {
            quality = MOVEMENT_HEART_QUALITY_ESTIMATED;
        } else if (estimate.inferred) {
            quality = MOVEMENT_HEART_QUALITY_INFERRED;
        }
        movement_record_t record = movement_record_with_heart(stamp, (movement_heart_record_t){
            .automatic_bpm = estimate.bpm, .suspected_movement = estimate.suspected_movement,
            .heart_quality = quality,
        });
        if (!store_result(movement_monitor_store_append(&s_monitor, record))) {
            break;
        }
        s_view.heart = estimate.bpm ? MOVEMENT_HEART_SAVED : MOVEMENT_HEART_LOW_SIGNAL;
        s_heart_saved_until = esp_timer_get_time() + 3 * SECOND_US;
        saved = true;
        audible |= estimate.bpm != 0;
    }
    if (audible) {
        movement_sound_saved(s_view.settings.volume);
    }
    return saved;
}

static void align_heart_session_to_capture(void)
{
    if (s_heart_waiting_start && s_view.heart_capturing) {
        int64_t deadline = movement_sound_heart_deadline();
        if (deadline) {
            s_heart_session.end_us = deadline;
            s_heart_waiting_start = false;
        }
    }
}

static void stop_heart_check(int64_t now)
{
    if (s_view.heart_capturing) {
        movement_sound_cancel_heart_check();
        align_heart_session_to_capture();
        save_heart_estimates(now);
        s_view.heart_diagnostics = movement_sound_heart_diagnostics();
        s_view.heart_capturing = false;
        s_view.heart = MOVEMENT_HEART_READY;
    }
}

static bool leaving_heart_monitoring(void)
{
    switch (s_view.page) {
    case MOVEMENT_HEART_CHECK:
    case MOVEMENT_HEART_HISTORY:
    case MOVEMENT_HEART_TREND:
    case MOVEMENT_HEART_WAVEFORM:
    case MOVEMENT_HEART_CLEAR:
    case MOVEMENT_HEART_REVIEW:
    case MOVEMENT_HEART_SETTINGS:
        return true;
    case MOVEMENT_CLOCK:
        return s_clock_return_page == MOVEMENT_HEART_CHECK;
    default:
        return false;
    }
}

static void request_exit(movement_page_t destination)
{
    if (!leaving_heart_monitoring()) {
        s_view.page = destination;
        return;
    }
    s_heart_exit_from = s_view.page;
    s_heart_exit_to = destination;
    s_view.heart_exit = MOVEMENT_HEART_EXIT_CANCEL;
    s_view.page = MOVEMENT_HEART_EXIT;
}

static void open_clock(movement_page_t destination, int64_t at)
{
    stop_heart_check(at);
    uint32_t seed = s_clock_seed;
    clock_at(at, &seed);
    s_view.clock_editor = (movement_clock_editor_t){
        .date = movement_date_decode(seed),
        .field = MOVEMENT_YEAR,
    };
    s_view.clock_editor.date.second = 0;
    s_clock_return_page = destination;
    s_view.page = MOVEMENT_CLOCK;
}

static void confirm_clock(int64_t at)
{
    uint32_t stamp;
    if (movement_date_encode(s_view.clock_editor.date, &stamp)) {
        set_clock((movement_clock_sample_t){.stamp = stamp, .started_at_us = at}, at);
    }
    s_view.page = s_clock_return_page;
}

static int week_end_for(int day)
{
    // Anchor each seven-day group at the most recent date in the trend.
    return s_week_latest - (s_week_latest - day) / MOVEMENT_WEEK_DAYS * MOVEMENT_WEEK_DAYS;
}

static void update_week_bounds(int64_t at)
{
    uint32_t stamp;
    int today = clock_at(at, &stamp) ? (int)(stamp / MOVEMENT_DAY) : -1;
    int oldest = today;
    int newest = today;
    movement_date_bounds(&s_log, &oldest, &newest);
    int first = today >= 0 && today < oldest ? today : oldest;
    s_week_latest = newest > today ? newest : today;
    int first_week_start = week_end_for(first) - MOVEMENT_WEEK_DAYS + 1;
    s_week_first = first_week_start > 0 ? first_week_start : 0;
}

static void open_week(int64_t at)
{
    update_week_bounds(at);
    s_view.selected_day = s_week_latest;
    s_view.page = MOVEMENT_WEEK;
}

static bool viewing_today(void)
{
    return s_view.page == MOVEMENT_TODAY ||
           (s_view.page == MOVEMENT_TIMES && s_details_return_page == MOVEMENT_TODAY);
}

static movement_range_t selected_range(void)
{
    return viewing_today() && s_view.clock_ready && s_view.recent_chart ? movement_recent_range(s_view.now) :
           movement_day_range(s_view.selected_day);
}

static void open_details(void)
{
    s_view.history = (movement_history_t){0};
    s_view.history_selected = -1;
    s_view.filter = MOVEMENT_FILTER_ALL;
    s_details_return_page = s_view.page;
    s_view.page = MOVEMENT_TIMES;
}

static bool delete_detail(uint32_t sequence)
{
    if (!store_result(movement_store_delete(&s_log, sequence))) {
        return false;
    }
    for (unsigned kind = 0; kind < MOVEMENT_KIND_COUNT; ++kind) {
        if (s_last_manual_record[kind].sequence == sequence) {
            s_last_manual_record[kind].sequence = 0;
        } else if (s_last_manual_record[kind].sequence > sequence) {
            --s_last_manual_record[kind].sequence;
        }
    }
    return true;
}

static bool transfer_keeps_screen_on(void)
{
    return s_view.page == MOVEMENT_BACKUP &&
           (s_view.backup_ssid[0] || s_view.backup == MOVEMENT_BACKUP_CLOSING);
}

static void release_pending_backup(void)
{
    movement_backup_free_bundle(&s_pending_backup.bundle);
    s_pending_backup.staged_size = 0;
}

static void close_transfer(movement_backup_view_t result)
{
    esp_err_t error = movement_transfer_stop();
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Transfer cleanup failed: %s", esp_err_to_name(error));
        s_view.backup = MOVEMENT_BACKUP_CLOSING;
        s_after_close = result;
        s_close_retry_at = esp_timer_get_time() + SECOND_US;
        return;
    }

    release_pending_backup();
    s_view.backup_ssid[0] = '\0';
    s_view.backup = result;
    if (result == MOVEMENT_BACKUP_CANCELLED) {
        s_view.page = s_transfer_exit_page;
    }
}

static void finish_import(movement_backup_view_t result, movement_import_status_t status)
{
    release_pending_backup();
    movement_transfer_finish_import(status, s_view.backup_count);
    if (s_transfer_exit_requested) {
        close_transfer(MOVEMENT_BACKUP_CANCELLED);
    } else {
        s_view.backup = result;
    }
}

static esp_err_t prepare_backup(void)
{
    if (s_pending_backup.staged_size) {
        return movement_backup_stage_prepare(s_pending_backup.staged_size, &s_log, &s_monitor, &s_import_plan);
    }
    movement_backup_bundle_t *bundle = &s_pending_backup.bundle;
    movement_backup_merge_t merge = movement_backup_missing_details(&s_log, bundle);
    if (merge == MOVEMENT_BACKUP_MERGE_OK) {
        merge = movement_backup_missing_monitor(&s_monitor, bundle->monitor, bundle->monitor_count,
                                                &bundle->monitor_count, &s_import_plan.reviews);
    }
    s_import_plan.details = bundle->detail_count;
    s_import_plan.monitor = bundle->monitor_count;
    if (merge == MOVEMENT_BACKUP_MERGE_FULL) {
        return ESP_ERR_INVALID_SIZE;
    }
    return merge == MOVEMENT_BACKUP_MERGE_OK ? ESP_OK : ESP_ERR_NO_MEM;
}

static void prepare_import(void)
{
    s_pending_backup = movement_transfer_take_upload();
    s_import_plan = (movement_backup_plan_t){0};
    if (!s_view.store_ready) {
        finish_import(MOVEMENT_BACKUP_FAILED, MOVEMENT_IMPORT_FAILED);
        return;
    }

    esp_err_t error = prepare_backup();
    s_view.backup_count = s_import_plan.details + s_import_plan.monitor + s_import_plan.reviews.count;
    if (error == ESP_ERR_INVALID_SIZE) {
        finish_import(MOVEMENT_BACKUP_FULL, MOVEMENT_IMPORT_FULL);
    } else if (error == ESP_ERR_INVALID_ARG) {
        finish_import(MOVEMENT_BACKUP_FAILED, MOVEMENT_IMPORT_INVALID);
    } else if (error != ESP_OK) {
        ESP_LOGW(TAG, "Could not prepare backup: %s", esp_err_to_name(error));
        finish_import(MOVEMENT_BACKUP_FAILED, MOVEMENT_IMPORT_FAILED);
    } else if (!s_view.backup_count) {
        finish_import(MOVEMENT_BACKUP_NO_CHANGES, MOVEMENT_IMPORT_NO_CHANGES);
    } else {
        s_view.backup = MOVEMENT_BACKUP_CONFIRM;
        movement_transfer_set_import_status(MOVEMENT_IMPORT_READY, s_view.backup_count);
    }
}

static void open_transfer(bool phone_clock)
{
    s_view.page = MOVEMENT_BACKUP;
    s_view.backup = MOVEMENT_BACKUP_ONLINE;
    s_view.backup_seconds = 0;
    s_view.backup_count = 0;
    s_view.phone_clock = phone_clock;
    s_transfer_exit_page = phone_clock ? MOVEMENT_HOME : MOVEMENT_MENU;
    s_transfer_exit_requested = false;
    esp_err_t error = movement_transfer_start(phone_clock ? NULL : &s_log, phone_clock ? NULL : &s_monitor,
                                              !s_view.clock_ready,
                                              s_view.backup_ssid);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Transfer startup failed: %s", esp_err_to_name(error));
        close_transfer(MOVEMENT_BACKUP_FAILED);
    }
}

static bool update_transfer(int64_t now)
{
    if (!transfer_keeps_screen_on()) {
        return false;
    }
    if (s_view.backup == MOVEMENT_BACKUP_CLOSING) {
        if (now < s_close_retry_at) {
            return false;
        }
        close_transfer(s_after_close);
        return true;
    }
    unsigned seconds_left;
    movement_transfer_event_t event = movement_transfer_poll(now, &seconds_left);
    movement_clock_sample_t sample;
    bool received_clock = movement_transfer_take_clock(&sample);
    if (received_clock && set_clock(sample, esp_timer_get_time())) {
        ESP_LOGI(TAG, "Clock synchronized from phone");
    }
    switch (event) {
    case MOVEMENT_TRANSFER_EXPORTED:
        s_view.backup = MOVEMENT_BACKUP_SENT;
        return true;
    case MOVEMENT_TRANSFER_UPLOADED:
        prepare_import();
        return true;
    case MOVEMENT_TRANSFER_IMPORT_CONFIRMED:
        s_view.backup = MOVEMENT_BACKUP_SAVING;
        return true;
    case MOVEMENT_TRANSFER_RECORD_CHANGE: {
        movement_record_change_t change = movement_transfer_record_change();
        bool changed = s_view.store_ready && (change.remove ? delete_detail(change.sequence) :
            store_result(movement_store_update_time(&s_log, change.sequence, change.stamp)));
        movement_transfer_finish_record_change(changed);
        if (s_transfer_exit_requested) {
            close_transfer(MOVEMENT_BACKUP_CANCELLED);
        }
        return true;
    }
    case MOVEMENT_TRANSFER_IMPORT_CANCELLED:
        s_view.backup_count = 0;
        finish_import(MOVEMENT_BACKUP_ONLINE, MOVEMENT_IMPORT_CANCELLED);
        return true;
    case MOVEMENT_TRANSFER_CLOCK_RECEIVED:
        close_transfer(s_view.clock_ready ? MOVEMENT_BACKUP_CANCELLED : MOVEMENT_BACKUP_FAILED);
        return true;
    case MOVEMENT_TRANSFER_EXPIRED:
        close_transfer(MOVEMENT_BACKUP_CANCELLED);
        return true;
    case MOVEMENT_TRANSFER_ACTIVE: {
        bool changed = seconds_left != s_view.backup_seconds;
        s_view.backup_seconds = seconds_left;
        return changed || received_clock;
    }
    }
    return false;
}

static void leave_transfer(bool directly_home)
{
    if (directly_home) {
        s_transfer_exit_page = MOVEMENT_HOME;
    }
    if (transfer_keeps_screen_on()) {
        s_transfer_exit_requested = true;
        if (movement_transfer_request_stop()) {
            close_transfer(MOVEMENT_BACKUP_CANCELLED);
        }
    } else {
        s_view.page = s_transfer_exit_page;
    }
}

static void return_home(void)
{
    if (s_view.page == MOVEMENT_BACKUP) {
        leave_transfer(true);
    } else if (((s_view.page == MOVEMENT_CLEAR_RECORDS || s_view.page == MOVEMENT_HEART_CLEAR) &&
                s_view.clear == MOVEMENT_CLEAR_RUNNING) || s_view.record_saving ||
               s_view.heart_saving || s_view.page == MOVEMENT_HEART_EXIT) {
        return;
    } else {
        if (s_view.page == MOVEMENT_SETTINGS || s_view.page == MOVEMENT_CLEAR_RECORDS) {
            s_view.setting_editor.editing = false;
        }
        request_exit(MOVEMENT_HOME);
    }
}

static void transfer_action(key_action_t key)
{
    if (key.button != BSP_BTN_OK) {
        return;
    }
    if (key.held) {
        leave_transfer(false);
    } else if (s_view.phone_clock && s_view.backup == MOVEMENT_BACKUP_ONLINE && !s_view.clock_ready) {
        close_transfer(MOVEMENT_BACKUP_CANCELLED);
        if (s_view.page == MOVEMENT_HOME) {
            open_clock(MOVEMENT_HOME, key.received_at);
        }
    }
}

static void save_import(void)
{
    uint32_t details_before = s_log.last_sequence;
    bool saved = s_view.store_ready && store_result(s_pending_backup.staged_size ?
        movement_backup_stage_apply(&s_log, &s_monitor, &s_import_plan) :
        movement_monitor_store_import_bundle(&s_monitor, &s_log, &s_pending_backup.bundle, &s_import_plan.reviews));
    if (s_log.last_sequence != details_before) {
        movement_transfer_records_changed();
    }
    if (saved && s_view.selected_day < 0) {
        int oldest;
        movement_date_bounds(&s_log, &oldest, &s_view.selected_day);
    }
    finish_import(saved ? MOVEMENT_BACKUP_SAVED : MOVEMENT_BACKUP_FAILED,
                  saved ? MOVEMENT_IMPORT_SAVED : MOVEMENT_IMPORT_FAILED);
}

static unsigned record_wait_seconds(uint32_t stamp, int64_t at, movement_kind_t kind)
{
    if (s_view.settings.record_guard_disabled) {
        return 0;
    }
    // Within this boot, recalibration cannot change the elapsed time since recording.
    if (s_last_manual_record[kind].sequence) {
        return movement_record_wait_elapsed(at - s_last_manual_record[kind].at);
    }
    return movement_log_record_wait(&s_log, stamp, kind);
}

static void home_action(key_action_t key)
{
    if (key.button == BSP_BTN_OK) {
        if (key.held) {
            s_view.menu_item = MOVEMENT_MENU_UNDO;
            s_view.page = MOVEMENT_MENU;
        } else if (!s_view.clock_ready && s_view.store_ready) {
            open_clock(MOVEMENT_HOME, key.received_at);
        }
        return;
    }
    if (!s_view.store_ready) {
        return;
    }
    movement_kind_t kind = key.button == BSP_BTN_UP ? MOVEMENT_FETAL : MOVEMENT_CONTRACTION;
    movement_event_t *event = &s_events[kind];
    movement_event_time_t time = {.at_us = key.received_at};
    if (!event->active && !clock_read(time.at_us, &time.stamp, &time.subsecond_us)) {
        if (key.button == BSP_BTN_UP && key.held) {
            open_transfer(true);
        } else {
            open_clock(MOVEMENT_HOME, key.received_at);
        }
        return;
    }
    unsigned wait = !event->active && !key.held ? record_wait_seconds(time.stamp, time.at_us, kind) : 0;
    movement_record_t record;
    switch (movement_event_press(event, kind, key.held, time, wait, &record)) {
    case MOVEMENT_EVENT_BLOCKED:
        notice(MOVEMENT_NOTICE_RECORD_TOO_SOON);
        movement_sound_blocked(s_view.settings.volume);
        return;
    case MOVEMENT_EVENT_STARTED:
        notice(MOVEMENT_NOTICE_EVENT_STARTED);
        return;
    case MOVEMENT_EVENT_IN_PROGRESS:
        return;
    case MOVEMENT_EVENT_SAVE:
        break;
    }
    if (store_result(movement_store_append(&s_log, record))) {
        s_last_manual_record[kind].sequence = s_log.last_sequence;
        s_last_manual_record[kind].at = event->active ? event->start.at_us : time.at_us;
        *event = (movement_event_t){0};
        notice(MOVEMENT_NOTICE_SAVED);
        movement_sound_saved(s_view.settings.volume);
    }
}

static void clock_action(key_action_t key)
{
    if (s_view.record_saving) {
        return;
    }
    movement_clock_editor_t *editor = &s_view.clock_editor;
    bool record = s_view.page == MOVEMENT_RECORD_TIME;
    if (key.button != BSP_BTN_OK) {
        movement_clock_arrow(editor, key.button == BSP_BTN_UP, key.held);
        return;
    }
    if (key.held) {
        if (editor->editing) {
            movement_clock_cancel_field(editor);
        } else {
            s_view.page = record ? MOVEMENT_RECORD_ACTIONS : s_clock_return_page;
        }
        return;
    }
    if (movement_clock_confirm(editor)) {
        if (record) {
            s_view.record_saving = true;
        } else {
            confirm_clock(key.received_at);
        }
    }
}

static void details_action(key_action_t key)
{
    int selected = s_view.history_selected;
    int total = (int)s_view.history.total;
    if (key.button == BSP_BTN_OK) {
        if (selected < 0) {
            s_view.filter = (s_view.filter + 1) % MOVEMENT_FILTER_COUNT;
        } else if (s_view.store_ready) {
            unsigned row = (unsigned)selected % MOVEMENT_HISTORY_ROWS;
            if (row < s_view.history.count) {
                s_selected_sequence = s_view.history.sequences[row];
                s_view.selected_record = s_view.history.records[row];
                s_view.record_delete_selected = false;
                s_view.page = MOVEMENT_RECORD_ACTIONS;
            }
        }
        return;
    }
    int step = key.held ? MOVEMENT_HISTORY_ROWS : 1;
    int next = selected + (key.button == BSP_BTN_UP ? -step : step);
    s_view.history_selected = next < -1 ? -1 : next >= total ? total - 1 : next;
}

static int adjacent_forecast_hour(int current, bool forward)
{
    int step = forward ? 1 : -1;
    for (int hour = current + step; hour >= 0 && hour < MOVEMENT_HOURS_PER_DAY; hour += step) {
        if (s_view.hourly_forecast.mean_tenths[hour]) {
            return hour;
        }
    }
    return -1;
}

static void detail_options_action(key_action_t key)
{
    if (s_view.record_saving) {
        return;
    }
    if (s_view.page == MOVEMENT_RECORD_ACTIONS) {
        if (key.button != BSP_BTN_OK) {
            s_view.record_delete_selected = key.button == BSP_BTN_DOWN;
        } else if (key.held) {
            s_view.page = MOVEMENT_TIMES;
        } else if (s_view.record_delete_selected) {
            s_view.clear = MOVEMENT_CLEAR_CANCEL;
            s_view.page = MOVEMENT_RECORD_DELETE;
        } else {
            s_view.clock_editor = (movement_clock_editor_t){
                .date = movement_date_decode(s_view.selected_record.stamp),
                .field = MOVEMENT_YEAR,
                .show_seconds = true,
            };
            s_view.page = MOVEMENT_RECORD_TIME;
        }
    } else if (key.button != BSP_BTN_OK) {
        s_view.clear = key.button == BSP_BTN_DOWN ? MOVEMENT_CLEAR_ACCEPT : MOVEMENT_CLEAR_CANCEL;
    } else if (key.held || s_view.clear == MOVEMENT_CLEAR_CANCEL) {
        s_view.page = MOVEMENT_RECORD_ACTIONS;
    } else {
        s_view.record_saving = true;
    }
}

static void save_detail_change(void)
{
    if (s_view.page == MOVEMENT_RECORD_DELETE) {
        if (delete_detail(s_selected_sequence)) {
            notice(MOVEMENT_NOTICE_RECORD_DELETED);
        }
    } else {
        uint32_t stamp;
        if (movement_date_encode(s_view.clock_editor.date, &stamp) &&
            store_result(movement_store_update_time(&s_log, s_selected_sequence, stamp))) {
            notice(MOVEMENT_NOTICE_RECORD_CHANGED);
        }
    }
    s_view.record_saving = false;
    s_view.page = MOVEMENT_TIMES;
}

static bool save_settings(movement_settings_t updated)
{
    esp_err_t error = movement_store_set_settings(updated);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Settings save failed: %s", esp_err_to_name(error));
        notice(MOVEMENT_NOTICE_SETTINGS_SAVE_FAILED);
        return false;
    }
    s_view.settings = updated;
    notice(MOVEMENT_NOTICE_SETTINGS_SAVED);
    return true;
}

static void apply_heart_settings(void)
{
    movement_sound_set_heart_settings(s_view.settings.heart_analysis_rate, s_view.settings.heart_movement_min_bpm,
                                     s_view.settings.heart_min_coverage_seconds);
}

static void open_clear_records(void)
{
    if (!s_log.count) {
        notice(MOVEMENT_NOTICE_NO_RECORD);
        return;
    }
    s_view.clear_count = s_log.count;
    s_view.clear = MOVEMENT_CLEAR_CANCEL;
    s_view.page = MOVEMENT_CLEAR_RECORDS;
}

static void settings_action(key_action_t key)
{
    movement_settings_editor_t *editor = &s_view.setting_editor;
    bool heart = s_view.page == MOVEMENT_HEART_SETTINGS;
    if (key.button != BSP_BTN_OK) {
        movement_settings_arrow(editor, &s_view.settings_draft, key.button == BSP_BTN_UP, key.held);
        return;
    }
    if (key.held) {
        if (editor->editing) {
            s_view.settings_draft = s_settings_before_field;
            editor->editing = false;
        } else {
            s_view.page = heart ? MOVEMENT_HEART_CHECK : MOVEMENT_MENU;
        }
        return;
    }
    if (!s_view.store_ready) {
        return;
    }

    if (!editor->editing) {
        s_settings_before_field = s_view.settings_draft;
    }
    switch (movement_settings_confirm(editor)) {
    case MOVEMENT_SETTINGS_SAVE:
        if (save_settings(s_view.settings_draft)) {
            if (heart) {
                apply_heart_settings();
            }
            s_view.page = heart ? MOVEMENT_HEART_CHECK : MOVEMENT_MENU;
        }
        break;
    case MOVEMENT_SETTINGS_OPEN_CLEAR:
        if (heart) {
            s_view.clear = MOVEMENT_CLEAR_CANCEL;
            s_view.page = MOVEMENT_HEART_CLEAR;
        } else {
            open_clear_records();
        }
        break;
    case MOVEMENT_SETTINGS_OPEN_CLOCK:
        open_clock(MOVEMENT_SETTINGS, key.received_at);
        break;
    case MOVEMENT_SETTINGS_STAY:
        break;
    }
}

static void clear_records_action(key_action_t key)
{
    if (s_view.clear == MOVEMENT_CLEAR_RUNNING) {
        return;
    }
    if (key.button == BSP_BTN_OK) {
        bool heart = s_view.page == MOVEMENT_HEART_CLEAR;
        if (key.held || s_view.clear == MOVEMENT_CLEAR_CANCEL) {
            s_view.page = heart ? MOVEMENT_HEART_SETTINGS : MOVEMENT_SETTINGS;
        } else {
            if (heart) {
                stop_heart_check(key.received_at);
            }
            s_view.clear = MOVEMENT_CLEAR_RUNNING;
        }
    } else if (!key.held) {
        s_view.clear = key.button == BSP_BTN_DOWN ? MOVEMENT_CLEAR_ACCEPT : MOVEMENT_CLEAR_CANCEL;
    }
}

static void clear_records(void)
{
    if (store_result(movement_store_clear(&s_log))) {
        for (unsigned kind = 0; kind < MOVEMENT_KIND_COUNT; ++kind) {
            s_last_manual_record[kind].sequence = 0;
            s_events[kind] = (movement_event_t){0};
        }
        notice(MOVEMENT_NOTICE_CLEARED);
    }
    s_view.page = MOVEMENT_SETTINGS;
}

static bool clear_heart_records(void)
{
    if (!s_view.store_ready || !store_result(movement_monitor_store_clear(&s_monitor))) {
        s_view.heart = MOVEMENT_HEART_CLEAR_FAILED;
        return false;
    }
    movement_sound_clear_heart_signal();
    s_view.heart_diagnostics = (movement_heart_diagnostics_t){0};
    s_view.heart_waveform.count = 0;
    s_view.heart = MOVEMENT_HEART_CLEARED;
    s_view.heart_pending = 0;
    s_view.heart_movement_saved = 0;
    s_view.heart_offset = 0;
    s_view.heart_count = 0;
    s_view.heart_total = 0;
    s_view.heart_selected = MOVEMENT_HEART_START;
    s_heart_review_through = 0;
    s_heart_retry_at = 0;
    return true;
}

static bool complete_pending_clear(void)
{
    bool clearing_on_exit = s_view.page == MOVEMENT_HEART_EXIT && s_view.heart_exit == MOVEMENT_HEART_EXIT_CLEARING;
    bool clearing_in_settings = s_view.page == MOVEMENT_HEART_CLEAR && s_view.clear == MOVEMENT_CLEAR_RUNNING;
    // Wait for the audio worker's final waveform before discarding the session data.
    if ((clearing_on_exit || clearing_in_settings) && movement_sound_heart_state() == MOVEMENT_SOUND_HEART_STOPPING) {
        return false;
    }
    if (clearing_on_exit) {
        if (clear_heart_records()) {
            s_view.page = s_heart_exit_to;
        } else {
            s_view.heart_exit = MOVEMENT_HEART_EXIT_FAILED;
        }
        return true;
    }
    if (clearing_in_settings) {
        if (clear_heart_records()) {
            notice(MOVEMENT_NOTICE_CLEARED);
        }
        s_view.page = MOVEMENT_HEART_SETTINGS;
        return true;
    }
    if (s_view.page == MOVEMENT_CLEAR_RECORDS && s_view.clear == MOVEMENT_CLEAR_RUNNING) {
        clear_records();
        return true;
    }
    return false;
}

static void finish_heart_session(movement_heart_view_t status, int64_t now)
{
    stop_heart_check(now);
    s_heart_session = (movement_heart_session_t){0};
    s_heart_waiting_start = false;
    s_view.heart_seconds_left = 0;
    s_view.heart_paused = false;
    s_view.heart = status;
    if (!movement_heart_action_visible(&s_view, s_view.heart_selected)) {
        s_view.heart_selected = MOVEMENT_HEART_START;
    }
    movement_sound_heart_stopped(s_view.settings.volume);
}

static void heart_exit_action(key_action_t key)
{
    if (s_view.heart_exit == MOVEMENT_HEART_EXIT_CLEARING) {
        return;
    }
    if (s_view.heart_exit == MOVEMENT_HEART_EXIT_FAILED) {
        if (key.button == BSP_BTN_OK) {
            s_view.page = s_heart_exit_to;
        }
        return;
    }
    if (key.button != BSP_BTN_OK) {
        if (!key.held) {
            s_view.heart_exit = key.button == BSP_BTN_DOWN ? MOVEMENT_HEART_EXIT_ACCEPT : MOVEMENT_HEART_EXIT_CANCEL;
        }
        return;
    }
    if (key.held || s_view.heart_exit == MOVEMENT_HEART_EXIT_CANCEL) {
        s_view.page = s_heart_exit_from;
        return;
    }
    if (s_heart_session.end_us || s_heart_session.paused_us) {
        finish_heart_session(MOVEMENT_HEART_STOPPED, key.received_at);
    }
    s_view.heart_exit = MOVEMENT_HEART_EXIT_CLEARING;
}

static void toggle_heart_session(int64_t at)
{
    if (s_heart_session.end_us) {
        stop_heart_check(at);
        // A key can arrive before the audio worker has finished preparing.
        int64_t earliest_pause = s_heart_session.end_us - HEART_SESSION_SECONDS * SECOND_US;
        int64_t pause_at = s_heart_waiting_start || at < earliest_pause ? earliest_pause : at;
        if (movement_heart_session_pause(&s_heart_session, pause_at)) {
            s_view.heart_paused = true;
            s_view.heart = MOVEMENT_HEART_READY;
        } else {
            finish_heart_session(MOVEMENT_HEART_FINISHED, at);
        }
    } else if (s_view.store_ready) {
        uint32_t stamp;
        if (!clock_at(at, &stamp)) {
            open_clock(MOVEMENT_HEART_CHECK, at);
        } else {
            if (s_heart_session.paused_us) {
                movement_heart_session_resume(&s_heart_session, at);
            } else {
                movement_heart_session_begin(&s_heart_session, at);
                s_heart_waiting_start = true;
            }
            s_view.heart_paused = false;
            s_view.heart = MOVEMENT_HEART_READY;
            s_heart_retry_at = 0;
        }
    }
    s_view.heart_seconds_left = s_heart_waiting_start ? HEART_SESSION_SECONDS :
                               movement_heart_session_seconds_left(&s_heart_session, at);
}

static void heart_action(key_action_t key)
{
    if (key.button == BSP_BTN_OK && key.held) {
        request_exit(MOVEMENT_MENU);
        return;
    }
    if (key.button != BSP_BTN_OK) {
        unsigned step = key.button == BSP_BTN_UP ? MOVEMENT_HEART_ACTION_COUNT - 1 : 1;
        do {
            s_view.heart_selected = (s_view.heart_selected + step) % MOVEMENT_HEART_ACTION_COUNT;
        } while (!movement_heart_action_visible(&s_view, s_view.heart_selected));
        return;
    }

    switch (s_view.heart_selected) {
    case MOVEMENT_HEART_START:
        toggle_heart_session(key.received_at);
        break;
    case MOVEMENT_HEART_STOP:
        finish_heart_session(MOVEMENT_HEART_STOPPED, key.received_at);
        break;
    case MOVEMENT_HEART_SHOW_TREND:
        s_view.heart_offset = 0;
        s_view.page = MOVEMENT_HEART_TREND;
        break;
    case MOVEMENT_HEART_SHOW_WAVEFORM:
        s_view.page = MOVEMENT_HEART_WAVEFORM;
        break;
    case MOVEMENT_HEART_SAVE_MOVEMENT:
        if (!s_heart_session.end_us && s_view.store_ready && s_view.heart_pending) {
            s_heart_review_through = s_monitor.last_sequence;
            s_view.heart_offset = 0;
            s_view.page = MOVEMENT_HEART_REVIEW;
        }
        break;
    case MOVEMENT_HEART_SHOW_SETTINGS:
        if (s_view.store_ready) {
            s_view.settings_draft = s_view.settings;
            s_view.setting_editor = (movement_settings_editor_t){.field = MOVEMENT_SETTING_HEART_ANALYSIS_RATE};
            s_view.page = MOVEMENT_HEART_SETTINGS;
        }
        break;
    case MOVEMENT_HEART_ACTION_COUNT:
        break;
    }
}

static void heart_history_action(key_action_t key)
{
    if (s_view.heart_saving) {
        return;
    }
    unsigned rows = s_view.page == MOVEMENT_HEART_TREND ? MOVEMENT_HEART_TREND_POINTS : MOVEMENT_HEART_HISTORY_ROWS;
    if (key.button == BSP_BTN_OK && key.held) {
        if (s_view.page == MOVEMENT_HEART_HISTORY) {
            s_view.heart_offset = s_view.heart_offset / MOVEMENT_HEART_TREND_POINTS * MOVEMENT_HEART_TREND_POINTS;
            s_view.page = MOVEMENT_HEART_TREND;
        } else {
            s_view.page = MOVEMENT_HEART_CHECK;
        }
    } else if (key.button == BSP_BTN_OK && s_view.page == MOVEMENT_HEART_TREND) {
        s_view.page = MOVEMENT_HEART_HISTORY;
    } else if (key.button == BSP_BTN_OK && s_view.page == MOVEMENT_HEART_REVIEW && s_view.heart_pending) {
        s_view.heart_saving = true;
    } else if (key.button == BSP_BTN_UP && s_view.heart_offset >= rows) {
        s_view.heart_offset -= rows;
    } else if (key.button == BSP_BTN_DOWN && s_view.heart_offset + rows < s_view.heart_total) {
        s_view.heart_offset += rows;
    }
}

static void save_heart_movement(void)
{
    esp_err_t error = movement_monitor_store_save_movements(&s_monitor, &s_log, s_heart_review_through);
    if (error == ESP_ERR_INVALID_SIZE) {
        s_view.heart = MOVEMENT_HEART_STORAGE_FULL;
    } else if (error != ESP_ERR_NO_MEM && store_result(error)) {
        s_view.heart_movement_saved = s_view.heart_pending;
        s_view.heart_pending = 0;
        s_view.heart = MOVEMENT_HEART_MOVEMENT_SAVED;
        movement_sound_saved(s_view.settings.volume);
    } else {
        s_view.heart = MOVEMENT_HEART_MOVEMENT_SAVE_FAILED;
    }
    s_view.heart_saving = false;
    s_view.page = MOVEMENT_HEART_CHECK;
}

static bool update_heart_check(int64_t now)
{
    movement_heart_diagnostics_t diagnostics = movement_sound_heart_diagnostics();
    bool meter_changed = diagnostics.seconds != s_view.heart_diagnostics.seconds ||
                         diagnostics.analyzed_windows != s_view.heart_diagnostics.analyzed_windows ||
                         diagnostics.candidate_bpm != s_view.heart_diagnostics.candidate_bpm;
    s_view.heart_diagnostics = diagnostics;
    bool saved = save_heart_estimates(now);
    bool diagnostics_visible = s_view.page == MOVEMENT_HEART_CHECK || s_view.page == MOVEMENT_HEART_WAVEFORM;
    if (movement_sound_heart_state() == MOVEMENT_SOUND_HEART_ERROR) {
        s_view.heart_capturing = false;
        s_view.heart = MOVEMENT_HEART_MIC_ERROR;
        s_heart_retry_at = now + HEART_RETRY_US;
        return saved || diagnostics_visible;
    }
    if ((s_view.heart == MOVEMENT_HEART_SAVED || s_view.heart == MOVEMENT_HEART_LOW_SIGNAL) &&
        now >= s_heart_saved_until) {
        s_view.heart = MOVEMENT_HEART_LISTENING;
        meter_changed = true;
    }
    return saved || (meter_changed && diagnostics_visible);
}

static bool heart_capture_available(void)
{
    // Opening the confirmation must not resume capture from a page that suspended it.
    movement_page_t page = s_view.page == MOVEMENT_HEART_EXIT ? s_heart_exit_from : s_view.page;
    return s_view.store_ready && s_view.clock_ready &&
           page != MOVEMENT_BACKUP && page != MOVEMENT_CLOCK &&
           page != MOVEMENT_CLEAR_RECORDS && !(page == MOVEMENT_HEART_CLEAR && s_view.clear == MOVEMENT_CLEAR_RUNNING);
}

static bool update_heart_session(int64_t now)
{
    if (!s_heart_session.end_us) {
        return false;
    }
    align_heart_session_to_capture();
    unsigned seconds = movement_heart_session_seconds_left(&s_heart_session, now);
    if (!seconds) {
        // Let the worker publish its last DMA block. It still rejects audio received after the deadline.
        if (s_view.heart_capturing && movement_sound_heart_state() == MOVEMENT_SOUND_HEART_RUNNING &&
            now - s_heart_session.end_us < HEART_FINISH_WAIT_US) {
            bool changed = s_view.heart_seconds_left != 0;
            s_view.heart_seconds_left = 0;
            return save_heart_estimates(now) || changed;
        }
        finish_heart_session(MOVEMENT_HEART_FINISHED, now);
        return true;
    }
    if (s_heart_waiting_start) {
        seconds = HEART_SESSION_SECONDS;
    }
    bool changed = seconds != s_view.heart_seconds_left && s_view.page == MOVEMENT_HEART_CHECK;
    s_view.heart_seconds_left = seconds;
    if (s_view.heart_capturing) {
        changed |= update_heart_check(now);
        if (!heart_capture_available()) {
            stop_heart_check(now);
            return true;
        }
    }
    if (!s_view.heart_capturing && heart_capture_available() && now >= s_heart_retry_at &&
        movement_sound_heart_state() != MOVEMENT_SOUND_HEART_STOPPING) {
        s_view.heart_capturing = movement_sound_start_heart_check(s_heart_session.end_us, s_heart_waiting_start);
        if (s_view.heart_capturing) {
            s_view.heart_diagnostics = movement_sound_heart_diagnostics();
            s_view.heart = MOVEMENT_HEART_LISTENING;
        } else {
            s_view.heart = MOVEMENT_HEART_MIC_ERROR;
            s_heart_retry_at = now + HEART_RETRY_US;
        }
        return changed || s_view.page == MOVEMENT_HEART_CHECK || s_view.page == MOVEMENT_HEART_WAVEFORM;
    }
    return changed;
}

static void handle_action(key_action_t key)
{
    if (s_view.page == MOVEMENT_HOME) {
        home_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_CLOCK || s_view.page == MOVEMENT_RECORD_TIME) {
        clock_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_RECORD_ACTIONS || s_view.page == MOVEMENT_RECORD_DELETE) {
        detail_options_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_SETTINGS || s_view.page == MOVEMENT_HEART_SETTINGS) {
        settings_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_CLEAR_RECORDS || s_view.page == MOVEMENT_HEART_CLEAR) {
        clear_records_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_BACKUP) {
        transfer_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_HEART_GUIDE) {
        if (key.button == BSP_BTN_OK) {
            s_view.page = key.held ? MOVEMENT_MENU : MOVEMENT_HEART_CHECK;
        }
        return;
    }
    if (s_view.page == MOVEMENT_HEART_CHECK) {
        heart_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_HEART_EXIT) {
        heart_exit_action(key);
        return;
    }
    if (s_view.page == MOVEMENT_HEART_WAVEFORM) {
        if (key.button == BSP_BTN_OK && key.held) {
            s_view.page = MOVEMENT_HEART_CHECK;
        }
        return;
    }
    if (s_view.page == MOVEMENT_HEART_HISTORY || s_view.page == MOVEMENT_HEART_TREND ||
        s_view.page == MOVEMENT_HEART_REVIEW) {
        heart_history_action(key);
        return;
    }
    if (key.button == BSP_BTN_OK && key.held) {
        if (s_view.page == MOVEMENT_TIMES) {
            s_view.page = s_details_return_page;
        } else if (s_view.page == MOVEMENT_DAY_CHART) {
            update_week_bounds(key.received_at);
            if (s_view.selected_day > s_week_latest) {
                s_view.selected_day = s_week_latest;
            } else if (s_view.selected_day < s_week_first) {
                s_view.selected_day = s_week_first;
            }
            s_view.page = MOVEMENT_WEEK;
        } else if (s_view.page == MOVEMENT_UNDO || s_view.page == MOVEMENT_TODAY || s_view.page == MOVEMENT_WEEK) {
            s_view.page = MOVEMENT_MENU;
        } else {
            s_view.page = MOVEMENT_HOME;
        }
        return;
    }

    switch (s_view.page) {
    case MOVEMENT_WEEK:
        if (s_view.selected_day < 0) {
            break;
        }
        if (key.button == BSP_BTN_OK) {
            s_view.page = MOVEMENT_DAY_CHART;
        } else {
            int step = key.held ? MOVEMENT_WEEK_DAYS : 1;
            int day = s_view.selected_day + (key.button == BSP_BTN_UP ? -step : step);
            if (day < s_week_first) {
                day = s_week_first;
            } else if (day > s_week_latest) {
                day = s_week_latest;
            }
            s_view.selected_day = day;
        }
        break;
    case MOVEMENT_DAY_CHART:
        if (key.button == BSP_BTN_OK) {
            open_details();
        } else {
            int day;
            if (movement_adjacent_day(&s_log, s_view.selected_day, key.button == BSP_BTN_DOWN, &day)) {
                s_view.selected_day = day;
            }
        }
        break;
    case MOVEMENT_TODAY:
        if (key.button == BSP_BTN_OK) {
            if (s_view.clock_ready) {
                open_details();
            }
        } else if (key.held && !s_view.recent_chart && s_view.forecast_hour >= 0) {
            int hour = adjacent_forecast_hour(s_view.forecast_hour, key.button == BSP_BTN_DOWN);
            if (hour >= 0) {
                s_view.forecast_hour = hour;
            }
        } else {
            s_view.recent_chart = key.button == BSP_BTN_DOWN;
        }
        break;
    case MOVEMENT_TIMES:
        details_action(key);
        break;
    case MOVEMENT_MENU:
        if (key.button != BSP_BTN_OK) {
            unsigned step = key.button == BSP_BTN_UP ? MOVEMENT_MENU_ITEM_COUNT - 1 : 1;
            s_view.menu_item = (s_view.menu_item + step) % MOVEMENT_MENU_ITEM_COUNT;
        } else {
            switch (s_view.menu_item) {
            case MOVEMENT_MENU_UNDO:
                if (s_view.store_ready && movement_log_latest_entry(&s_log, NULL, NULL)) {
                    s_view.page = MOVEMENT_UNDO;
                } else {
                    notice(MOVEMENT_NOTICE_NO_RECORD);
                }
                break;
            case MOVEMENT_MENU_TODAY:
                s_view.recent_chart = false;
                s_view.forecast_hour = -1;
                s_view.page = MOVEMENT_TODAY;
                break;
            case MOVEMENT_MENU_WEEK:
                open_week(key.received_at);
                break;
            case MOVEMENT_MENU_BACKUP:
                if (s_view.store_ready) {
                    open_transfer(false);
                }
                break;
            case MOVEMENT_MENU_HEART_CHECK:
                s_view.heart_selected = MOVEMENT_HEART_START;
                s_view.heart_offset = 0;
                s_view.page = MOVEMENT_HEART_GUIDE;
                break;
            case MOVEMENT_MENU_SETTINGS:
                s_view.settings_draft = s_view.settings;
                s_view.setting_editor = (movement_settings_editor_t){.field = MOVEMENT_SETTING_CLOCK};
                s_view.page = MOVEMENT_SETTINGS;
                break;
            }
        }
        break;
    case MOVEMENT_UNDO:
        if (key.button == BSP_BTN_OK && s_view.store_ready) {
            uint32_t sequence;
            if (movement_log_latest_entry(&s_log, NULL, &sequence) && delete_detail(sequence)) {
                notice(MOVEMENT_NOTICE_UNDONE);
            }
            s_view.page = MOVEMENT_HOME;
        }
        break;
    case MOVEMENT_HOME:
    case MOVEMENT_SETTINGS:
    case MOVEMENT_CLEAR_RECORDS:
    case MOVEMENT_CLOCK:
    case MOVEMENT_BACKUP:
    case MOVEMENT_HEART_GUIDE:
    case MOVEMENT_HEART_CHECK:
    case MOVEMENT_HEART_HISTORY:
    case MOVEMENT_HEART_TREND:
    case MOVEMENT_HEART_WAVEFORM:
    case MOVEMENT_HEART_CLEAR:
    case MOVEMENT_HEART_REVIEW:
    case MOVEMENT_HEART_EXIT:
    case MOVEMENT_HEART_SETTINGS:
    case MOVEMENT_RECORD_TIME:
    case MOVEMENT_RECORD_ACTIONS:
    case MOVEMENT_RECORD_DELETE:
        break;
    }
}

static void on_refresh_ready(lv_event_t *event)
{
    (void)event;
    atomic_store(&s_wake_redraw_pending, false);
}

static void refresh_heart_history(void)
{
    unsigned limit = 0;
    bool review = s_view.page == MOVEMENT_HEART_REVIEW;
    if (s_view.page == MOVEMENT_HEART_HISTORY || review) {
        limit = MOVEMENT_HEART_HISTORY_ROWS;
    } else if (s_view.page == MOVEMENT_HEART_TREND) {
        limit = MOVEMENT_HEART_TREND_POINTS;
    }
    s_view.heart_count = movement_heart_history(&s_monitor, review, s_view.heart_offset, s_view.heart_history,
                                                limit, &s_view.heart_total);
    if (review) {
        s_view.heart_pending = s_view.heart_total;
    } else if (s_view.page == MOVEMENT_HEART_CHECK) {
        movement_heart_history(&s_monitor, true, 0, NULL, 0, &s_view.heart_pending);
        if (!movement_heart_action_visible(&s_view, s_view.heart_selected)) {
            s_view.heart_selected = MOVEMENT_HEART_START;
        }
    }
}

static bool refresh_view(int64_t now, bool redraw, bool waking)
{
    s_view.has_latest = movement_log_latest_entry(&s_log, &s_view.latest, NULL);
    if (viewing_today()) {
        int today = clock_at(now, &s_view.now) ? (int)(s_view.now / MOVEMENT_DAY) : -1;
        if (s_view.selected_day != today) {
            s_view.selected_day = today;
            s_view.history_selected = -1;
            s_view.forecast_hour = -1;
        }
    }
    switch (s_view.page) {
    case MOVEMENT_HOME: {
        bool was_set = s_view.clock_ready;
        uint32_t previous_minute = s_view.now / 60;
        movement_home_stats_t previous = s_view.home;
        bool changed = false;
        if (clock_at(now, &s_view.now)) {
            s_view.home = movement_home_stats(&s_log, s_view.now);
        }
        for (unsigned kind = 0; kind < MOVEMENT_KIND_COUNT; ++kind) {
            bool timing = s_events[kind].active;
            uint32_t elapsed = movement_event_elapsed(&s_events[kind], now);
            unsigned wait = !timing && s_view.clock_ready && s_view.store_ready &&
                            (s_last_manual_record[kind].sequence || s_view.home.recent_hour[kind]) ?
                            record_wait_seconds(s_view.now, now, kind) : 0;
            changed |= previous.recent_hour[kind] != s_view.home.recent_hour[kind] ||
                       s_view.record_wait_seconds[kind] != wait || s_view.timing[kind] != timing ||
                       s_view.elapsed_seconds[kind] != elapsed;
            s_view.record_wait_seconds[kind] = wait;
            s_view.timing[kind] = timing;
            s_view.elapsed_seconds[kind] = elapsed;
        }
        if (!redraw && !changed && was_set == s_view.clock_ready && previous_minute == s_view.now / 60) {
            return true;
        }
        break;
    }
    case MOVEMENT_WEEK:
        if (s_view.selected_day >= 0) {
            s_view.week_end = week_end_for(s_view.selected_day);
            s_view.week_start = s_view.week_end >= MOVEMENT_WEEK_DAYS - 1 ? s_view.week_end - MOVEMENT_WEEK_DAYS + 1 : 0;
            s_view.chart_range = (movement_range_t){.start = movement_day_range(s_view.week_start).start,
                                                    .end = movement_day_range(s_view.week_end).end};
            s_view.stats = movement_range_stats(&s_log, s_view.chart_range, MOVEMENT_DAY);
        }
        break;
    case MOVEMENT_TIMES: {
        unsigned page = s_view.history_selected < 0 ? 0 : (unsigned)s_view.history_selected / MOVEMENT_HISTORY_ROWS;
        s_view.history = movement_history(&s_log, selected_range(), s_view.filter, page);
        if (s_view.history_selected >= (int)s_view.history.total) {
            s_view.history_selected = (int)s_view.history.total - 1;
        }
        break;
    }
    case MOVEMENT_DAY_CHART:
        s_view.chart_range = movement_day_range(s_view.selected_day);
        s_view.stats = movement_range_stats(&s_log, s_view.chart_range, MOVEMENT_HOUR);
        break;
    case MOVEMENT_TODAY:
        s_view.chart_range = selected_range();
        s_view.stats = movement_range_stats(&s_log, s_view.chart_range,
                                            s_view.recent_chart ? MOVEMENT_HOUR / MOVEMENT_RECENT_BINS : MOVEMENT_HOUR);
        s_view.hourly_forecast = !s_view.recent_chart && s_view.clock_ready ?
            movement_today_hour_reference(&s_log, s_view.now) : (movement_hour_reference_t){0};
        if (s_view.forecast_hour < 0 || !s_view.hourly_forecast.mean_tenths[s_view.forecast_hour]) {
            s_view.forecast_hour = adjacent_forecast_hour(-1, true);
        }
        break;
    case MOVEMENT_HEART_CHECK:
    case MOVEMENT_HEART_HISTORY:
    case MOVEMENT_HEART_TREND:
    case MOVEMENT_HEART_REVIEW:
        refresh_heart_history();
        break;
    default:
        break;
    }
    if (!bsp_lvgl_lock(50)) {
        return false;
    }
    movement_ui_draw(&s_view);
    if (waking) {
        // Use the LVGL task's stack for the full-frame wake redraw.
        atomic_store(&s_wake_redraw_pending, true);
        lv_obj_invalidate(lv_screen_active());
    }
    bsp_lvgl_unlock();
    return true;
}

static void load_storage(void)
{
    movement_date_t build_date = {.year = MOVEMENT_FIRST_YEAR, .month = 1, .day = 1};
    if (sscanf(MOVEMENT_BUILD_DATE, "%d-%d-%d", &build_date.year, &build_date.month,
               &build_date.day) == 3) {
        movement_date_encode(build_date, &s_clock_seed);
    }
    s_view.store_ready = store_result(movement_store_open(&s_log)) &&
                         store_result(movement_monitor_store_open(&s_monitor, &s_log));
    if (!s_view.store_ready) {
        return;
    }
    esp_err_t settings_error = movement_store_get_settings(&s_view.settings);
    if (settings_error != ESP_OK) {
        ESP_LOGW(TAG, "Using default settings: %s", esp_err_to_name(settings_error));
    }
    apply_heart_settings();
    uint32_t saved;
    if (movement_store_get_clock(&saved) == ESP_OK) {
        s_clock_seed = saved;
    }
    if (s_log.count) {
        uint32_t last = movement_log_record(&s_log, 0).stamp;
        if (last > s_clock_seed) {
            s_clock_seed = last;
        }
    }
    if (s_monitor.count) {
        uint32_t last = movement_log_record(&s_monitor, 0).stamp;
        if (last > s_clock_seed) {
            s_clock_seed = last;
        }
    }
}

static TickType_t wait_until(TickType_t wait, int64_t deadline, int64_t now)
{
    int64_t remaining = deadline - now;
    TickType_t ticks = remaining <= 0 ? 0 : pdMS_TO_TICKS((remaining + 999) / 1000) + 1;
    return ticks < wait ? ticks : wait;
}

static TickType_t input_wait(const movement_idle_t *idle, int64_t now)
{
    TickType_t wait = pdMS_TO_TICKS(INPUT_POLL_MS);
    if (idle->screen == MOVEMENT_SCREEN_OFF && !s_view.heart_capturing && !s_heart_session.end_us) {
        wait = portMAX_DELAY;
    }
    if (idle->home_deadline_us) {
        wait = wait_until(wait, idle->home_deadline_us, now);
    }
    if (s_heart_session.end_us > now) {
        wait = wait_until(wait, s_heart_session.end_us, now);
    }
    return wait;
}

void app_main(void)
{
    // Hold the APB at its normal rate so LCD backlight PWM and board buses keep their timing.
    esp_pm_config_t power = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = 80,
        .light_sleep_enable = false,
    };
    esp_err_t power_error = esp_pm_configure(&power);
    if (power_error != ESP_OK) {
        ESP_LOGW(TAG, "CPU frequency scaling unavailable: %s", esp_err_to_name(power_error));
    }
    lv_display_t *display = bsp_display_init() == ESP_OK ? bsp_lvgl_init() : NULL;
    if (!display || !bsp_lvgl_lock(1000)) {
        ESP_LOGE(TAG, "Display initialization failed");
        return;
    }
    const uint32_t event_count = lv_display_get_event_count(display);
    lv_display_add_event_cb(display, on_refresh_ready, LV_EVENT_REFR_READY, NULL);
    const bool wait_for_refresh = lv_display_get_event_count(display) == event_count + 1;
    if (!wait_for_refresh) {
        ESP_LOGW(TAG, "Display refresh notification unavailable");
    }
    movement_ui_init();
    bsp_lvgl_unlock();

    load_storage();
    s_input = xQueueCreate(32, sizeof(key_input_t));
    s_view.buttons_ready = s_input && bsp_button_init(on_button, NULL) == ESP_OK;
    if (!s_view.buttons_ready) {
        ESP_LOGE(TAG, "Button initialization failed");
    }

    if (s_view.store_ready && s_view.buttons_ready && !s_view.clock_ready) {
        open_transfer(true);
    }
    refresh_view(esp_timer_get_time(), true, false);
    bsp_display_backlight(s_view.settings.brightness);
    esp_err_t battery_status = bsp_battery_init();
    // First-SOC timeout retains the gauge handle for later reads.
    const bool poll_battery = battery_status == ESP_OK || battery_status == ESP_ERR_TIMEOUT;
    ESP_LOGI(TAG, "Offline movement assistant ready, heap free=%u, largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    movement_idle_t idle = {.last_input_us = esp_timer_get_time()};
    movement_page_t press_page[BSP_BTN_COUNT] = {0};
    int64_t pressed_at[BSP_BTN_COUNT] = {0};
    int64_t next_battery_sample = 0;
    int64_t rendered_second = -1;
    bool dirty = true;
    bool waking = false;
    for (;;) {
        movement_screen_t previous = idle.screen;
        uint8_t previous_brightness = movement_display_settings(&s_view)->brightness;
        TickType_t wait = input_wait(&idle, esp_timer_get_time());
        key_input_t input = {0};
        bool received = false;
        if (s_input) {
            received = xQueueReceive(s_input, &input, wait) == pdTRUE;
        } else {
            vTaskDelay(wait);
        }
        movement_key_action_t action = MOVEMENT_KEY_NONE;
        if (atomic_exchange(&s_input_lost, false)) {
            xQueueReset(s_input);
            idle = (movement_idle_t){.last_input_us = esp_timer_get_time()};
            notice(MOVEMENT_NOTICE_INPUT_LOST);
            dirty = true;
        } else if (received) {
            bool center = input.button == BSP_BTN_OK;
            if (input.event == MOVEMENT_KEY_PRESS && !(idle.pressed & (UINT32_C(1) << input.button))) {
                press_page[input.button] = s_view.page;
                pressed_at[input.button] = input.received_at;
            }
            bool allow_home_hold = center && s_view.page != MOVEMENT_HOME &&
                                   s_view.page != MOVEMENT_HEART_WAVEFORM && s_view.page != MOVEMENT_HEART_EXIT;
            action = movement_idle_key(&idle, input.button, input.event, input.received_at, allow_home_hold);
            // A screen such as phone sync may close automatically during a press.
            if ((center || s_view.page == MOVEMENT_HOME) &&
                press_page[input.button] != s_view.page && action != MOVEMENT_KEY_HOME_ACTION) {
                action = MOVEMENT_KEY_NONE;
            }
        } else if (movement_idle_poll_home(&idle, esp_timer_get_time())) {
            // Check the deadline after queued events, including any earlier release.
            action = MOVEMENT_KEY_HOME_ACTION;
        }
        if (action == MOVEMENT_KEY_HOME_ACTION) {
            return_home();
            dirty = true;
        } else if (action != MOVEMENT_KEY_NONE) {
            int64_t at = s_view.page == MOVEMENT_HOME && input.button != BSP_BTN_OK ?
                         pressed_at[input.button] : input.received_at;
            key_action_t key = {input.button, action == MOVEMENT_KEY_LONG_ACTION, at};
            handle_action(key);
            dirty = true;
        }
        int64_t now = esp_timer_get_time();
        bool transfer_was_active = transfer_keeps_screen_on();
        dirty |= update_transfer(now);
        if (transfer_was_active && !transfer_keeps_screen_on()) {
            now = esp_timer_get_time();
            idle.last_input_us = now;
        }
        dirty |= update_heart_session(now);
        bool waveform_page = s_view.page == MOVEMENT_HEART_WAVEFORM;
        if (waveform_page) {
            dirty |= movement_sound_read_heart_waveform(&s_view.heart_waveform, &s_view.heart_waveform_revision);
        }
        if (s_view.buttons_ready) {
            movement_idle_update(&idle, now);
        }
        if (idle.screen == MOVEMENT_SCREEN_OFF && (transfer_keeps_screen_on() || waveform_page)) {
            // Keep the waveform and connection details visible while their pages are open.
            idle.screen = MOVEMENT_SCREEN_DIM;
        }
        if (idle.screen == MOVEMENT_SCREEN_OFF) {
            if (previous != MOVEMENT_SCREEN_OFF) {
                bsp_display_backlight(0);
                esp_err_t error = bsp_lvgl_set_standby(true);
                if (error != ESP_OK) {
                    ESP_LOGW(TAG, "LCD standby unavailable: %s", esp_err_to_name(error));
                }
            }
            // In standby capture may continue without refreshing the display or polling the battery.
            continue;
        }
        if (previous == MOVEMENT_SCREEN_OFF) {
            waking = true;
            dirty = true;
            next_battery_sample = 0;
        }
        uint8_t brightness = movement_display_settings(&s_view)->brightness;
        if (waking) {
            if (bsp_lvgl_set_standby(false) != ESP_OK) {
                continue;
            }
            now = esp_timer_get_time();
        } else if (idle.screen != previous || previous_brightness != brightness) {
            bsp_display_backlight(idle.screen == MOVEMENT_SCREEN_DIM ? DIM_PERCENT : brightness);
        }
        if (poll_battery && now >= next_battery_sample) {
            int battery = bsp_battery_soc();
            dirty |= battery != s_view.battery;
            s_view.battery = battery;
            next_battery_sample = now + 30 * SECOND_US;
        }
        if (s_view.notice != MOVEMENT_NOTICE_NONE && now >= s_notice_until) {
            s_view.notice = MOVEMENT_NOTICE_NONE;
            dirty = true;
        }
        int64_t second = now / SECOND_US;
        bool clock_tick = s_view.page == MOVEMENT_HOME && s_view.clock_ready &&
                          second != rendered_second;
        if (viewing_today() && s_view.clock_ready) {
            uint32_t stamp;
            uint32_t period = s_view.recent_chart ? 60 : s_view.page == MOVEMENT_TODAY ? MOVEMENT_HOUR : MOVEMENT_DAY;
            clock_tick = clock_at(now, &stamp) ? stamp / period != s_view.now / period
                                              : s_view.selected_day >= 0;
        }
        if (dirty || clock_tick) {
            dirty = !refresh_view(now, dirty, waking);
            if (!dirty) {
                rendered_second = second;
            }
        }
        if (waking && !dirty && (!wait_for_refresh || !atomic_load(&s_wake_redraw_pending))) {
            bsp_display_backlight(brightness);
            waking = false;
        }
        if (!dirty && s_view.page == MOVEMENT_BACKUP && s_view.backup == MOVEMENT_BACKUP_SAVING) {
            save_import();
            idle.last_input_us = esp_timer_get_time();
            dirty = true;
        }
        if (!dirty && s_view.record_saving) {
            save_detail_change();
            atomic_store(&s_input_lost, false);
            xQueueReset(s_input);
            idle = (movement_idle_t){.last_input_us = esp_timer_get_time()};
            dirty = true;
        } else if (!dirty && s_view.page == MOVEMENT_HEART_REVIEW && s_view.heart_saving) {
            save_heart_movement();
            atomic_store(&s_input_lost, false);
            xQueueReset(s_input);
            idle = (movement_idle_t){.last_input_us = esp_timer_get_time()};
            dirty = true;
        } else if (!dirty && complete_pending_clear()) {
            // Ignore keys pressed during the Flash operation.
            atomic_store(&s_input_lost, false);
            xQueueReset(s_input);
            idle = (movement_idle_t){.last_input_us = esp_timer_get_time()};
            dirty = true;
        }
    }
}
