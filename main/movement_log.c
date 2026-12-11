#include "movement_log.h"

#include "movement_heart.h"

// 2020–2099 spans 80 years with 20 leap days.
enum { CALENDAR_DAYS = 80 * 365 + 20 };

static bool leap_year(int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static int days_in_month(int year, int month)
{
    static const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return lengths[month - 1] + (month == 2 && leap_year(year));
}

bool movement_date_encode(movement_date_t date, uint32_t *stamp)
{
    if (date.year < MOVEMENT_FIRST_YEAR || date.year > MOVEMENT_LAST_YEAR ||
        date.month < 1 || date.month > 12 || date.day < 1 ||
        date.day > days_in_month(date.year, date.month) ||
        date.hour < 0 || date.hour > 23 || date.minute < 0 || date.minute > 59 ||
        date.second < 0 || date.second > 59) {
        return false;
    }
    uint32_t days = date.day - 1;
    for (int year = MOVEMENT_FIRST_YEAR; year < date.year; ++year) {
        days += 365 + leap_year(year);
    }
    for (int month = 1; month < date.month; ++month) {
        days += days_in_month(date.year, month);
    }
    *stamp = days * MOVEMENT_DAY + date.hour * MOVEMENT_HOUR + date.minute * 60 + date.second;
    return true;
}

bool movement_stamp_valid(uint32_t stamp)
{
    return stamp < (uint32_t)CALENDAR_DAYS * MOVEMENT_DAY;
}

movement_date_t movement_date_decode(uint32_t stamp)
{
    int days = stamp / MOVEMENT_DAY;
    movement_date_t date = {
        .year = MOVEMENT_FIRST_YEAR,
        .month = 1,
        .hour = (int)(stamp % MOVEMENT_DAY / MOVEMENT_HOUR),
        .minute = (int)(stamp % MOVEMENT_HOUR / 60),
        .second = (int)(stamp % 60),
    };
    while (days >= 365 + leap_year(date.year)) {
        days -= 365 + leap_year(date.year);
        ++date.year;
    }
    while (days >= days_in_month(date.year, date.month)) {
        days -= days_in_month(date.year, date.month);
        ++date.month;
    }
    date.day = days + 1;
    return date;
}

static int wrap(int value, int step, int min, int max)
{
    int width = max - min + 1;
    return min + ((value - min + step) % width + width) % width;
}

void movement_date_adjust(movement_date_t *date, movement_date_field_t field, int step)
{
    switch (field) {
    case MOVEMENT_YEAR:
        date->year = wrap(date->year, step, MOVEMENT_FIRST_YEAR, MOVEMENT_LAST_YEAR);
        break;
    case MOVEMENT_MONTH:
        date->month = wrap(date->month, step, 1, 12);
        break;
    case MOVEMENT_DATE:
        date->day = wrap(date->day, step, 1, days_in_month(date->year, date->month));
        break;
    case MOVEMENT_HOURS:
        date->hour = wrap(date->hour, step, 0, 23);
        break;
    case MOVEMENT_MINUTES:
        date->minute = wrap(date->minute, step, 0, 59);
        break;
    case MOVEMENT_SECONDS:
        date->second = wrap(date->second, step, 0, 59);
        break;
    case MOVEMENT_CONFIRM_TIME:
        break;
    }
    int limit = days_in_month(date->year, date->month);
    if (date->day > limit) {
        date->day = limit;
    }
}

_Static_assert(sizeof(movement_record_t) == 6, "Keep the record layout compact");

enum {
    // The source journal uses bits 9 and 10 for one quality value.
    MOVEMENT_RECORD_HEART_MEASURED = 1 << 9,
    MOVEMENT_RECORD_HEART_INFERRED = 1 << 10,
    MOVEMENT_RECORD_HEART_ESTIMATED = MOVEMENT_RECORD_HEART_MEASURED | MOVEMENT_RECORD_HEART_INFERRED,
};

enum {
    CANDIDATE_BPM_COUNT = MOVEMENT_HEART_MAX_BPM - MOVEMENT_HEART_MIN_BPM + 1,
    SAVED_LOW_START = CANDIDATE_BPM_COUNT + 1,
    SAVED_LOW_COUNT = MOVEMENT_HEART_MIN_BPM - SAVED_LOW_START,
    SAVED_HIGH_START = MOVEMENT_HEART_MAX_BPM + 1,
    SAVED_HIGH_END = SAVED_HIGH_START + CANDIDATE_BPM_COUNT - SAVED_LOW_COUNT - 1,
};
_Static_assert(SAVED_LOW_COUNT > 0 && (unsigned)SAVED_HIGH_END < MOVEMENT_RECORD_NO_SIGNAL_DATA,
               "The missing-minute marker must not overlap BPM encodings");

static uint16_t encode_heart(movement_heart_record_t record)
{
    uint16_t flags = record.detail_only ? MOVEMENT_RECORD_DETAIL_ONLY : 0;
    if (record.heart_quality == MOVEMENT_HEART_QUALITY_MISSING) {
        return MOVEMENT_RECORD_NO_SIGNAL_DATA;
    }
    if (record.heart_quality == MOVEMENT_HEART_QUALITY_MEASURED) {
        flags |= MOVEMENT_RECORD_HEART_MEASURED;
    } else if (record.heart_quality == MOVEMENT_HEART_QUALITY_INFERRED) {
        flags |= MOVEMENT_RECORD_HEART_INFERRED;
    } else if (record.heart_quality == MOVEMENT_HEART_QUALITY_ESTIMATED) {
        flags |= MOVEMENT_RECORD_HEART_ESTIMATED;
    }
    if (!record.suspected_movement) {
        return flags | record.automatic_bpm;
    }
    unsigned offset = record.automatic_bpm - MOVEMENT_HEART_MIN_BPM;
    if (!record.movement_saved) {
        return flags | (1 + offset);
    }
    // Use the space on either side of raw BPM values for confirmed candidates.
    unsigned saved = offset < SAVED_LOW_COUNT ? SAVED_LOW_START + offset : SAVED_HIGH_START + offset - SAVED_LOW_COUNT;
    return flags | saved;
}

movement_heart_record_t movement_record_heart(movement_record_t entry)
{
    uint16_t data = movement_record_automatic_data(entry);
    uint8_t automatic_data = (uint8_t)data;
    movement_heart_record_t record = {.automatic_bpm = automatic_data,
                                .detail_only = (data & MOVEMENT_RECORD_DETAIL_ONLY) != 0};
    const unsigned quality_mask = MOVEMENT_RECORD_HEART_MEASURED | MOVEMENT_RECORD_HEART_INFERRED;
    unsigned quality = data & quality_mask;
    if (automatic_data == MOVEMENT_RECORD_NO_SIGNAL_DATA && !quality) {
        record.automatic_bpm = 0;
        record.heart_quality = MOVEMENT_HEART_QUALITY_MISSING;
        return record;
    }
    if (quality == MOVEMENT_RECORD_HEART_MEASURED) {
        record.heart_quality = MOVEMENT_HEART_QUALITY_MEASURED;
    } else if (quality == MOVEMENT_RECORD_HEART_INFERRED) {
        record.heart_quality = MOVEMENT_HEART_QUALITY_INFERRED;
    } else if (quality == MOVEMENT_RECORD_HEART_ESTIMATED) {
        record.heart_quality = MOVEMENT_HEART_QUALITY_ESTIMATED;
    }
    if (!automatic_data || (automatic_data >= MOVEMENT_HEART_MIN_BPM && automatic_data <= MOVEMENT_HEART_MAX_BPM) ||
        automatic_data > SAVED_HIGH_END) {
        return record;
    }
    record.suspected_movement = true;
    record.movement_saved = automatic_data > CANDIDATE_BPM_COUNT;
    if (automatic_data < SAVED_LOW_START) {
        record.automatic_bpm = MOVEMENT_HEART_MIN_BPM + automatic_data - 1;
    } else if (automatic_data < MOVEMENT_HEART_MIN_BPM) {
        record.automatic_bpm = MOVEMENT_HEART_MIN_BPM + automatic_data - SAVED_LOW_START;
    } else {
        record.automatic_bpm = MOVEMENT_HEART_MIN_BPM + SAVED_LOW_COUNT + automatic_data - SAVED_HIGH_START;
    }
    return record;
}

movement_record_t movement_record_with_heart(uint32_t stamp, movement_heart_record_t heart)
{
    return movement_record_from_data(stamp, encode_heart(heart));
}

movement_record_t movement_record_as_detail(movement_record_t record)
{
    movement_heart_record_t heart = movement_record_heart(record);
    heart.movement_saved = true;
    heart.detail_only = true;
    heart.heart_quality = MOVEMENT_HEART_QUALITY_UNSPECIFIED;
    return movement_record_with_heart(record.stamp, heart);
}

bool movement_record_visible_in_details(movement_record_t record)
{
    return !movement_record_is_heart(record) || movement_record_heart(record).movement_saved;
}

bool movement_record_valid(movement_record_t record)
{
    if (!movement_stamp_valid(record.stamp)) {
        return false;
    }
    uint16_t data = movement_record_automatic_data(record);
    if (!data) {
        return true;
    }
    if (data > MOVEMENT_RECORD_HEART_DATA_MASK || (record.flags & MOVEMENT_RECORD_FLAGS)) {
        return false;
    }

    movement_heart_record_t heart = movement_record_heart(record);
    if (heart.heart_quality == MOVEMENT_HEART_QUALITY_MISSING) {
        return data == MOVEMENT_RECORD_NO_SIGNAL_DATA;
    }
    return heart.automatic_bpm >= MOVEMENT_HEART_MIN_BPM && heart.automatic_bpm <= MOVEMENT_HEART_MAX_BPM &&
           (!heart.detail_only || !heart.suspected_movement || heart.movement_saved);
}

uint16_t movement_record_duration(movement_record_t record)
{
    return movement_record_is_timed(record) ? (record.flags >> 1) & MOVEMENT_DURATION_LIMIT :
           MOVEMENT_DURATION_UNKNOWN;
}

movement_record_t movement_record_with_duration(uint32_t stamp, movement_kind_t kind, uint32_t seconds)
{
    unsigned duration = seconds < MOVEMENT_DURATION_LIMIT ? seconds : MOVEMENT_DURATION_LIMIT;
    return (movement_record_t){.stamp = stamp, .flags = MOVEMENT_RECORD_TIMED | duration << 1 | kind};
}

uint32_t movement_event_elapsed(const movement_event_t *event, int64_t at_us)
{
    if (!event->active || at_us <= event->start.at_us) {
        return 0;
    }
    const uint64_t second_us = 1000000;
    uint64_t elapsed = (uint64_t)at_us - (uint64_t)event->start.at_us;
    // Count seconds from the original civil clock boundary, including its fractional start.
    uint64_t seconds = elapsed / second_us + (elapsed % second_us + event->start.subsecond_us) / second_us;
    return seconds <= UINT32_MAX ? (uint32_t)seconds : UINT32_MAX;
}

movement_event_action_t movement_event_press(movement_event_t *event, movement_kind_t kind, bool held,
                                             movement_event_time_t time, unsigned wait,
                                             movement_record_t *record)
{
    if (event->active) {
        if (!held) {
            return MOVEMENT_EVENT_IN_PROGRESS;
        }
        *record = movement_record_with_duration(event->start.stamp, kind, movement_event_elapsed(event, time.at_us));
        return MOVEMENT_EVENT_SAVE;
    }
    if (held) {
        *record = movement_record_with_duration(time.stamp, kind, 0);
        return MOVEMENT_EVENT_SAVE;
    }
    if (wait) {
        return MOVEMENT_EVENT_BLOCKED;
    }
    *event = (movement_event_t){.start = time, .active = true};
    return MOVEMENT_EVENT_STARTED;
}

unsigned movement_slot(uint32_t sequence)
{
    return (sequence - 1) % MOVEMENT_CAPACITY;
}

static void write_slot(movement_log_t *log, uint32_t sequence, movement_record_t record)
{
    ++record.stamp;
    log->slots[movement_slot(sequence)] = record;
}

bool movement_restore_add(movement_log_t *log, movement_restore_t *restore,
                          uint32_t sequence, movement_record_t record)
{
    if (!sequence || !movement_record_valid(record) || log->slots[movement_slot(sequence)].stamp) {
        return false;
    }
    write_slot(log, sequence, record);
    if (!restore->count || sequence < restore->first_sequence) {
        restore->first_sequence = sequence;
    }
    if (sequence > restore->last_sequence) {
        restore->last_sequence = sequence;
    }
    ++restore->count;
    return true;
}

bool movement_restore_finish(movement_log_t *log, const movement_restore_t *restore)
{
    // A completed append or undo leaves exactly one contiguous sequence of slots.
    if (restore->count && restore->last_sequence - restore->first_sequence + 1 != restore->count) {
        return false;
    }
    log->last_sequence = restore->last_sequence;
    log->count = restore->count;
    return true;
}

bool movement_log_append(movement_log_t *log, movement_record_t record)
{
    if (log->last_sequence == UINT32_MAX || !movement_record_valid(record)) {
        return false;
    }
    write_slot(log, ++log->last_sequence, record);
    if (log->count < MOVEMENT_CAPACITY) {
        ++log->count;
    }
    return true;
}

bool movement_log_undo(movement_log_t *log)
{
    if (!log->count) {
        return false;
    }
    log->slots[movement_slot(log->last_sequence)] = (movement_record_t){0};
    --log->count;
    log->last_sequence = log->count ? log->last_sequence - 1 : 0;
    return true;
}

movement_record_t movement_log_record(const movement_log_t *log, unsigned offset)
{
    movement_record_t record = log->slots[movement_slot(log->last_sequence - offset)];
    --record.stamp;
    return record;
}

bool movement_log_contains(const movement_log_t *log, uint32_t sequence)
{
    return sequence && sequence <= log->last_sequence && log->last_sequence - sequence < log->count;
}

bool movement_log_latest_entry(const movement_log_t *log, movement_record_t *record, uint32_t *sequence)
{
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t entry = movement_log_record(log, i);
        if (movement_record_visible_in_details(entry)) {
            if (record) {
                *record = entry;
            }
            if (sequence) {
                *sequence = log->last_sequence - i;
            }
            return true;
        }
    }
    return false;
}

unsigned movement_record_wait_elapsed(int64_t elapsed_us)
{
    if (elapsed_us <= 0) {
        return MOVEMENT_RECORD_GUARD_SECONDS;
    }
    int64_t seconds = elapsed_us / INT64_C(1000000);
    return seconds < MOVEMENT_RECORD_GUARD_SECONDS ? MOVEMENT_RECORD_GUARD_SECONDS - (unsigned)seconds : 0;
}

unsigned movement_log_record_wait(const movement_log_t *log, uint32_t now, movement_kind_t kind)
{
    unsigned wait = 0;
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (!movement_record_is_heart(record) && movement_record_kind(record) == kind && record.stamp <= now &&
            now - record.stamp < MOVEMENT_RECORD_GUARD_SECONDS) {
            unsigned remaining = MOVEMENT_RECORD_GUARD_SECONDS - (now - record.stamp);
            if (remaining > wait) {
                wait = remaining;
            }
        }
    }
    return wait;
}

movement_range_t movement_day_range(int day)
{
    if (day < 0 || day >= CALENDAR_DAYS) {
        return (movement_range_t){0};
    }
    return (movement_range_t){(uint32_t)day * MOVEMENT_DAY, (uint32_t)(day + 1) * MOVEMENT_DAY};
}

movement_range_t movement_recent_range(uint32_t now)
{
    uint32_t end = now + 1;
    return (movement_range_t){end > MOVEMENT_HOUR ? end - MOVEMENT_HOUR : 0, end};
}

movement_home_stats_t movement_home_stats(const movement_log_t *log, uint32_t now)
{
    movement_home_stats_t result = {0};
    uint32_t today = now / MOVEMENT_DAY;
    movement_range_t recent = movement_recent_range(now);
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (!movement_record_visible_in_details(record)) {
            continue;
        }
        movement_kind_t kind = movement_record_kind(record);
        if (!movement_record_is_heart(record)) {
            uint32_t day = record.stamp / MOVEMENT_DAY;
            result.today[kind] += day == today;
            result.yesterday[kind] += day + 1 == today;
            result.recent_hour[kind] += record.stamp >= recent.start && record.stamp < recent.end;
        }
        if (!result.has_latest[kind] || record.stamp > result.latest[kind].stamp) {
            result.has_latest[kind] = true;
            result.latest[kind] = record;
        }
    }
    return result;
}

static void add_duration(movement_duration_stats_t *stats, movement_record_t record)
{
    uint16_t seconds = movement_record_duration(record);
    if (seconds >= MOVEMENT_DURATION_LIMIT) {
        return;
    }
    if (!stats->count || seconds < stats->shortest) {
        stats->shortest = seconds;
    }
    if (seconds > stats->longest) {
        stats->longest = seconds;
    }
    stats->seconds += seconds;
    ++stats->count;
}

uint32_t movement_duration_mean_tenths(movement_duration_stats_t stats)
{
    _Static_assert((MOVEMENT_DURATION_LIMIT * UINT64_C(10) + 1) * MOVEMENT_CAPACITY <= UINT32_MAX,
                   "Duration statistics must fit their accumulator");
    return stats.count ? (stats.seconds * 10 + stats.count / 2) / stats.count : 0;
}

movement_stats_t movement_range_stats(const movement_log_t *log, movement_range_t range, unsigned bin_seconds)
{
    movement_stats_t stats = {0};
    if (range.end <= range.start || !bin_seconds ||
        (range.end - range.start - 1) / bin_seconds >= MOVEMENT_HOURS_PER_DAY) {
        return stats;
    }

    uint32_t last = 0, previous = 0;
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (movement_record_is_heart(record) || record.stamp < range.start || record.stamp >= range.end) {
            continue;
        }
        movement_kind_t kind = movement_record_kind(record);
        add_duration(&stats.duration[kind], record);
        unsigned bin = (record.stamp - range.start) / bin_seconds;
        unsigned count = ++stats.bins[kind][bin];
        if (!stats.total[kind] || record.stamp < stats.first[kind]) {
            stats.first[kind] = record.stamp;
        }
        if (record.stamp > stats.last[kind]) {
            stats.last[kind] = record.stamp;
        }
        ++stats.total[kind];
        if (kind == MOVEMENT_FETAL) {
            if (count > stats.fetal_peak || (count == stats.fetal_peak && bin < stats.fetal_peak_bin)) {
                stats.fetal_peak = count;
                stats.fetal_peak_bin = bin;
            }
        } else if (record.stamp >= last) {
            previous = last;
            last = record.stamp;
        } else if (record.stamp > previous) {
            previous = record.stamp;
        }
    }
    stats.has_interval = stats.total[MOVEMENT_CONTRACTION] >= 2;
    stats.contraction_interval = stats.has_interval ? last - previous : 0;
    return stats;
}

movement_hour_reference_t movement_today_hour_reference(const movement_log_t *log, uint32_t now)
{
    _Static_assert(MOVEMENT_REFERENCE_LOOKBACK_DAYS <= 16, "Reference dates must fit the per-hour mask");
    _Static_assert(MOVEMENT_CAPACITY * 10 <= UINT16_MAX, "Reference means must fit the result");
    movement_hour_reference_t result = {0};
    unsigned current_hour = now % MOVEMENT_DAY / MOVEMENT_HOUR;

    int today = (int)(now / MOVEMENT_DAY);
    uint16_t matched[MOVEMENT_HOURS_PER_DAY] = {0};
    uint16_t counts[MOVEMENT_HOURS_PER_DAY] = {0};
    uint8_t days[MOVEMENT_HOURS_PER_DAY] = {0};
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (movement_record_is_heart(record) || movement_record_kind(record) != MOVEMENT_FETAL) {
            continue;
        }
        uint32_t stamp = record.stamp;
        int age = today - (int)(stamp / MOVEMENT_DAY);
        unsigned hour = stamp % MOVEMENT_DAY / MOVEMENT_HOUR;
        if (age <= 0 || age > MOVEMENT_REFERENCE_LOOKBACK_DAYS || hour < current_hour) {
            continue;
        }
        uint16_t day_mask = UINT16_C(1) << (age - 1);
        ++counts[hour];
        days[hour] += (matched[hour] & day_mask) == 0;
        matched[hour] |= day_mask;
    }
    for (unsigned hour = current_hour; hour < MOVEMENT_HOURS_PER_DAY; ++hour) {
        if (days[hour]) {
            result.mean_tenths[hour] = (counts[hour] * 10u + days[hour] / 2u) / days[hour];
        }
    }
    return result;
}

bool movement_date_bounds(const movement_log_t *log, int *oldest, int *newest)
{
    movement_record_t latest;
    uint32_t sequence;
    if (!movement_log_latest_entry(log, &latest, &sequence)) {
        return false;
    }
    *oldest = *newest = latest.stamp / MOVEMENT_DAY;
    for (unsigned i = log->last_sequence - sequence + 1; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (!movement_record_visible_in_details(record)) {
            continue;
        }
        int day = record.stamp / MOVEMENT_DAY;
        if (day < *oldest) {
            *oldest = day;
        }
        if (day > *newest) {
            *newest = day;
        }
    }
    return true;
}

bool movement_adjacent_day(const movement_log_t *log, int day, bool forward, int *next)
{
    int candidate = -1;
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        int recorded = (int)(record.stamp / MOVEMENT_DAY);
        if (movement_record_visible_in_details(record) &&
            (forward ? recorded > day && (candidate < 0 || recorded < candidate) :
                       recorded < day && recorded > candidate)) {
            candidate = recorded;
        }
    }
    if (candidate < 0) {
        return false;
    }
    *next = candidate;
    return true;
}

static bool history_matches(movement_record_t record, uint32_t start, uint32_t end, movement_filter_t filter)
{
    return record.stamp >= start && record.stamp < end && movement_record_visible_in_details(record) &&
           (filter == MOVEMENT_FILTER_ALL || (unsigned)filter == (unsigned)movement_record_kind(record) + 1);
}

static unsigned history_count(const movement_log_t *log, uint32_t start, uint32_t end, movement_filter_t filter)
{
    unsigned count = 0;
    for (unsigned i = 0; i < log->count; ++i) {
        count += history_matches(movement_log_record(log, i), start, end, filter);
    }
    return count;
}

static void insert_history_record(movement_history_t *result, unsigned *journal_offsets, unsigned page_size,
                                  movement_record_t record, unsigned journal_offset)
{
    unsigned index = result->count;
    if (index < page_size) {
        ++result->count;
    } else {
        --index;
        if (record.stamp <= result->records[index].stamp) {
            return;
        }
    }
    while (index && record.stamp > result->records[index - 1].stamp) {
        result->records[index] = result->records[index - 1];
        journal_offsets[index] = journal_offsets[index - 1];
        --index;
    }
    result->records[index] = record;
    journal_offsets[index] = journal_offset;
}

static unsigned daily_ordinal(const movement_log_t *log, movement_record_t record, unsigned journal_offset)
{
    unsigned number = 1;
    uint32_t day_start = record.stamp / MOVEMENT_DAY * MOVEMENT_DAY;
    movement_kind_t kind = movement_record_kind(record);
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t other = movement_log_record(log, i);
        if (other.stamp >= day_start && movement_record_kind(other) == kind &&
            movement_record_visible_in_details(other)) {
            // A larger offset ranks earlier when two records share a timestamp.
            number += other.stamp < record.stamp || (other.stamp == record.stamp && i > journal_offset);
        }
    }
    return number;
}

static movement_history_t history_page(const movement_log_t *log, movement_range_t range,
                                       movement_filter_t filter, unsigned page, unsigned page_size)
{
    movement_history_t result = {0};
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (history_matches(record, range.start, range.end, filter)) {
            ++result.total;
            add_duration(&result.duration[movement_record_kind(record)], record);
        }
    }
    if (!result.total) {
        return result;
    }
    unsigned last_page = (result.total - 1) / page_size;
    result.page = page <= last_page ? page : last_page;
    unsigned offset = result.page * page_size;
    uint32_t first = range.start, last = range.end - 1;
    // Find the timestamp at the desired rank without allocating a copy of the journal.
    while (offset && first < last) {
        uint32_t mid = first + (last - first + 1) / 2;
        if (history_count(log, mid, range.end, filter) > offset) {
            first = mid;
        } else {
            last = mid - 1;
        }
    }
    unsigned skip_ties = offset ? offset - history_count(log, last + 1, range.end, filter) : 0;
    unsigned journal_offsets[MOVEMENT_WEB_HISTORY_ROWS];
    // When stamps tie, keep reverse insertion order, including across page boundaries.
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (!history_matches(record, range.start, last + 1, filter)) {
            continue;
        }
        if (skip_ties && record.stamp == last) {
            --skip_ties;
            continue;
        }
        insert_history_record(&result, journal_offsets, page_size, record, i);
    }
    for (unsigned i = 0; i < result.count; ++i) {
        result.ordinal[i] = daily_ordinal(log, result.records[i], journal_offsets[i]);
        result.sequences[i] = log->last_sequence - journal_offsets[i];
    }
    return result;
}

movement_history_t movement_history(const movement_log_t *log, movement_range_t range,
                                    movement_filter_t filter, unsigned page)
{
    return history_page(log, range, filter, page, MOVEMENT_HISTORY_ROWS);
}

movement_history_t movement_web_history(const movement_log_t *log, movement_range_t range,
                                        movement_filter_t filter, unsigned page)
{
    return history_page(log, range, filter, page, MOVEMENT_WEB_HISTORY_ROWS);
}

unsigned movement_heart_history(const movement_log_t *log, bool pending_only,
                                unsigned offset, movement_record_t *entries,
                                unsigned limit, unsigned *total)
{
    unsigned count = 0;
    *total = 0;
    for (unsigned i = 0; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (!movement_record_is_heart(record)) {
            continue;
        }
        movement_heart_record_t heart = movement_record_heart(record);
        if (!heart.detail_only && (!pending_only || (heart.suspected_movement && !heart.movement_saved)) &&
            (*total)++ >= offset && count < limit) {
            entries[count++] = record;
        }
    }
    return count;
}
