#include "movement_store.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#define STORE_PARTITION "movement"
#define STORE_NAMESPACE "journal_v1"
#define IMPORT_KEY "pending_import"
#define CLEAR_KEY "pending_clear"
#define LEGACY_SETTINGS_KEY "settings"
#define SETTINGS_KEY "settings_v3"

enum { SETTINGS_VERSION_LEGACY = 1, SETTINGS_VERSION_WITH_GUARD = 2, SETTINGS_GUARD_DISABLED = 0x80 };
enum { SLOT_MASK = MOVEMENT_CAPACITY - 1, RECORD_TAG = 0x800 };

_Static_assert(MOVEMENT_CAPACITY == 4096, "NVS slot keys and tags use twelve bits");

typedef struct {
    uint16_t hourly_reference;
    uint16_t daily_reference;
    uint8_t theme;
    uint8_t volume;
    uint8_t brightness;
    uint8_t flags;
} stored_settings_t;

_Static_assert(sizeof(stored_settings_t) == 8, "Settings storage layout must be stable");

typedef struct {
    uint32_t before;
    uint32_t count;
} pending_import_t;

typedef struct {
    uint32_t first;
    uint32_t count;
} pending_clear_t;

static nvs_handle_t s_store;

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
    // to tag new records in the same atomic NVS entry. Legacy entries have no tag.
    uint32_t encoded = value >> 32;
    *sequence = (encoded & ~((uint32_t)SLOT_MASK)) | ((slot + 1) & SLOT_MASK);
    uint32_t tag = encoded ^ *sequence;
    uint8_t flags = tag & MOVEMENT_RECORD_FLAGS;
    if (!*sequence || (tag && (!flags || tag != (RECORD_TAG | flags)))) {
        return false;
    }
    char canonical[5];
    record_key(canonical, *sequence);
    if (strcmp(key, canonical)) {
        return false;
    }
    *record = (movement_record_t){.stamp = (uint32_t)value, .flags = flags};
    return true;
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

static esp_err_t erase_marker(const char *key)
{
    esp_err_t error = nvs_erase_key(s_store, key);
    return error == ESP_OK ? nvs_commit(s_store) : error;
}

static esp_err_t rollback_import(const pending_import_t *pending)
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
        if ((i + 1) % 32 == 0) {
            vTaskDelay(1);
        }
    }
    esp_err_t error = nvs_commit(s_store);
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

esp_err_t movement_store_open(movement_log_t *log)
{
    esp_err_t error = nvs_flash_init_partition(STORE_PARTITION);
    if (error != ESP_OK) {
        return error;
    }
    error = nvs_open_from_partition(STORE_PARTITION, STORE_NAMESPACE, NVS_READWRITE, &s_store);
    if (error != ESP_OK) {
        return error;
    }

    pending_import_t pending = {0};
    error = recover_clear(log);
    if (error == ESP_OK) {
        error = read_pending_import(&pending);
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
        if (!pending.count) {
            return ESP_OK;
        }
        if (log->last_sequence == pending.before && pending.count <= MOVEMENT_CAPACITY - log->count) {
            error = rollback_import(&pending);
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
           settings.daily_reference <= MOVEMENT_REFERENCE_MAX;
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
    *settings = (movement_settings_t){
        .theme = (movement_theme_t)theme_flags,
        .volume = (uint8_t)(value >> 8),
        .brightness = (uint8_t)value,
        .record_guard_disabled = guard_disabled,
    };
    return ESP_OK;
}

esp_err_t movement_store_get_settings(movement_settings_t *settings)
{
    *settings = (movement_settings_t)MOVEMENT_SETTINGS_DEFAULT;
    movement_settings_t decoded;
    stored_settings_t stored;
    size_t size = sizeof(stored);
    esp_err_t error = nvs_get_blob(s_store, SETTINGS_KEY, &stored, &size);
    if (error == ESP_OK) {
        if (size != sizeof(stored) || (stored.flags & ~SETTINGS_GUARD_DISABLED)) {
            return ESP_ERR_INVALID_STATE;
        }
        decoded = (movement_settings_t){
            .theme = (movement_theme_t)stored.theme,
            .volume = stored.volume,
            .brightness = stored.brightness,
            .record_guard_disabled = (stored.flags & SETTINGS_GUARD_DISABLED) != 0,
            .hourly_reference = stored.hourly_reference,
            .daily_reference = stored.daily_reference,
        };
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
        .hourly_reference = settings.hourly_reference,
        .daily_reference = settings.daily_reference,
        .theme = settings.theme,
        .volume = settings.volume,
        .brightness = settings.brightness,
        .flags = settings.record_guard_disabled ? SETTINGS_GUARD_DISABLED : 0,
    };
    // Store both references and the other settings in a single NVS entry.
    esp_err_t error = nvs_set_blob(s_store, SETTINGS_KEY, &stored, sizeof(stored));
    return error == ESP_OK ? nvs_commit(s_store) : error;
}

static esp_err_t write_record(uint32_t sequence, movement_record_t record)
{
    char key[5];
    record_key(key, sequence);
    uint32_t encoded = sequence ^ (record.flags ? RECORD_TAG | record.flags : 0);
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

esp_err_t movement_store_undo(movement_log_t *log)
{
    if (!log->count) {
        return ESP_ERR_NOT_FOUND;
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
