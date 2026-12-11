#include "movement_store.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#define STORE_PARTITION "movement"
#define STORE_NAMESPACE "journal_v1"
#define IMPORT_KEY "pending_import"
#define CLEAR_KEY "pending_clear"
#define REWRITE_KEY "pending_rewrite"
#define SAVE_MOVEMENT_KEY "save_movement"
#define TD_PACK_KEY "td_packed"
#define TD_RECOVERY_NAMESPACE "td_recovery"
#define TD_IMPORT_KEY "backup_import"
#define EARLY_MONITOR_KEY "heart_v1"
#define LEGACY_SETTINGS_KEY "settings"
#define SETTINGS_V3_KEY "settings_v3"
#define SETTINGS_V4_KEY "settings_v4"
#define SETTINGS_V5_KEY "settings_v5"
#define SETTINGS_KEY "settings_v6"

enum { SETTINGS_VERSION_LEGACY = 1, SETTINGS_VERSION_WITH_GUARD = 2, SETTINGS_GUARD_DISABLED = 0x80 };
enum { SLOT_MASK = MOVEMENT_CAPACITY - 1, RECORD_TAG = 0x800 };
enum {
    TIMED_TAG = 0xc00,
    TIMED_LOW_BITS = 10,
    TIMED_LOW_MASK = (1 << TIMED_LOW_BITS) - 1,
    TIMED_SEQUENCE_BITS = 27,
    TIMED_SEQUENCE_MASK = (1 << TIMED_SEQUENCE_BITS) - 1,
};

_Static_assert(MOVEMENT_CAPACITY == 4096, "NVS slot keys and tags use twelve bits");
_Static_assert((unsigned)MOVEMENT_RECORD_HEART_DATA_MASK < RECORD_TAG, "Heart data must fit below the manual tag");
_Static_assert((TIMED_TAG | TIMED_LOW_MASK) == SLOT_MASK &&
               TIMED_LOW_BITS + (32 - TIMED_SEQUENCE_BITS) == 15,
               "Timed encoding must fit the kind and duration in the reused bits");

typedef struct {
    uint16_t hourly_reference;
    uint16_t daily_reference;
    uint8_t theme;
    uint8_t volume;
    uint8_t brightness;
    uint8_t flags;
} stored_settings_v3_t;

typedef struct {
    stored_settings_v3_t base;
    uint8_t heart_movement_min_bpm;
    uint8_t heart_analysis_rate;
    uint8_t heart_min_coverage_seconds;
    uint8_t reserved;
} stored_settings_t;

enum { SETTINGS_V5_SIZE = offsetof(stored_settings_t, heart_min_coverage_seconds) };
_Static_assert(sizeof(stored_settings_v3_t) == 8 && SETTINGS_V5_SIZE == 10 && sizeof(stored_settings_t) == 12,
               "Settings storage layouts must be stable");

typedef struct {
    uint32_t before;
    uint32_t count;
} pending_import_t;

typedef struct {
    uint32_t first;
    uint32_t count;
} pending_clear_t;

typedef struct {
    uint32_t first;
    uint32_t before_count;
    uint32_t count;
    movement_record_t records[]; // Replacement tail in oldest-first order.
} pending_rewrite_t;

static nvs_handle_t s_store;
static esp_err_t write_record(uint32_t sequence, movement_record_t record);

static void record_key(char key[5], uint32_t sequence)
{
    snprintf(key, 5, "f%03x", movement_slot(sequence));
}

static bool decode_record(const char *key, uint64_t value, uint32_t *sequence, movement_record_t *record)
{
    unsigned slot;
    if (sscanf(key, "f%3x", &slot) != 1 || slot >= MOVEMENT_CAPACITY) {
        return false;
    }
    // The key already encodes the low twelve sequence bits. Use that redundancy
    // to store flags or heart data in the same atomic entry as the timestamp.
    uint32_t encoded = value >> 32;
    *sequence = (encoded & ~((uint32_t)SLOT_MASK)) | ((slot + 1) & SLOT_MASK);
    uint32_t tag = encoded ^ *sequence;
    if (tag >= TIMED_TAG) {
        *sequence &= TIMED_SEQUENCE_MASK;
    }
    if (!*sequence) {
        return false;
    }
    char canonical[5];
    record_key(canonical, *sequence);
    if (strcmp(key, canonical)) {
        return false;
    }
    if (tag >= TIMED_TAG) {
        uint32_t data = (encoded >> TIMED_SEQUENCE_BITS) << TIMED_LOW_BITS | (tag & TIMED_LOW_MASK);
        *record = (movement_record_t){.stamp = (uint32_t)value, .flags = MOVEMENT_RECORD_TIMED | data};
    } else if (tag & RECORD_TAG) {
        uint16_t flags = tag & MOVEMENT_RECORD_FLAGS;
        if (!flags || tag != (RECORD_TAG | flags)) {
            return false;
        }
        *record = (movement_record_t){.stamp = (uint32_t)value, .flags = flags};
    } else {
        *record = movement_record_from_data((uint32_t)value, tag);
    }
    return movement_record_valid(*record);
}

static esp_err_t restore_record(movement_log_t *log, movement_restore_t *restore,
                                const nvs_entry_info_t *entry, const pending_import_t *pending)
{
    uint64_t value;
    esp_err_t error = nvs_get_u64(s_store, entry->key, &value);
    if (error != ESP_OK) {
        return error;
    }
    uint32_t sequence;
    movement_record_t record;
    if (!decode_record(entry->key, value, &sequence, &record)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pending->count && sequence > pending->before) {
        return sequence - pending->before <= pending->count ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    return movement_restore_add(log, restore, sequence, record) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t read_pending_import(pending_import_t *pending)
{
    size_t size = sizeof(*pending);
    esp_err_t error = nvs_get_blob(s_store, IMPORT_KEY, pending, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (error != ESP_OK) {
        return error;
    }
    return size == sizeof(*pending) && pending->count && pending->count <= MOVEMENT_CAPACITY &&
           pending->count <= UINT32_MAX - pending->before ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t erase_marker_from(nvs_handle_t store, const char *key)
{
    esp_err_t error = nvs_erase_key(store, key);
    return error == ESP_OK ? nvs_commit(store) : error;
}

static esp_err_t erase_marker(const char *key)
{
    return erase_marker_from(s_store, key);
}

static esp_err_t discard_import_slots(const pending_import_t *pending, bool td)
{
    for (uint32_t i = 0; i < pending->count; ++i) {
        uint32_t sequence = pending->before + 1 + i;
        char key[5];
        uint64_t value;
        record_key(key, sequence);
        esp_err_t error = nvs_get_u64(s_store, key, &value);
        if (error == ESP_OK) {
            uint32_t actual;
            movement_record_t record;
            if (!decode_record(key, value, &actual, &record) || actual != sequence) {
                return ESP_ERR_INVALID_STATE;
            }
            error = nvs_erase_key(s_store, key);
        }
        if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
            return error;
        }
        if (td) {
            char automatic[10];
            snprintf(automatic, sizeof(automatic), "a%08" PRIx32, sequence);
            error = nvs_erase_key(s_store, automatic);
            if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
                return error;
            }
        }
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    return nvs_commit(s_store);
}

static esp_err_t rollback_import(const pending_import_t *pending)
{
    esp_err_t error = discard_import_slots(pending, false);
    return error == ESP_OK ? erase_marker(IMPORT_KEY) : error;
}

static esp_err_t finish_clear(const pending_clear_t *pending)
{
    for (uint32_t i = 0; i < pending->count; ++i) {
        char key[5];
        record_key(key, pending->first + i);
        esp_err_t error = nvs_erase_key(s_store, key);
        if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
            return error;
        }
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    esp_err_t error = nvs_commit(s_store);
    return error == ESP_OK ? erase_marker(CLEAR_KEY) : error;
}

static esp_err_t recover_clear(movement_log_t *log)
{
    pending_clear_t pending = {0};
    size_t size = sizeof(pending);
    esp_err_t error = nvs_get_blob(s_store, CLEAR_KEY, &pending, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (error != ESP_OK) {
        return error;
    }
    if (size != sizeof(pending) || !pending.first || !pending.count ||
        pending.count > MOVEMENT_CAPACITY || pending.count - 1 > UINT32_MAX - pending.first) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(log, 0, sizeof(*log));
    return finish_clear(&pending);
}

static size_t rewrite_size(unsigned count)
{
    return sizeof(pending_rewrite_t) + count * sizeof(movement_record_t);
}

static esp_err_t finish_rewrite(const pending_rewrite_t *rewrite)
{
    for (unsigned i = 0; i < rewrite->before_count; ++i) {
        uint32_t sequence = rewrite->first + i;
        esp_err_t error;
        if (i < rewrite->count) {
            error = write_record(sequence, rewrite->records[i]);
        } else {
            char key[5];
            record_key(key, sequence);
            error = nvs_erase_key(s_store, key);
            if (error == ESP_ERR_NVS_NOT_FOUND) {
                error = ESP_OK;
            }
        }
        if (error != ESP_OK) {
            return error;
        }
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    esp_err_t error = nvs_commit(s_store);
    return error == ESP_OK ? erase_marker(REWRITE_KEY) : error;
}

static esp_err_t recover_rewrite(void)
{
    size_t size = 0;
    esp_err_t error = nvs_get_blob(s_store, REWRITE_KEY, NULL, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (error != ESP_OK) {
        return error;
    }
    if (size < rewrite_size(0) || size > rewrite_size(MOVEMENT_CAPACITY)) {
        return ESP_ERR_INVALID_STATE;
    }
    pending_rewrite_t *rewrite = malloc(size);
    if (!rewrite) {
        return ESP_ERR_NO_MEM;
    }
    error = nvs_get_blob(s_store, REWRITE_KEY, rewrite, &size);
    if (error == ESP_OK &&
        (size < rewrite_size(0) || !rewrite->first || !rewrite->before_count ||
         rewrite->before_count > MOVEMENT_CAPACITY || rewrite->count > rewrite->before_count ||
         rewrite->before_count - 1 > UINT32_MAX - rewrite->first || size != rewrite_size(rewrite->count))) {
        error = ESP_ERR_INVALID_STATE;
    }
    for (unsigned i = 0; error == ESP_OK && i < rewrite->count; ++i) {
        if (!movement_record_valid(rewrite->records[i])) {
            error = ESP_ERR_INVALID_STATE;
        }
    }
    if (error == ESP_OK) {
        error = finish_rewrite(rewrite);
    }
    free(rewrite);
    return error;
}

static esp_err_t rewrite_tail(movement_log_t *log, const pending_rewrite_t *rewrite)
{
    // Keep the desired final tail durable before altering any slots. Startup
    // can replay it even when a reset interrupts a rewrite halfway through.
    esp_err_t error = nvs_set_blob(s_store, REWRITE_KEY, rewrite, rewrite_size(rewrite->count));
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        error = finish_rewrite(rewrite);
    }
    if (error == ESP_OK) {
        for (unsigned i = 0; i < rewrite->before_count; ++i) {
            movement_record_t record = {0};
            if (i < rewrite->count) {
                record = rewrite->records[i];
                ++record.stamp;
            }
            log->slots[movement_slot(rewrite->first + i)] = record;
        }
        log->count -= rewrite->before_count - rewrite->count;
        log->last_sequence = log->count ? rewrite->first - 1 + rewrite->count : 0;
    }
    return error;
}

static esp_err_t finish_save_movement(movement_log_t *log, uint32_t through)
{
    if (!through || through > log->last_sequence) {
        return ESP_ERR_INVALID_STATE;
    }
    unsigned first = log->last_sequence - through;
    for (unsigned i = first; i < log->count; ++i) {
        movement_record_t record = movement_log_record(log, i);
        if (!movement_record_is_heart(record)) {
            continue;
        }
        movement_heart_record_t heart = movement_record_heart(record);
        if (heart.suspected_movement && !heart.movement_saved) {
            heart.movement_saved = true;
            record = movement_record_with_heart(record.stamp, heart);
            uint32_t sequence = log->last_sequence - i;
            esp_err_t error = write_record(sequence, record);
            if (error != ESP_OK) {
                return error;
            }
            ++record.stamp;
            log->slots[movement_slot(sequence)] = record;
        }
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    esp_err_t error = nvs_commit(s_store);
    return error == ESP_OK ? erase_marker(SAVE_MOVEMENT_KEY) : error;
}

static esp_err_t recover_save_movement(movement_log_t *log)
{
    uint32_t through;
    esp_err_t error = nvs_get_u32(s_store, SAVE_MOVEMENT_KEY, &through);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    return error == ESP_OK ? finish_save_movement(log, through) : error;
}

typedef enum {
    TD_CLEAR_ALL, TD_CLEAR_AUTOMATIC, TD_CLEAR_HEART, TD_DELETE_RECORD, TD_DELETE_RECORD_V1,
} td_operation_t;

typedef struct {
    uint32_t first;
    uint32_t count_or_edge;
    uint32_t stamps[];
} td_snapshot_t;

static esp_err_t erase_optional(nvs_handle_t store, const char *key)
{
    esp_err_t error = nvs_erase_key(store, key);
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
}

static movement_record_t td_snapshot_record(const td_snapshot_t *snapshot, unsigned kept,
                                             unsigned index, unsigned automatic_width, bool detail_only)
{
    const uint8_t *automatic = (const uint8_t *)(snapshot->stamps + kept);
    uint16_t data = 0;
    if (automatic_width) {
        data = automatic[index * automatic_width];
        if (automatic_width == sizeof(uint16_t)) {
            data |= (uint16_t)automatic[index * automatic_width + 1] << 8;
        }
        if (data && detail_only) {
            data |= MOVEMENT_RECORD_DETAIL_ONLY;
        }
    }
    return movement_record_from_data(snapshot->stamps[index], data);
}

static bool td_snapshot_range(const td_snapshot_t *snapshot, unsigned kept, td_operation_t operation,
                              uint32_t *erase_first, unsigned *erase_count)
{
    uint32_t first = snapshot->first, count = snapshot->count_or_edge;
    if (!first || !count) {
        return false;
    }
    if (operation == TD_DELETE_RECORD || operation == TD_DELETE_RECORD_V1) {
        uint32_t edge = count;
        *erase_first = edge;
        *erase_count = 1;
        return (uint64_t)first + kept == edge ||
               (kept && (uint64_t)edge + 1 == first && kept - 1 <= UINT32_MAX - first);
    }
    if (count > MOVEMENT_CAPACITY || kept > count || count - 1 > UINT32_MAX - first ||
        (operation == TD_CLEAR_AUTOMATIC && kept == count)) {
        return false;
    }
    *erase_count = count - kept;
    *erase_first = *erase_count ? first + kept : 0;
    return true;
}

static esp_err_t recover_td_snapshot(nvs_handle_t source, const char *key, td_operation_t operation)
{
    size_t size = 0;
    esp_err_t error = nvs_get_blob(source, key, NULL, &size);
    if (error != ESP_OK) {
        return error;
    }
    unsigned width = operation == TD_DELETE_RECORD ? 2 :
        (operation == TD_CLEAR_HEART || operation == TD_DELETE_RECORD_V1) ? 1 : 0;
    unsigned record_size = sizeof(uint32_t) + width;
    unsigned limit = operation == TD_CLEAR_ALL ? 0 :
        (operation == TD_DELETE_RECORD || operation == TD_DELETE_RECORD_V1) ? (MOVEMENT_CAPACITY - 1) / 2 :
        MOVEMENT_CAPACITY;
    if (size < sizeof(td_snapshot_t) || size > sizeof(td_snapshot_t) + limit * record_size ||
        (size - sizeof(td_snapshot_t)) % record_size) {
        return ESP_ERR_INVALID_STATE;
    }
    unsigned kept = (size - sizeof(td_snapshot_t)) / record_size;
    td_snapshot_t *snapshot = malloc(size);
    if (!snapshot) {
        return ESP_ERR_NO_MEM;
    }
    size_t read_size = size;
    uint32_t erase_first;
    unsigned erase_count;
    error = nvs_get_blob(source, key, snapshot, &read_size);
    if (error == ESP_OK && (read_size != size ||
        !td_snapshot_range(snapshot, kept, operation, &erase_first, &erase_count))) {
        error = ESP_ERR_INVALID_STATE;
    }
    for (unsigned i = 0; error == ESP_OK && i < kept; ++i) {
        movement_record_t record = td_snapshot_record(snapshot, kept, i, width, operation == TD_CLEAR_HEART);
        if (!movement_record_valid(record)) {
            error = ESP_ERR_INVALID_STATE;
        }
    }
    for (unsigned i = 0; error == ESP_OK && i < kept; ++i) {
        uint32_t sequence = snapshot->first + i;
        movement_record_t record = td_snapshot_record(snapshot, kept, i, width, operation == TD_CLEAR_HEART);
        if (!movement_record_is_heart(record)) {
            // A manual timestamp must not inherit the destination's old BPM.
            char automatic[10];
            snprintf(automatic, sizeof(automatic), "a%08" PRIx32, sequence);
            error = erase_optional(s_store, automatic);
        }
        if (error == ESP_OK) {
            error = write_record(sequence, record);
        }
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    for (unsigned i = 0; error == ESP_OK && i < erase_count; ++i) {
        char slot[5];
        record_key(slot, erase_first + i);
        error = erase_optional(s_store, slot);
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    if (error == ESP_OK && operation != TD_DELETE_RECORD && operation != TD_DELETE_RECORD_V1) {
        error = erase_optional(s_store, EARLY_MONITOR_KEY);
    }
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    free(snapshot);
    return error == ESP_OK ? erase_marker_from(source, key) : error;
}

static esp_err_t recover_td_journal(void)
{
    const struct { const char *key; td_operation_t operation; } markers[] = {
        {"pending_clear2", TD_CLEAR_ALL},
        {"pending_delauto", TD_CLEAR_AUTOMATIC},
        {"clear_heart", TD_CLEAR_HEART},
    };
    for (unsigned i = 0; i < sizeof(markers) / sizeof(*markers); ++i) {
        esp_err_t error = recover_td_snapshot(s_store, markers[i].key, markers[i].operation);
        if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
            return error;
        }
    }
    esp_err_t error = recover_td_snapshot(s_store, "pending_delone2", TD_DELETE_RECORD);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        error = recover_td_snapshot(s_store, "pending_delone", TD_DELETE_RECORD_V1);
    }
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
}

static esp_err_t open_td_recovery(nvs_open_mode_t mode, nvs_handle_t *source)
{
    esp_err_t error = nvs_flash_init_partition("heart_data");
    if (error == ESP_ERR_NOT_FOUND) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    return error == ESP_OK ? nvs_open_from_partition("heart_data", TD_RECOVERY_NAMESPACE, mode, source) : error;
}

esp_err_t movement_store_read_td_import(movement_td_import_t *pending)
{
    *pending = (movement_td_import_t){0};
    nvs_handle_t source;
    esp_err_t error = open_td_recovery(NVS_READONLY, &source);
    if (error == ESP_OK) {
        size_t size = sizeof(*pending);
        error = nvs_get_blob(source, TD_IMPORT_KEY, pending, &size);
        nvs_close(source);
        if (error == ESP_OK && (size != sizeof(*pending) ||
            (pending->phase != MOVEMENT_TD_IMPORT_PREPARED && pending->phase != MOVEMENT_TD_IMPORT_COMMITTED) ||
            !(pending->details_count || pending->monitor_count) || pending->details_count > MOVEMENT_CAPACITY ||
            pending->monitor_count > MOVEMENT_CAPACITY || pending->details_count > UINT32_MAX - pending->details_before ||
            pending->monitor_count > UINT32_MAX - pending->monitor_before)) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
}

esp_err_t movement_store_finish_td_import(void)
{
    nvs_handle_t source;
    esp_err_t error = open_td_recovery(NVS_READWRITE, &source);
    if (error == ESP_OK) {
        error = erase_marker_from(source, TD_IMPORT_KEY);
        nvs_close(source);
    }
    return error;
}

static esp_err_t recover_external_td_clear(void)
{
    nvs_handle_t source;
    esp_err_t error = open_td_recovery(NVS_READONLY, &source);
    if (error == ESP_OK) {
        size_t size = 0;
        error = nvs_get_blob(source, "clear_heart", NULL, &size);
        nvs_close(source);
    }
    if (error != ESP_OK) {
        return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
    }
    error = open_td_recovery(NVS_READWRITE, &source);
    if (error == ESP_OK) {
        error = recover_td_snapshot(source, "clear_heart", TD_CLEAR_HEART);
        nvs_close(source);
    }
    return error;
}

static esp_err_t read_td_heart(uint32_t sequence, movement_heart_record_t *heart)
{
    char key[10];
    snprintf(key, sizeof(key), "a%08" PRIx32, sequence);
    uint8_t bpm;
    esp_err_t error = nvs_get_u8(s_store, key, &bpm);
    if (error != ESP_OK) {
        return error;
    }
    if (bpm == MOVEMENT_RECORD_NO_SIGNAL_DATA) {
        heart->heart_quality = MOVEMENT_HEART_QUALITY_MISSING;
        return ESP_OK;
    }
    if (bpm < MOVEMENT_HEART_MIN_BPM || bpm > MOVEMENT_HEART_MAX_BPM) {
        return ESP_ERR_INVALID_STATE;
    }
    heart->automatic_bpm = bpm;
    uint32_t group = (sequence - 1) / 32;
    uint32_t mask = UINT32_C(1) << ((sequence - 1) % 32);
    const char prefixes[] = {'m', 'p', 'h', 'q', 'i', 'e'};
    for (unsigned i = 0; i < sizeof(prefixes); ++i) {
        char prefix = prefixes[i];
        snprintf(key, sizeof(key), "%c%08" PRIx32, prefix, group);
        uint32_t flags;
        error = nvs_get_u32(s_store, key, &flags);
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            continue;
        }
        if (error != ESP_OK) {
            return error;
        }
        if (flags & mask) {
            switch (prefix) {
            case 'p': heart->movement_saved = true; heart->suspected_movement = true; break;
            case 'm': heart->suspected_movement = true; break;
            case 'h': heart->detail_only = true; break;
            case 'q': heart->heart_quality = MOVEMENT_HEART_QUALITY_MEASURED; break;
            case 'i': heart->heart_quality = MOVEMENT_HEART_QUALITY_INFERRED; break;
            case 'e': heart->heart_quality = MOVEMENT_HEART_QUALITY_ESTIMATED; break;
            }
        }
    }
    return ESP_OK;
}

static esp_err_t erase_td_keys(nvs_type_t type, const char *prefixes)
{
    nvs_iterator_t iterator = NULL;
    esp_err_t error = nvs_entry_find_in_handle(s_store, type, &iterator);
    unsigned scanned = 0;
    while (error == ESP_OK) {
        nvs_entry_info_t entry;
        error = nvs_entry_info(iterator, &entry);
        if (error != ESP_OK) {
            break;
        }
        if (strlen(entry.key) == 9 && strchr(prefixes, entry.key[0]) &&
            strspn(entry.key + 1, "0123456789abcdef") == 8) {
            error = nvs_erase_key(s_store, entry.key);
            if (error != ESP_OK) {
                nvs_release_iterator(iterator);
                return error;
            }
        }
        if (++scanned % 32 == 0) {
            vTaskDelay(1);
        }
        error = nvs_entry_next(&iterator);
    }
    nvs_release_iterator(iterator);
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
}

static esp_err_t pack_td_records(movement_log_t *log)
{
    uint32_t stage = 0;
    esp_err_t error = nvs_get_u32(s_store, TD_PACK_KEY, &stage);
    if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
        return error;
    }
    if (stage == 2) {
        return ESP_OK;
    }
    if (stage > 2) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!stage) {
        for (unsigned i = 0; i < log->count; ++i) {
            movement_record_t record = movement_log_record(log, i);
            uint32_t sequence = log->last_sequence - i;
            if (!record.flags) {
                movement_heart_record_t heart = {0};
                error = read_td_heart(sequence, &heart);
                if (error == ESP_OK) {
                    record = movement_record_with_heart(record.stamp, heart);
                    if (!movement_record_valid(record)) {
                        return ESP_ERR_INVALID_STATE;
                    }
                    error = write_record(sequence, record);
                    if (error == ESP_OK) {
                        ++record.stamp;
                        log->slots[movement_slot(sequence)] = record;
                    }
                }
                if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
                    return error;
                }
            }
            if ((i + 1) % 32 == 0) {
                vTaskDelay(1);
            }
        }
        // Finish tagging in place before any later compaction can reuse old sequences.
        error = nvs_commit(s_store);
        if (error == ESP_OK) {
            error = nvs_set_u32(s_store, TD_PACK_KEY, 1);
        }
        if (error == ESP_OK) {
            error = nvs_commit(s_store);
        }
        if (error != ESP_OK) {
            return error;
        }
    }
    error = erase_td_keys(NVS_TYPE_U8, "a");
    if (error == ESP_OK) {
        error = erase_td_keys(NVS_TYPE_U32, "mphqie");
    }
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        error = nvs_set_u32(s_store, TD_PACK_KEY, 2);
    }
    return error == ESP_OK ? nvs_commit(s_store) : error;
}

esp_err_t movement_store_read_early_monitor(movement_record_t records[MOVEMENT_LEGACY_HEART_CAPACITY], unsigned *count)
{
    struct { uint32_t stamp, bpm; } entries[MOVEMENT_LEGACY_HEART_CAPACITY];
    size_t size = sizeof(entries);
    *count = 0;
    esp_err_t error = nvs_get_blob(s_store, EARLY_MONITOR_KEY, entries, &size);
    if (error != ESP_OK) {
        return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
    }
    if (size > sizeof(entries) || size % sizeof(entries[0])) {
        return ESP_ERR_INVALID_STATE;
    }
    unsigned total = size / sizeof(entries[0]);
    for (unsigned i = 0; i < total; ++i) {
        unsigned index = total - 1 - i;
        if (entries[index].bpm < MOVEMENT_HEART_MIN_BPM || entries[index].bpm > MOVEMENT_HEART_MAX_BPM ||
            !movement_stamp_valid(entries[index].stamp)) {
            return ESP_ERR_INVALID_STATE;
        }
        records[i] = movement_record_from_data(entries[index].stamp, entries[index].bpm);
    }
    *count = total;
    return ESP_OK;
}

esp_err_t movement_store_remove_early_monitor(void)
{
    return erase_marker(EARLY_MONITOR_KEY);
}

esp_err_t movement_store_open(movement_log_t *log)
{
    esp_err_t error = nvs_flash_init_partition(STORE_PARTITION);
    if (error != ESP_OK) {
        return error;
    }
    movement_td_import_t td;
    error = movement_store_read_td_import(&td);
    if (error != ESP_OK) {
        return error;
    }
    error = nvs_open_from_partition(STORE_PARTITION, STORE_NAMESPACE, NVS_READWRITE, &s_store);
    if (error != ESP_OK) {
        return error;
    }

    pending_import_t pending = {0};
    error = recover_td_journal();
    if (error == ESP_OK) {
        error = recover_external_td_clear();
    }
    if (error == ESP_OK) {
        error = recover_clear(log);
    }
    if (error == ESP_OK) {
        error = recover_rewrite();
    }
    if (error == ESP_OK) {
        error = read_pending_import(&pending);
    }
    if (error == ESP_OK && td.phase) {
        if (pending.count) {
            error = ESP_ERR_INVALID_STATE;
        } else if (td.phase == MOVEMENT_TD_IMPORT_PREPARED) {
            pending = (pending_import_t){.before = td.details_before, .count = td.details_count};
        }
    }
    if (error != ESP_OK) {
        nvs_close(s_store);
        return error;
    }

    movement_restore_t restore = {0};
    nvs_iterator_t iterator = NULL;
    unsigned scanned = 0;
    error = nvs_entry_find_in_handle(s_store, NVS_TYPE_U64, &iterator);
    while (error == ESP_OK) {
        nvs_entry_info_t entry;
        error = nvs_entry_info(iterator, &entry);
        if (error == ESP_OK) {
            error = restore_record(log, &restore, &entry, &pending);
        }
        if (error != ESP_OK) {
            break;
        }
        if (++scanned % 32 == 0) {
            vTaskDelay(1);
        }
        error = nvs_entry_next(&iterator);
    }
    nvs_release_iterator(iterator);
    if (error == ESP_ERR_NVS_NOT_FOUND && movement_restore_finish(log, &restore)) {
        if (td.phase && log->last_sequence != td.details_before +
            (td.phase == MOVEMENT_TD_IMPORT_COMMITTED ? td.details_count : 0)) {
            nvs_close(s_store);
            return ESP_ERR_INVALID_STATE;
        }
        if (!pending.count ||
            (log->last_sequence == pending.before && pending.count <= MOVEMENT_CAPACITY - log->count)) {
            error = !pending.count ? ESP_OK : td.phase ? discard_import_slots(&pending, true) : rollback_import(&pending);
            if (error == ESP_OK) {
                error = pack_td_records(log);
            }
            if (error == ESP_OK) {
                error = recover_save_movement(log);
            }
            if (error != ESP_OK) {
                // Retain the restored history for viewing, while disabling writes.
                nvs_close(s_store);
            }
            return error;
        }
    }
    memset(log, 0, sizeof(*log));
    nvs_close(s_store);
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_INVALID_STATE : error;
}

esp_err_t movement_store_get_clock(uint32_t *stamp)
{
    esp_err_t error = nvs_get_u32(s_store, "clock", stamp);
    if (error == ESP_OK && !movement_stamp_valid(*stamp)) {
        return ESP_ERR_INVALID_STATE;
    }
    return error;
}

esp_err_t movement_store_set_clock(uint32_t stamp)
{
    esp_err_t error = nvs_set_u32(s_store, "clock", stamp);
    return error == ESP_OK ? nvs_commit(s_store) : error;
}

static bool settings_valid(movement_settings_t settings)
{
    return (settings.theme == MOVEMENT_THEME_PINK || settings.theme == MOVEMENT_THEME_DARK) &&
           settings.volume <= 100 && settings.brightness >= MOVEMENT_BRIGHTNESS_MIN &&
           settings.brightness <= 100 && settings.hourly_reference <= MOVEMENT_REFERENCE_MAX &&
           settings.daily_reference <= MOVEMENT_REFERENCE_MAX &&
           (!settings.heart_movement_min_bpm ||
            (settings.heart_movement_min_bpm >= MOVEMENT_HEART_MIN_BPM &&
             settings.heart_movement_min_bpm <= MOVEMENT_HEART_MAX_BPM)) &&
           settings.heart_analysis_rate >= MOVEMENT_HEART_ANALYSIS_RATE_MIN &&
           settings.heart_analysis_rate <= MOVEMENT_HEART_ANALYSIS_RATE_MAX &&
           settings.heart_min_coverage_seconds >= MOVEMENT_HEART_COVERAGE_SECONDS_MIN &&
           settings.heart_min_coverage_seconds <= MOVEMENT_HEART_COVERAGE_SECONDS_MAX;
}

static esp_err_t read_legacy_settings(movement_settings_t *settings)
{
    uint32_t value;
    esp_err_t error = nvs_get_u32(s_store, LEGACY_SETTINGS_KEY, &value);
    if (error != ESP_OK) {
        return error;
    }
    unsigned version = value >> 24;
    if (version != SETTINGS_VERSION_LEGACY && version != SETTINGS_VERSION_WITH_GUARD) {
        return ESP_ERR_INVALID_STATE;
    }
    unsigned theme_flags = (value >> 16) & 0xff;
    bool guard_disabled = false;
    if (version == SETTINGS_VERSION_WITH_GUARD) {
        guard_disabled = (theme_flags & SETTINGS_GUARD_DISABLED) != 0;
        theme_flags &= ~SETTINGS_GUARD_DISABLED;
    }
    settings->theme = (movement_theme_t)theme_flags;
    settings->volume = (uint8_t)(value >> 8);
    settings->brightness = (uint8_t)value;
    settings->record_guard_disabled = guard_disabled;
    return ESP_OK;
}

esp_err_t movement_store_get_settings(movement_settings_t *settings)
{
    *settings = (movement_settings_t)MOVEMENT_SETTINGS_DEFAULT;
    movement_settings_t decoded = *settings;
    stored_settings_t stored = {0};
    bool has_coverage = true;
    bool has_analysis_rate = true;
    size_t expected_size = sizeof(stored);
    size_t size = expected_size;
    esp_err_t error = nvs_get_blob(s_store, SETTINGS_KEY, &stored, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        has_coverage = false;
        expected_size = size = SETTINGS_V5_SIZE;
        error = nvs_get_blob(s_store, SETTINGS_V5_KEY, &stored, &size);
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        has_analysis_rate = false;
        size = expected_size;
        error = nvs_get_blob(s_store, SETTINGS_V4_KEY, &stored, &size);
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        expected_size = size = sizeof(stored.base);
        error = nvs_get_blob(s_store, SETTINGS_V3_KEY, &stored, &size);
    }
    if (error == ESP_OK) {
        if (size != expected_size || stored.reserved || (!has_analysis_rate && stored.heart_analysis_rate) ||
            (stored.base.flags & ~SETTINGS_GUARD_DISABLED)) {
            return ESP_ERR_INVALID_STATE;
        }
        decoded.heart_movement_min_bpm = stored.heart_movement_min_bpm;
        if (has_analysis_rate) {
            decoded.heart_analysis_rate = stored.heart_analysis_rate;
        }
        if (has_coverage) {
            decoded.heart_min_coverage_seconds = stored.heart_min_coverage_seconds;
        }
        decoded.theme = (movement_theme_t)stored.base.theme;
        decoded.volume = stored.base.volume;
        decoded.brightness = stored.base.brightness;
        decoded.record_guard_disabled = (stored.base.flags & SETTINGS_GUARD_DISABLED) != 0;
        decoded.hourly_reference = stored.base.hourly_reference;
        decoded.daily_reference = stored.base.daily_reference;
    } else if (error == ESP_ERR_NVS_NOT_FOUND) {
        error = read_legacy_settings(&decoded);
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            return ESP_OK;
        }
    }
    if (error != ESP_OK) {
        return error;
    }
    if (!settings_valid(decoded)) {
        return ESP_ERR_INVALID_STATE;
    }
    *settings = decoded;
    return ESP_OK;
}

esp_err_t movement_store_set_settings(movement_settings_t settings)
{
    if (!settings_valid(settings)) {
        return ESP_ERR_INVALID_ARG;
    }
    const stored_settings_t stored = {
        .base = {
            .hourly_reference = settings.hourly_reference,
            .daily_reference = settings.daily_reference,
            .theme = settings.theme,
            .volume = settings.volume,
            .brightness = settings.brightness,
            .flags = settings.record_guard_disabled ? SETTINGS_GUARD_DISABLED : 0,
        },
        .heart_movement_min_bpm = settings.heart_movement_min_bpm,
        .heart_analysis_rate = settings.heart_analysis_rate,
        .heart_min_coverage_seconds = settings.heart_min_coverage_seconds,
    };
    // Store both references and the other settings in a single NVS entry.
    esp_err_t error = nvs_set_blob(s_store, SETTINGS_KEY, &stored, sizeof(stored));
    return error == ESP_OK ? nvs_commit(s_store) : error;
}

static esp_err_t write_record(uint32_t sequence, movement_record_t record)
{
    char key[5];
    record_key(key, sequence);
    uint32_t encoded;
    if (movement_record_is_timed(record)) {
        if (sequence > TIMED_SEQUENCE_MASK) {
            return ESP_ERR_INVALID_STATE;
        }
        // Keep a timed event atomic in the same NVS entry. The kind and duration
        // use ten tag bits plus the highest five bits of the sequence word.
        uint32_t data = record.flags & (MOVEMENT_RECORD_TIMED - 1);
        encoded = (sequence ^ (TIMED_TAG | (data & TIMED_LOW_MASK))) |
                  ((data >> TIMED_LOW_BITS) << TIMED_SEQUENCE_BITS);
    } else {
        uint32_t tag = movement_record_is_heart(record) ? movement_record_automatic_data(record) :
                       record.flags ? RECORD_TAG | record.flags : 0;
        encoded = sequence ^ tag;
    }
    return nvs_set_u64(s_store, key, (uint64_t)encoded << 32 | record.stamp);
}

esp_err_t movement_store_append(movement_log_t *log, movement_record_t record)
{
    if (log->last_sequence == UINT32_MAX || !movement_record_valid(record)) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t error = write_record(log->last_sequence + 1, record);
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        movement_log_append(log, record);
    }
    return error;
}

esp_err_t movement_store_import(movement_log_t *log, const movement_record_t *records, unsigned count)
{
    if (count > MOVEMENT_CAPACITY - log->count || count > UINT32_MAX - log->last_sequence) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (!movement_record_valid(records[i])) {
            return ESP_ERR_INVALID_ARG;
        }
        if (movement_record_is_timed(records[i]) && log->last_sequence + 1 + i > TIMED_SEQUENCE_MASK) {
            return ESP_ERR_INVALID_SIZE;
        }
    }
    if (!count) {
        return ESP_OK;
    }

    // The marker keeps the staged slots invisible until the whole batch is
    // durable. A reset before that point rolls back only these unused slots.
    pending_import_t pending = {.before = log->last_sequence, .count = count};
    esp_err_t error = nvs_set_blob(s_store, IMPORT_KEY, &pending, sizeof(pending));
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    for (unsigned i = 0; error == ESP_OK && i < count; ++i) {
        error = write_record(pending.before + 1 + i, records[i]);
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        error = erase_marker(IMPORT_KEY);
    }
    if (error == ESP_OK) {
        for (unsigned i = 0; i < count; ++i) {
            movement_log_append(log, records[i]);
        }
    }
    return error;
}

esp_err_t movement_store_rollback_append(movement_log_t *log, uint32_t before, unsigned count)
{
    if (log->last_sequence < before || log->last_sequence - before > count ||
        log->last_sequence - before > log->count) {
        return ESP_ERR_INVALID_STATE;
    }
    // Work from the newest slot down so a reset leaves a contiguous journal.
    while (log->last_sequence > before) {
        char key[5];
        record_key(key, log->last_sequence);
        esp_err_t error = nvs_erase_key(s_store, key);
        if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
            return error;
        }
        movement_log_undo(log);
        if (log->last_sequence % 32 == 0) {
            vTaskDelay(1);
        }
    }
    return nvs_commit(s_store);
}

esp_err_t movement_store_delete(movement_log_t *log, uint32_t sequence)
{
    if (!movement_log_contains(log, sequence) ||
        !movement_record_visible_in_details(movement_log_record(log, log->last_sequence - sequence))) {
        return ESP_ERR_NOT_FOUND;
    }
    unsigned newer = log->last_sequence - sequence;
    if (newer) {
        pending_rewrite_t *rewrite = malloc(rewrite_size(newer));
        if (!rewrite) {
            return ESP_ERR_NO_MEM;
        }
        *rewrite = (pending_rewrite_t){.first = sequence, .before_count = newer + 1, .count = newer};
        for (unsigned i = 0; i < newer; ++i) {
            rewrite->records[i] = movement_log_record(log, newer - 1 - i);
        }
        esp_err_t error = rewrite_tail(log, rewrite);
        free(rewrite);
        return error;
    }
    char key[5];
    record_key(key, log->last_sequence);
    esp_err_t error = nvs_erase_key(s_store, key);
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        movement_log_undo(log);
    }
    return error;
}

esp_err_t movement_store_undo(movement_log_t *log)
{
    uint32_t sequence;
    return movement_log_latest_entry(log, NULL, &sequence) ? movement_store_delete(log, sequence) : ESP_ERR_NOT_FOUND;
}

esp_err_t movement_store_update_time(movement_log_t *log, uint32_t sequence, uint32_t stamp)
{
    if (!movement_log_contains(log, sequence) || !movement_stamp_valid(stamp)) {
        return ESP_ERR_INVALID_ARG;
    }
    movement_record_t record = movement_log_record(log, log->last_sequence - sequence);
    if (!movement_record_visible_in_details(record)) {
        return ESP_ERR_NOT_FOUND;
    }
    if (record.stamp == stamp) {
        return ESP_OK;
    }
    record.stamp = stamp;
    esp_err_t error = write_record(sequence, record);
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        ++record.stamp;
        log->slots[movement_slot(sequence)] = record;
    }
    return error;
}

esp_err_t movement_store_keep_details(movement_log_t *log)
{
    unsigned tail_count = log->count;
    while (tail_count) {
        movement_record_t record = movement_log_record(log, tail_count - 1);
        if (movement_record_is_heart(record) &&
            (!movement_record_visible_in_details(record) || !movement_record_heart(record).detail_only)) {
            break;
        }
        --tail_count;
    }
    if (!tail_count) {
        return ESP_OK;
    }

    pending_rewrite_t *rewrite = malloc(rewrite_size(tail_count));
    if (!rewrite) {
        return ESP_ERR_NO_MEM;
    }
    *rewrite = (pending_rewrite_t){.first = log->last_sequence - tail_count + 1, .before_count = tail_count};
    for (unsigned i = 0; i < tail_count; ++i) {
        movement_record_t record = movement_log_record(log, tail_count - 1 - i);
        if (!movement_record_visible_in_details(record)) {
            continue;
        }
        rewrite->records[rewrite->count++] = movement_record_is_heart(record) ? movement_record_as_detail(record) : record;
    }
    esp_err_t error = rewrite_tail(log, rewrite);
    free(rewrite);
    return error;
}

esp_err_t movement_store_clear(movement_log_t *log)
{
    if (!log->count) {
        return ESP_OK;
    }

    // Persist the exact retained range so a reboot can finish erasing it.
    const pending_clear_t pending = {
        .first = log->last_sequence - log->count + 1,
        .count = log->count,
    };
    esp_err_t error = nvs_set_blob(s_store, CLEAR_KEY, &pending, sizeof(pending));
    if (error == ESP_OK) {
        error = nvs_commit(s_store);
    }
    if (error == ESP_OK) {
        memset(log, 0, sizeof(*log));
        error = finish_clear(&pending);
    }
    return error;
}
