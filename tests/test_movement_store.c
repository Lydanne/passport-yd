#include "movement_store.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/task.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static movement_log_t log;
static uint64_t flash_records[MOVEMENT_CAPACITY];
static uint8_t flash_marker[8];
static bool marker_present;
static uint8_t flash_clear_marker[8];
static bool clear_marker_present, fail_write_clear_marker, fail_erase_clear_marker;
static uint32_t flash_clock;
static uint32_t flash_settings;
static uint8_t flash_settings_v3[8];
static size_t settings_v3_size;
static bool settings_present, fail_settings_write;
static int writes_before_failure = -1;
static int erases_before_failure = -1;
static bool fail_erase_marker, fail_erase_record, fail_commit_after_marker, marker_erased;

static struct mock_nvs_iterator {
    unsigned slot;
} iterator_storage;

static unsigned slot_for_key(const char *key)
{
    assert(key[0] == 'f' && strlen(key) == 4);
    unsigned slot = (unsigned)strtoul(key + 1, NULL, 16);
    assert(slot < MOVEMENT_CAPACITY);
    return slot;
}

void vTaskDelay(TickType_t ticks)
{
    assert(ticks == 1);
}

esp_err_t nvs_flash_init_partition(const char *partition)
{
    assert(!strcmp(partition, "movement"));
    return ESP_OK;
}

esp_err_t nvs_open_from_partition(const char *partition, const char *name, int mode,
                                  nvs_handle_t *handle)
{
    assert(!strcmp(partition, "movement") && !strcmp(name, "journal_v1") && mode == NVS_READWRITE);
    *handle = 1;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) { assert(handle == 1); }

esp_err_t nvs_get_u64(nvs_handle_t handle, const char *key, uint64_t *value)
{
    assert(handle == 1);
    *value = flash_records[slot_for_key(key)];
    return *value ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_set_u64(nvs_handle_t handle, const char *key, uint64_t value)
{
    assert(handle == 1);
    if (writes_before_failure == 0) {
        return ESP_FAIL;
    }
    if (writes_before_failure > 0) {
        --writes_before_failure;
    }
    flash_records[slot_for_key(key)] = value;
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value)
{
    assert(handle == 1);
    if (!strcmp(key, "settings")) {
        if (!settings_present) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        *value = flash_settings;
        return ESP_OK;
    }
    assert(!strcmp(key, "clock"));
    *value = flash_clock;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
    assert(handle == 1);
    assert(!strcmp(key, "clock"));
    flash_clock = value;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *size)
{
    assert(handle == 1);
    if (!strcmp(key, "settings_v3")) {
        assert(*size == sizeof(flash_settings_v3));
        if (!settings_v3_size) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        *size = settings_v3_size;
        memcpy(data, flash_settings_v3, *size);
        return ESP_OK;
    }
    if (!strcmp(key, "pending_clear")) {
        assert(*size == sizeof(flash_clear_marker));
        if (!clear_marker_present) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        memcpy(data, flash_clear_marker, *size);
        return ESP_OK;
    }
    assert(!strcmp(key, "pending_import") && *size == sizeof(flash_marker));
    if (!marker_present) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    memcpy(data, flash_marker, *size);
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t size)
{
    assert(handle == 1);
    if (!strcmp(key, "settings_v3")) {
        assert(size == sizeof(flash_settings_v3));
        if (fail_settings_write) {
            return ESP_FAIL;
        }
        memcpy(flash_settings_v3, data, size);
        settings_v3_size = size;
        return ESP_OK;
    }
    if (!strcmp(key, "pending_clear")) {
        assert(size == sizeof(flash_clear_marker));
        if (fail_write_clear_marker) {
            return ESP_FAIL;
        }
        memcpy(flash_clear_marker, data, size);
        clear_marker_present = true;
        return ESP_OK;
    }
    assert(!strcmp(key, "pending_import") && size == sizeof(flash_marker));
    memcpy(flash_marker, data, size);
    marker_present = true;
    marker_erased = false;
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    assert(handle == 1);
    if (!strcmp(key, "pending_clear")) {
        if (fail_erase_clear_marker) {
            return ESP_FAIL;
        }
        assert(clear_marker_present);
        clear_marker_present = false;
        return ESP_OK;
    }
    if (!strcmp(key, "pending_import")) {
        if (fail_erase_marker) {
            return ESP_FAIL;
        }
        marker_present = false;
        marker_erased = true;
        return ESP_OK;
    }
    unsigned slot = slot_for_key(key);
    if (!flash_records[slot]) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (fail_erase_record || erases_before_failure == 0) {
        return ESP_FAIL;
    }
    if (erases_before_failure > 0) {
        --erases_before_failure;
    }
    flash_records[slot] = 0;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == 1);
    return fail_commit_after_marker && marker_erased ? ESP_FAIL : ESP_OK;
}

static esp_err_t iterate_from(unsigned first, nvs_iterator_t *iterator)
{
    for (unsigned slot = first; slot < MOVEMENT_CAPACITY; ++slot) {
        if (flash_records[slot]) {
            iterator_storage.slot = slot;
            *iterator = &iterator_storage;
            return ESP_OK;
        }
    }
    *iterator = NULL;
    return ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_entry_find_in_handle(nvs_handle_t handle, int type, nvs_iterator_t *iterator)
{
    assert(handle == 1 && type == NVS_TYPE_U64);
    return iterate_from(0, iterator);
}

esp_err_t nvs_entry_next(nvs_iterator_t *iterator)
{
    return iterate_from((*iterator)->slot + 1, iterator);
}

esp_err_t nvs_entry_info(nvs_iterator_t iterator, nvs_entry_info_t *entry)
{
    snprintf(entry->key, sizeof(entry->key), "f%03x", iterator->slot);
    return ESP_OK;
}

void nvs_release_iterator(nvs_iterator_t iterator) { (void)iterator; }

static esp_err_t reboot(void)
{
    log = (movement_log_t){0};
    return movement_store_open(&log);
}

static void test_atomic_import(void)
{
    assert(reboot() == ESP_OK);
    assert(movement_store_append(&log, (movement_record_t){.stamp = 20}) == ESP_OK);
    assert(movement_store_set_clock(100) == ESP_OK);
    const movement_record_t incoming[] = {{50, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG}, {50, 0}, {15, 0}};

    writes_before_failure = 1;
    assert(movement_store_import(&log, incoming, 3) == ESP_FAIL);
    assert(marker_present && flash_records[movement_slot(2)] && log.count == 1);

    // A second power interruption during rollback must keep the old history available.
    fail_erase_record = true;
    assert(reboot() == ESP_FAIL && marker_present && log.count == 1);
    fail_erase_record = false;
    writes_before_failure = -1;
    assert(reboot() == ESP_OK && !marker_present && log.count == 1);
    assert(!flash_records[movement_slot(2)]);

    fail_erase_marker = true;
    assert(movement_store_import(&log, incoming, 3) == ESP_FAIL);
    assert(marker_present && log.count == 1);
    fail_erase_marker = false;
    assert(reboot() == ESP_OK && !marker_present && log.count == 1);

    assert(movement_store_import(&log, incoming, 3) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == 4 && log.last_sequence == 4);
    movement_record_t original = movement_log_record(&log, 3);
    assert(original.stamp == 20 && !original.flags);
    for (unsigned i = 0; i < 3; ++i) {
        movement_record_t record = movement_log_record(&log, 2 - i);
        assert(record.stamp == incoming[i].stamp && record.flags == incoming[i].flags);
    }
    uint32_t stamp;
    assert(movement_store_get_clock(&stamp) == ESP_OK && stamp == 100);

    fail_commit_after_marker = true;
    assert(movement_store_import(&log, incoming, 3) == ESP_FAIL);
    assert(!marker_present && log.count == 4);
    fail_commit_after_marker = false;
    assert(reboot() == ESP_OK && log.count == 7);
}

static void test_wraparound_preserves_existing_slots(void)
{
    for (uint32_t i = 0; i < MOVEMENT_CAPACITY + 3; ++i) {
        assert(movement_store_append(&log, (movement_record_t){.stamp = i, .flags = i % 4}) == ESP_OK);
    }
    const movement_record_t incoming[] = {{500, 0}, {600, MOVEMENT_CONTRACTION}, {700, 0}};
    assert(movement_store_import(&log, incoming, 1) == ESP_ERR_INVALID_SIZE);
    assert(!marker_present);
    assert(movement_store_undo(&log) == ESP_OK);
    assert(movement_store_undo(&log) == ESP_OK);

    uint32_t before = log.last_sequence;
    uint32_t oldest = before - log.count + 1;
    uint64_t oldest_value = flash_records[movement_slot(oldest)];
    writes_before_failure = 1;
    assert(movement_store_import(&log, incoming, 2) == ESP_FAIL);
    writes_before_failure = -1;
    assert(reboot() == ESP_OK && log.last_sequence == before && log.count == MOVEMENT_CAPACITY - 2);
    assert(flash_records[movement_slot(oldest)] == oldest_value);
    assert(movement_store_import(&log, incoming, 2) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == MOVEMENT_CAPACITY);
    movement_record_t last = movement_log_record(&log, 0);
    assert(last.stamp == incoming[1].stamp && last.flags == incoming[1].flags);
}

static void test_settings_persistence(void)
{
    const movement_settings_t defaults = MOVEMENT_SETTINGS_DEFAULT;
    movement_settings_t settings = {0};
    assert(movement_store_get_settings(&settings) == ESP_OK && !settings_present && !settings_v3_size);
    assert(settings.theme == defaults.theme && settings.volume == defaults.volume &&
           settings.brightness == defaults.brightness && !settings.record_guard_disabled);
    assert(!settings.hourly_reference && !settings.daily_reference);

    const unsigned entry_count = log.count;
    const uint32_t last_sequence = log.last_sequence;
    flash_settings = UINT32_C(0x01014f2a); // Version 1: dark, 79% volume, 42% brightness.
    settings_present = true;
    assert(reboot() == ESP_OK && log.count == entry_count && log.last_sequence == last_sequence);
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_DARK && settings.volume == 79 && settings.brightness == 42);
    assert(!settings.record_guard_disabled && !settings.hourly_reference && !settings.daily_reference);

    flash_settings = UINT32_C(0x00014f2a); // Unknown version.
    assert(movement_store_get_settings(&settings) == ESP_ERR_INVALID_STATE);
    assert(settings.theme == defaults.theme && settings.volume == defaults.volume &&
           settings.brightness == defaults.brightness && !settings.record_guard_disabled);

    flash_settings = UINT32_C(0x02815a2d); // Version 2: dark, 90% volume, 45% brightness, guard off.
    assert(reboot() == ESP_OK && log.count == entry_count);
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_DARK && settings.volume == 90 && settings.brightness == 45);
    assert(settings.record_guard_disabled && !settings.hourly_reference && !settings.daily_reference);

    movement_settings_t saved = {
        .theme = MOVEMENT_THEME_DARK, .brightness = MOVEMENT_BRIGHTNESS_MIN, .record_guard_disabled = true,
        .hourly_reference = 7, .daily_reference = MOVEMENT_REFERENCE_MAX,
    };
    assert(movement_store_set_settings(saved) == ESP_OK && settings_v3_size == sizeof(flash_settings_v3));
    assert(flash_settings == UINT32_C(0x02815a2d));
    assert(reboot() == ESP_OK && log.count == entry_count && log.last_sequence == last_sequence);
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_DARK && settings.volume == 0 &&
           settings.brightness == MOVEMENT_BRIGHTNESS_MIN && settings.record_guard_disabled);
    assert(settings.hourly_reference == saved.hourly_reference && settings.daily_reference == saved.daily_reference);
    uint32_t clock;
    assert(movement_store_get_clock(&clock) == ESP_OK && clock == 100);

    uint8_t original[sizeof(flash_settings_v3)];
    memcpy(original, flash_settings_v3, sizeof(original));
    assert(movement_store_set_settings((movement_settings_t){.volume = 101, .brightness = 65}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.theme = MOVEMENT_THEME_DARK, .volume = 60}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.theme = (movement_theme_t)2, .volume = 60, .brightness = 65}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.brightness = 65, .hourly_reference = MOVEMENT_REFERENCE_MAX + 1}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.brightness = 65, .daily_reference = MOVEMENT_REFERENCE_MAX + 1}) == ESP_ERR_INVALID_ARG);
    assert(!memcmp(flash_settings_v3, original, sizeof(original)));

    fail_settings_write = true;
    assert(movement_store_set_settings(defaults) == ESP_FAIL);
    assert(!memcmp(flash_settings_v3, original, sizeof(original)));
    fail_settings_write = false;

    --settings_v3_size;
    assert(reboot() == ESP_OK && log.count == entry_count);
    assert(movement_store_get_settings(&settings) == ESP_ERR_INVALID_STATE);
    assert(settings.theme == defaults.theme && settings.volume == defaults.volume &&
           settings.brightness == defaults.brightness && !settings.record_guard_disabled);
    assert(!settings.hourly_reference && !settings.daily_reference);
    assert(movement_store_set_settings((movement_settings_t){.volume = 100, .brightness = 100}) == ESP_OK);
    assert(reboot() == ESP_OK && movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_PINK && settings.volume == 100 && settings.brightness == 100);
    assert(!settings.record_guard_disabled && !settings.hourly_reference && !settings.daily_reference);
}

static void test_clear_records(void)
{
    const movement_settings_t saved = {
        .theme = MOVEMENT_THEME_DARK, .volume = 40, .brightness = 35, .record_guard_disabled = true,
        .hourly_reference = 4, .daily_reference = 30,
    };
    assert(movement_store_set_settings(saved) == ESP_OK);
    assert(log.count == MOVEMENT_CAPACITY && log.last_sequence > MOVEMENT_CAPACITY);
    uint32_t first = log.last_sequence - log.count + 1;
    uint32_t last = log.last_sequence;
    uint64_t first_record = flash_records[movement_slot(first)];
    uint64_t last_record = flash_records[movement_slot(last)];

    fail_write_clear_marker = true;
    assert(movement_store_clear(&log) == ESP_FAIL && !clear_marker_present);
    assert(reboot() == ESP_OK && log.count == MOVEMENT_CAPACITY && log.last_sequence == last);
    assert(flash_records[movement_slot(first)] == first_record && flash_records[movement_slot(last)] == last_record);
    fail_write_clear_marker = false;

    erases_before_failure = 3;
    assert(movement_store_clear(&log) == ESP_FAIL && clear_marker_present && !log.count);
    assert(!flash_records[movement_slot(first)] && flash_records[movement_slot(last)] == last_record);
    assert(reboot() == ESP_FAIL && clear_marker_present && !log.count);
    erases_before_failure = -1;
    assert(reboot() == ESP_OK && !clear_marker_present && !log.count && !log.last_sequence);
    for (unsigned slot = 0; slot < MOVEMENT_CAPACITY; ++slot) {
        assert(!flash_records[slot]);
    }

    assert(movement_store_append(&log, (movement_record_t){.stamp = 73}) == ESP_OK && log.last_sequence == 1);
    assert(movement_store_append(&log, (movement_record_t){.stamp = 74}) == ESP_OK);
    fail_erase_clear_marker = true;
    assert(movement_store_clear(&log) == ESP_FAIL && clear_marker_present && !log.count);
    assert(!flash_records[movement_slot(1)] && !flash_records[movement_slot(2)]);
    fail_erase_clear_marker = false;
    assert(reboot() == ESP_OK && !clear_marker_present && !log.count);

    fail_write_clear_marker = true;
    assert(movement_store_clear(&log) == ESP_OK && !clear_marker_present);
    fail_write_clear_marker = false;

    assert(movement_store_append(&log, (movement_record_t){.stamp = 87}) == ESP_OK && log.count == 1);
    const uint32_t invalid_marker[] = {UINT32_MAX, 2};
    memcpy(flash_clear_marker, invalid_marker, sizeof(invalid_marker));
    clear_marker_present = true;
    assert(reboot() == ESP_ERR_INVALID_STATE && flash_records[movement_slot(1)]);
    clear_marker_present = false;
    assert(reboot() == ESP_OK && log.count == 1);
    assert(movement_store_clear(&log) == ESP_OK && !clear_marker_present && !log.count);
    assert(reboot() == ESP_OK && !log.count);

    movement_settings_t settings;
    uint32_t clock;
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == saved.theme && settings.volume == saved.volume && settings.brightness == saved.brightness);
    assert(settings.record_guard_disabled);
    assert(settings.hourly_reference == saved.hourly_reference && settings.daily_reference == saved.daily_reference);
    assert(movement_store_get_clock(&clock) == ESP_OK && clock == 100);
    const movement_record_t imported[] = {{17, MOVEMENT_RECORD_STRONG}, {29, 0}};
    assert(movement_store_import(&log, imported, 2) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == 2 && log.last_sequence == 2);
}

static void test_typed_records_at_sequence_limit(void)
{
    memset(flash_records, 0, sizeof(flash_records));
    const uint32_t legacy_sequence = UINT32_MAX - 2;
    flash_records[movement_slot(legacy_sequence)] = (uint64_t)legacy_sequence << 32 | 20;
    assert(reboot() == ESP_OK && log.count == 1 && log.last_sequence == legacy_sequence);
    assert(!movement_log_record(&log, 0).flags);

    const movement_record_t mixed[] = {{0, MOVEMENT_CONTRACTION}, {20, MOVEMENT_RECORD_STRONG}};
    assert(movement_store_import(&log, mixed, 2) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == 3 && log.last_sequence == UINT32_MAX);
    for (unsigned i = 0; i < 2; ++i) {
        const movement_record_t restored = movement_log_record(&log, 1 - i);
        assert(restored.stamp == mixed[i].stamp && restored.flags == mixed[i].flags);
    }
    assert(movement_store_undo(&log) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == 2 && movement_log_record(&log, 0).stamp == 0);
}

int main(void)
{
    test_atomic_import();
    test_settings_persistence();
    test_wraparound_preserves_existing_slots();
    test_clear_records();
    test_typed_records_at_sequence_limit();
    puts("Movement storage settings, import, clear, interruption recovery and wraparound: PASS");
}
