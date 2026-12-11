#include "movement_log.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t date(unsigned year, unsigned month, unsigned day, unsigned h, unsigned m, unsigned s)
{
    uint32_t stamp;
    assert(movement_date_encode((movement_date_t){year, month, day, h, m, s}, &stamp));
    return stamp;
}

static movement_record_t fetal(uint32_t stamp)
{
    return (movement_record_t){.stamp = stamp};
}

static void test_calendar(void)
{
    assert(date(2020, 1, 1, 0, 0, 0) == 0);
    assert(date(2024, 3, 1, 0, 0, 0) - date(2024, 2, 28, 23, 59, 59) == MOVEMENT_DAY + 1);
    assert(date(2025, 3, 1, 0, 0, 0) - date(2025, 2, 28, 23, 59, 59) == 1);
    uint32_t stamp = date(2099, 12, 31, 23, 59, 59);
    assert(movement_stamp_valid(stamp) && !movement_stamp_valid(stamp + 1));
    assert(!movement_date_encode((movement_date_t){2025, 2, 29, 0, 0, 0}, &stamp));
    assert(!movement_date_encode((movement_date_t){2025, 1, 1, 24, 0, 0}, &stamp));

    // Round trip every supported date, including the signed 32-bit Unix rollover.
    for (uint32_t day = 0; movement_stamp_valid(day); day += MOVEMENT_DAY) {
        assert(movement_date_encode(movement_date_decode(day), &stamp));
        assert(stamp == day);
    }
    movement_date_t edit = {2024, 2, 29, 0, 0, 0};
    movement_date_adjust(&edit, MOVEMENT_YEAR, 1);
    assert(edit.year == 2025 && edit.day == 28);
    movement_date_adjust(&edit, MOVEMENT_DATE, 1);
    assert(edit.day == 1);
    movement_date_adjust(&edit, MOVEMENT_MINUTES, -5);
    assert(edit.minute == 55);
}

static void test_aggregates(void)
{
    movement_log_t log = {0};
    const uint32_t now = date(2026, 12, 7, 0, 30, 0);
    const int today = now / MOVEMENT_DAY;
    const movement_record_t records[] = {
        {now - MOVEMENT_HOUR, 0}, // exactly outside the last hour
        {now - MOVEMENT_HOUR + 1, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG},
        {now - 60, 0},
        {now + 60, 0}, // the clock moved backwards after this was recorded
        {now - 6 * MOVEMENT_DAY, MOVEMENT_CONTRACTION},
        {now - 7 * MOVEMENT_DAY, 0},
        {now - 1, MOVEMENT_CONTRACTION},
        {now - 1, MOVEMENT_RECORD_STRONG},
    };
    for (unsigned i = 0; i < sizeof(records) / sizeof(*records); ++i) {
        assert(movement_log_append(&log, records[i]));
    }

    movement_home_stats_t home = movement_home_stats(&log, now);
    assert(home.today[MOVEMENT_FETAL] == 3 && home.today[MOVEMENT_CONTRACTION] == 1);
    assert(home.recent_hour[MOVEMENT_FETAL] == 2 && home.recent_hour[MOVEMENT_CONTRACTION] == 2);
    assert(home.latest[MOVEMENT_FETAL].stamp == now + 60 && home.latest[MOVEMENT_CONTRACTION].stamp == now - 1);

    movement_range_t day_range = movement_day_range(today);
    movement_range_t recent = movement_recent_range(now);
    movement_stats_t day = movement_range_stats(&log, day_range, MOVEMENT_HOUR);
    assert(day.bins[MOVEMENT_FETAL][0] == 3 && day.bins[MOVEMENT_CONTRACTION][0] == 1);
    assert(day.fetal_peak == 3 && !day.has_interval);
    movement_stats_t hour = movement_range_stats(&log, recent, MOVEMENT_HOUR / MOVEMENT_RECENT_BINS);
    assert(hour.bins[MOVEMENT_CONTRACTION][0] == 1 && hour.bins[MOVEMENT_CONTRACTION][5] == 1);
    assert(hour.fetal_peak == 2 && hour.has_interval && hour.contraction_interval == MOVEMENT_HOUR - 2);

    movement_range_t seven_days = {day_range.start - 6 * MOVEMENT_DAY, day_range.end};
    movement_stats_t week = movement_range_stats(&log, seven_days, MOVEMENT_DAY);
    assert(week.total[MOVEMENT_FETAL] == 4 && week.total[MOVEMENT_CONTRACTION] == 3);
    assert(week.bins[MOVEMENT_CONTRACTION][0] == 1 && week.bins[MOVEMENT_FETAL][6] == 3);

    int oldest, newest;
    assert(movement_date_bounds(&log, &oldest, &newest));
    assert(oldest == today - 7 && newest == today);
    movement_history_t history = movement_history(&log, day_range, MOVEMENT_FILTER_ALL, 0);
    assert(history.count == 4 && history.records[0].stamp == now + 60);
    assert(history.records[1].flags == MOVEMENT_RECORD_STRONG && history.records[2].flags == MOVEMENT_CONTRACTION);
    assert(history.records[3].stamp == now - 60);
    assert(history.ordinal[0] == 3 && history.ordinal[1] == 2 && history.ordinal[2] == 1 && history.ordinal[3] == 1);

    history = movement_history(&log, recent, MOVEMENT_FILTER_CONTRACTION, 0);
    assert(history.count == 2 && history.records[1].stamp == now - MOVEMENT_HOUR + 1);
    assert(history.records[1].flags == (MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG));
    assert(history.ordinal[0] == 1 && history.ordinal[1] == 1);
    assert(movement_log_undo(&log));
    assert(movement_range_stats(&log, day_range, MOVEMENT_HOUR).total[MOVEMENT_FETAL] == 2);
}

static void test_event_timing(void)
{
    movement_event_t fetal_event = {0}, contraction_event = {0};
    movement_record_t completed = {0};
    uint32_t start = date(2026, 12, 7, 23, 59, 59);
    movement_event_time_t press = {.stamp = start, .at_us = 1000000};
    assert(movement_event_press(&fetal_event, MOVEMENT_FETAL, false, press, 1, &completed) ==
           MOVEMENT_EVENT_BLOCKED && !fetal_event.active);
    assert(movement_event_press(&fetal_event, MOVEMENT_FETAL, false, press, 0, &completed) ==
           MOVEMENT_EVENT_STARTED && fetal_event.active);
    press = (movement_event_time_t){.stamp = start + 1, .at_us = 2000000};
    assert(movement_event_press(&contraction_event, MOVEMENT_CONTRACTION, false, press, 0, &completed) ==
           MOVEMENT_EVENT_STARTED && contraction_event.active);
    press = (movement_event_time_t){.stamp = start + 5, .at_us = 6000000};
    assert(movement_event_press(&fetal_event, MOVEMENT_FETAL, false, press, 0, &completed) ==
           MOVEMENT_EVENT_IN_PROGRESS && fetal_event.start.stamp == start);
    // An ongoing event can finish inside the guard window and after a civil clock change.
    press = (movement_event_time_t){.at_us = 10100000};
    assert(movement_event_press(&fetal_event, MOVEMENT_FETAL, true, press, 50, &completed) ==
           MOVEMENT_EVENT_SAVE && fetal_event.active);
    assert(completed.stamp == start && movement_record_duration(completed) == 9);
    assert(movement_record_kind(completed) == MOVEMENT_FETAL && !movement_record_is_heart(completed));
    fetal_event = (movement_event_t){0};
    press = (movement_event_time_t){.stamp = start + 20, .at_us = 21000000, .subsecond_us = 750000};
    assert(movement_event_press(&fetal_event, MOVEMENT_FETAL, true, press, 40, &completed) ==
           MOVEMENT_EVENT_SAVE && !fetal_event.active);
    assert(completed.stamp == start + 20 && movement_record_duration(completed) == 0);
    press = (movement_event_time_t){.at_us = 33500000};
    assert(movement_event_press(&contraction_event, MOVEMENT_CONTRACTION, true, press, 30, &completed) ==
           MOVEMENT_EVENT_SAVE);
    assert(completed.stamp == start + 1 && movement_record_duration(completed) == 31);
    assert(movement_record_kind(completed) == MOVEMENT_CONTRACTION);
}

static void test_duration_statistics(void)
{
    movement_log_t log = {0};
    uint32_t midnight = date(2026, 12, 8, 0, 0, 0);
    assert(movement_log_append(&log, movement_record_with_duration(midnight - 10, MOVEMENT_CONTRACTION, 40)));
    assert(movement_log_append(&log, movement_record_with_duration(midnight + 15, MOVEMENT_FETAL, 5)));
    assert(movement_log_append(&log, movement_record_with_duration(midnight + 20, MOVEMENT_FETAL, 0)));
    assert(movement_log_append(&log, movement_record_with_duration(midnight + 25, MOVEMENT_CONTRACTION, 30)));
    assert(movement_log_append(&log, (movement_record_t){midnight + 45, MOVEMENT_RECORD_STRONG}));
    assert(movement_log_append(&log, movement_record_as_detail(movement_record_with_heart(midnight + 60,
        (movement_heart_record_t){.automatic_bpm = 154, .suspected_movement = true}))));
    assert(movement_log_append(&log, movement_record_with_duration(midnight + 90, MOVEMENT_FETAL, UINT32_MAX)));

    int day = midnight / MOVEMENT_DAY;
    movement_range_t today = movement_day_range(day);
    movement_stats_t stats = movement_range_stats(&log, today, MOVEMENT_HOUR);
    movement_duration_stats_t duration = stats.duration[MOVEMENT_FETAL];
    assert(stats.total[MOVEMENT_FETAL] == 4 && stats.total[MOVEMENT_CONTRACTION] == 1);
    assert(duration.count == 2 && duration.shortest == 0 && duration.longest == 5 && duration.seconds == 5);
    assert(movement_duration_mean_tenths(duration) == 25);
    assert(movement_duration_mean_tenths(stats.duration[MOVEMENT_CONTRACTION]) == 300);

    movement_range_t last_hour = movement_recent_range(midnight + 100);
    stats = movement_range_stats(&log, last_hour, MOVEMENT_HOUR / MOVEMENT_RECENT_BINS);
    assert(stats.total[MOVEMENT_CONTRACTION] == 2 && stats.contraction_interval == 35);
    duration = stats.duration[MOVEMENT_CONTRACTION];
    assert(duration.count == 2 && duration.shortest == 30 && duration.longest == 40 && duration.seconds == 70);
    assert(movement_duration_mean_tenths(duration) == 350);
    movement_range_t week = {movement_day_range(day - 6).start, today.end};
    stats = movement_range_stats(&log, week, MOVEMENT_DAY);
    assert(stats.bins[MOVEMENT_CONTRACTION][5] == 1 && stats.bins[MOVEMENT_CONTRACTION][6] == 1);
    assert(movement_duration_mean_tenths(stats.duration[MOVEMENT_CONTRACTION]) == 350);

    movement_history_t filtered = movement_web_history(&log, last_hour, MOVEMENT_FILTER_CONTRACTION, 0);
    assert(filtered.total == 2 && filtered.duration[MOVEMENT_FETAL].count == 0);
    assert(filtered.records[1].stamp == midnight - 10 && movement_record_duration(filtered.records[1]) == 40);
    assert(filtered.duration[MOVEMENT_CONTRACTION].seconds == 70);
}

static void test_filtered_pagination_at_equal_times(void)
{
    movement_log_t log = {0};
    for (unsigned i = 0; i < 7; ++i) {
        assert(movement_log_append(&log, (movement_record_t){10, i % 2}));
    }
    assert(movement_log_append(&log, (movement_record_t){5, MOVEMENT_CONTRACTION}));
    assert(movement_log_append(&log, fetal(15)));
    movement_history_t history = movement_history(&log, movement_day_range(0), MOVEMENT_FILTER_ALL, 1);
    assert(history.page == 1 && history.total == 9 && history.count == 4);
    assert(history.records[0].stamp == 10 && history.records[1].stamp == 10 && history.records[2].stamp == 10);
    assert(history.records[0].flags == 0 && history.records[1].flags == 1 && history.records[2].flags == 0);
    assert(history.records[3].stamp == 5);
    assert(history.ordinal[0] == 2 && history.ordinal[1] == 2 && history.ordinal[2] == 1 && history.ordinal[3] == 1);
    history = movement_history(&log, movement_day_range(0), MOVEMENT_FILTER_CONTRACTION, 1);
    assert(history.page == 0 && history.total == 4 && history.count == 4);
    assert(history.ordinal[0] == 4 && history.ordinal[1] == 3 && history.ordinal[2] == 2 && history.ordinal[3] == 1);

    const movement_range_t narrow = {.start = 10, .end = 11};
    history = movement_history(&log, narrow, MOVEMENT_FILTER_CONTRACTION, 0);
    assert(history.count == 3 && history.ordinal[0] == 4 && history.ordinal[2] == 2);

    history = movement_web_history(&log, movement_day_range(0), MOVEMENT_FILTER_ALL, 1);
    assert(history.page == 1 && history.total == 9 && history.count == 1);
    assert(history.records[0].stamp == 5 && history.ordinal[0] == 1);
    history = movement_web_history(&log, movement_day_range(0), MOVEMENT_FILTER_CONTRACTION, 1);
    assert(history.page == 0 && history.total == 4 && history.count == 4);
    assert(history.ordinal[0] == 4 && history.ordinal[3] == 1);
}

static void test_historical_day_spans_and_jumps(void)
{
    movement_log_t log = {0};
    const uint32_t day = 4 * MOVEMENT_DAY;
    assert(movement_log_append(&log, fetal(day + 8 * MOVEMENT_HOUR + 12)));
    assert(movement_log_append(&log, fetal(day + 3 * MOVEMENT_HOUR + 7)));
    assert(movement_log_append(&log, (movement_record_t){day + 5 * MOVEMENT_HOUR, MOVEMENT_CONTRACTION}));
    assert(movement_log_append(&log, fetal(2 * MOVEMENT_DAY)));
    assert(movement_log_append(&log, fetal(7 * MOVEMENT_DAY)));

    movement_stats_t stats = movement_range_stats(&log, movement_day_range(4), MOVEMENT_HOUR);
    assert(stats.fetal_peak == 1 && stats.fetal_peak_bin == 3);
    assert(stats.first[MOVEMENT_FETAL] == day + 3 * MOVEMENT_HOUR + 7);
    assert(stats.last[MOVEMENT_FETAL] == day + 8 * MOVEMENT_HOUR + 12);
    assert(stats.first[MOVEMENT_CONTRACTION] == stats.last[MOVEMENT_CONTRACTION]);
    int next;
    assert(movement_adjacent_day(&log, 4, false, &next) && next == 2);
    assert(movement_adjacent_day(&log, 4, true, &next) && next == 7);
    assert(!movement_adjacent_day(&log, 7, true, &next));
}

static void test_record_guard_window(void)
{
    const int64_t guard_us = (int64_t)MOVEMENT_RECORD_GUARD_SECONDS * 1000000;
    assert(movement_record_wait_elapsed(-1) == MOVEMENT_RECORD_GUARD_SECONDS);
    assert(movement_record_wait_elapsed(0) == MOVEMENT_RECORD_GUARD_SECONDS);
    assert(movement_record_wait_elapsed(999999) == MOVEMENT_RECORD_GUARD_SECONDS);
    assert(movement_record_wait_elapsed(1000000) == MOVEMENT_RECORD_GUARD_SECONDS - 1);
    assert(movement_record_wait_elapsed(guard_us - 1) == 1);
    assert(movement_record_wait_elapsed(guard_us) == 0);

    movement_log_t log = {0};
    const uint32_t midnight = date(2026, 12, 8, 0, 0, 0);
    assert(movement_log_record_wait(&log, midnight, MOVEMENT_FETAL) == 0);
    assert(movement_log_append(&log, fetal(midnight + 30)));
    assert(movement_log_append(&log, fetal(midnight - MOVEMENT_RECORD_GUARD_SECONDS)));
    assert(movement_log_record_wait(&log, midnight, MOVEMENT_FETAL) == 0);

    assert(movement_log_append(&log, fetal(midnight - MOVEMENT_RECORD_GUARD_SECONDS + 1)));
    assert(movement_log_append(&log, fetal(midnight - MOVEMENT_DAY)));
    assert(movement_log_record_wait(&log, midnight, MOVEMENT_FETAL) == 1);
    assert(movement_log_record_wait(&log, midnight + 1, MOVEMENT_FETAL) == 0);
    assert(movement_log_undo(&log) && movement_log_undo(&log));
    assert(movement_log_record_wait(&log, midnight, MOVEMENT_FETAL) == 0);

    assert(movement_log_append(&log, fetal(midnight)));
    assert(movement_log_record_wait(&log, midnight, MOVEMENT_FETAL) == MOVEMENT_RECORD_GUARD_SECONDS);
    assert(movement_log_record_wait(&log, midnight + 5, MOVEMENT_FETAL) == MOVEMENT_RECORD_GUARD_SECONDS - 5);
    assert(movement_log_record_wait(&log, midnight + 5, MOVEMENT_CONTRACTION) == 0);
    assert(movement_log_record_wait(&log, midnight + MOVEMENT_RECORD_GUARD_SECONDS, MOVEMENT_FETAL) == 30);
    assert(movement_log_record_wait(&log, midnight + MOVEMENT_RECORD_GUARD_SECONDS + 30, MOVEMENT_FETAL) == 0);
}

static void test_capacity_and_restart(void)
{
    static movement_log_t log;
    static movement_log_t restored;
    movement_restore_t restore = {0};
    for (uint32_t stamp = 0; stamp < MOVEMENT_CAPACITY + 13; ++stamp) {
        assert(movement_log_append(&log, fetal(stamp)));
    }
    assert(log.count == MOVEMENT_CAPACITY);
    assert(movement_log_record(&log, MOVEMENT_CAPACITY - 1).stamp == 13);

    // NVS enumeration has no ordering guarantee. Restore the wrapped ring in reverse.
    for (unsigned index = 0; index < log.count; ++index) {
        uint32_t seq = log.last_sequence - index;
        assert(movement_restore_add(&restored, &restore, seq, movement_log_record(&log, index)));
    }
    assert(movement_restore_finish(&restored, &restore));
    assert(restored.count == log.count && restored.last_sequence == log.last_sequence);
    assert(memcmp(restored.slots, log.slots, sizeof(log.slots)) == 0);

    movement_history_t page = movement_history(&restored, movement_day_range(0), MOVEMENT_FILTER_ALL,
                                               MOVEMENT_CAPACITY / MOVEMENT_HISTORY_ROWS);
    const unsigned last_count = MOVEMENT_CAPACITY % MOVEMENT_HISTORY_ROWS;
    assert(page.count == last_count && page.records[last_count - 1].stamp == 13);
    assert(movement_log_undo(&restored));
    assert(restored.count == MOVEMENT_CAPACITY - 1);
    assert(movement_log_append(&restored, fetal(42)));
    assert(movement_log_record(&restored, 0).stamp == 42);
    for (unsigned remaining = MOVEMENT_CAPACITY; remaining; --remaining) {
        assert(movement_log_undo(&restored));
    }
    assert(!movement_log_undo(&restored));
    assert(movement_log_append(&restored, fetal(0)));
    assert(movement_log_record(&restored, 0).stamp == 0);
    assert(restored.last_sequence == 1);
}

static void test_bad_restore(void)
{
    movement_log_t log = {0};
    movement_restore_t restore = {0};
    assert(!movement_restore_add(&log, &restore, 0, fetal(0)));
    assert(!movement_restore_add(&log, &restore, 1, fetal(UINT32_MAX)));
    assert(movement_restore_add(&log, &restore, 1, fetal(0)));
    assert(!movement_restore_add(&log, &restore, MOVEMENT_CAPACITY + 1, fetal(1)));
    assert(movement_restore_add(&log, &restore, 3, fetal(1)));
    assert(!movement_restore_finish(&log, &restore));
}

static void test_heart_entries_in_details_and_statistics(void)
{
    movement_log_t log = {0};
    assert(movement_log_append(&log, fetal(10)));
    assert(movement_log_append(&log, (movement_record_t){20, MOVEMENT_CONTRACTION}));
    movement_heart_record_t heart = {
        .automatic_bpm = 140, .suspected_movement = true, .heart_quality = MOVEMENT_HEART_QUALITY_INFERRED,
    };
    assert(movement_log_append(&log, movement_record_with_heart(30, heart)));
    heart.movement_saved = true;
    assert(movement_log_append(&log, movement_record_with_heart(40, heart)));
    assert(movement_log_append(&log, movement_record_from_data(MOVEMENT_DAY + 60, MOVEMENT_RECORD_NO_SIGNAL_DATA)));

    movement_home_stats_t home = movement_home_stats(&log, 60);
    assert(home.today[MOVEMENT_FETAL] == 1 && home.today[MOVEMENT_CONTRACTION] == 1);
    assert(home.latest[MOVEMENT_FETAL].stamp == 40 && movement_record_heart(home.latest[MOVEMENT_FETAL]).movement_saved);
    home = movement_home_stats(&log, MOVEMENT_DAY + 60);
    assert(home.yesterday[MOVEMENT_FETAL] == 1 && home.yesterday[MOVEMENT_CONTRACTION] == 1);
    assert(movement_log_record_wait(&log, 60, MOVEMENT_FETAL) == 10);
    movement_range_t day = movement_day_range(0);
    movement_stats_t stats = movement_range_stats(&log, day, MOVEMENT_HOUR);
    assert(stats.total[MOVEMENT_FETAL] == 1 && stats.total[MOVEMENT_CONTRACTION] == 1);
    assert(stats.first[MOVEMENT_FETAL] == 10 && stats.last[MOVEMENT_FETAL] == 10);
    movement_history_t detail = movement_history(&log, day, MOVEMENT_FILTER_FETAL, 0);
    assert(detail.count == 2 && detail.records[0].stamp == 40 && detail.ordinal[0] == 2);
    assert(movement_record_heart(detail.records[0]).automatic_bpm == 140);
    int oldest, newest;
    assert(movement_date_bounds(&log, &oldest, &newest) && oldest == 0 && newest == 0);
    uint32_t sequence;
    assert(movement_log_latest_entry(&log, NULL, &sequence) && sequence == 4);
    unsigned total;
    assert(movement_heart_history(&log, false, 0, NULL, 0, &total) == 0 && total == 3);
    assert(movement_heart_history(&log, true, 0, NULL, 0, &total) == 0 && total == 1);
}

static void test_hourly_forecast_uses_matching_days(void)
{
    movement_log_t log = {0};
    const uint32_t midnight = 20 * MOVEMENT_DAY;
    const uint32_t hour_one = midnight + MOVEMENT_HOUR;
    const uint32_t hour_four = midnight + 4 * MOVEMENT_HOUR;
    assert(movement_today_hour_reference(&log, midnight).mean_tenths[4] == 0);
    for (unsigned i = 0; i < 2; ++i) {
        assert(movement_log_append(&log, fetal(hour_four - MOVEMENT_DAY + i)));
    }
    assert(movement_today_hour_reference(&log, midnight).mean_tenths[4] == 20);
    assert(movement_log_append(&log, fetal(hour_four - 2 * MOVEMENT_DAY)));
    assert(movement_log_append(&log, fetal(hour_one - MOVEMENT_DAY)));
    assert(movement_log_append(&log, (movement_record_t){hour_four - 3 * MOVEMENT_DAY, MOVEMENT_CONTRACTION}));
    assert(movement_log_append(&log, movement_record_with_heart(hour_four - 3 * MOVEMENT_DAY,
        (movement_heart_record_t){.automatic_bpm = 154, .suspected_movement = true, .movement_saved = true})));
    movement_hour_reference_t early = movement_today_hour_reference(&log, midnight);
    assert(early.mean_tenths[1] == 10 && early.mean_tenths[4] == 15 && !early.mean_tenths[3]);
    movement_hour_reference_t late = movement_today_hour_reference(&log, midnight + 3 * MOVEMENT_HOUR);
    assert(!late.mean_tenths[1] && late.mean_tenths[4] == 15);

    for (unsigned i = 0; i < 4; ++i) {
        assert(movement_log_append(&log, fetal(hour_four + i)));
    }
    assert(movement_today_hour_reference(&log, midnight + MOVEMENT_DAY - 1).mean_tenths[4] == 0);
    movement_hour_reference_t next_day = movement_today_hour_reference(&log, midnight + MOVEMENT_DAY);
    assert(next_day.mean_tenths[1] == 10 && next_day.mean_tenths[4] == 23);
}

int main(void)
{
    test_calendar();
    test_aggregates();
    test_event_timing();
    test_duration_statistics();
    test_filtered_pagination_at_equal_times();
    test_historical_day_spans_and_jumps();
    test_record_guard_window();
    test_capacity_and_restart();
    test_bad_restore();
    test_heart_entries_in_details_and_statistics();
    test_hourly_forecast_uses_matching_days();
    puts("Movement log tests: PASS");
    return 0;
}
