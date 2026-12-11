#include "movement_store.h"
#include "movement_backup_store.h"
#include "movement_monitor_store.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/task.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static movement_log_t log, monitor;
static uint8_t td_bpm[MOVEMENT_CAPACITY];
static uint32_t td_flags[6];
static const char td_prefixes[] = "mphqie";
static uint32_t td_stage;
enum { MONITOR_BLOCK_COUNT = MOVEMENT_CAPACITY / 128, MONITOR_BLOCK_SIZE = 4 + 6 * 128 };
static uint8_t monitor_blocks[2][MONITOR_BLOCK_COUNT][MONITOR_BLOCK_SIZE];
static bool monitor_present[2][MONITOR_BLOCK_COUNT];
static uint32_t monitor_before;
static bool monitor_migrating, monitor_clearing, fail_monitor_block;
static uint8_t pending_copy[3 * sizeof(uint32_t)];
static bool copy_present;
static uint8_t pending_bundle[5 * sizeof(uint32_t) + MOVEMENT_CAPACITY / 8];
static bool bundle_present;
static int monitor_writes_before_failure = -1;
static const char *td_snapshot_key;
static uint8_t td_snapshot[32];
static size_t td_snapshot_size;
static bool td_partition_present, td_import_pending;
static movement_td_import_t td_import;
static uint32_t td_namespace_phase, yd_monitor_preference;
static uint32_t early_monitor[2 * MOVEMENT_LEGACY_HEART_CAPACITY];
static size_t early_monitor_size;
static uint64_t flash_records[MOVEMENT_CAPACITY];
static uint8_t flash_marker[8];
static bool marker_present;
static uint8_t flash_clear_marker[8];
static bool clear_marker_present, fail_write_clear_marker, fail_erase_clear_marker;
static uint32_t flash_clock;
static uint32_t flash_settings;
static uint8_t flash_settings_v3[8];
static size_t settings_v3_size;
static uint8_t flash_settings_v4_v5[10];
static bool settings_v4_present, settings_v5_present;
static uint8_t flash_settings_v6[12];
static size_t settings_v6_size;
static uint8_t flash_rewrite[12 + MOVEMENT_CAPACITY * sizeof(movement_record_t)];
static size_t rewrite_size;
static uint32_t review_through;
static bool settings_present, fail_settings_write;
static int writes_before_failure = -1;
static int erases_before_failure = -1;
static bool fail_erase_marker, fail_erase_record, fail_commit_after_marker, marker_erased;
static uint8_t staging_flash[0x40000];
static const esp_partition_t staging_partition = {.size = sizeof(staging_flash)};

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *name)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == 0x40 && !strcmp(name, "td_staging"));
    return &staging_partition;
}

esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *bytes, size_t size)
{
    assert(partition == &staging_partition && offset + size <= partition->size);
    memcpy(bytes, staging_flash + offset, size);
    return ESP_OK;
}

esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *bytes, size_t size)
{
    assert(partition == &staging_partition && offset + size <= partition->size);
    const uint8_t *data = bytes;
    for (size_t i = 0; i < size; ++i) {
        assert((staging_flash[offset + i] & data[i]) == data[i]);
        staging_flash[offset + i] = data[i];
    }
    return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size)
{
    assert(partition == &staging_partition && offset + size <= partition->size && !(offset % 4096) && !(size % 4096));
    memset(staging_flash + offset, 0xff, size);
    return ESP_OK;
}

esp_err_t esp_partition_mmap(const esp_partition_t *partition, size_t offset, size_t size, int mode,
                            const void **bytes, esp_partition_mmap_handle_t *handle)
{
    assert(partition == &staging_partition && offset + size <= partition->size && mode == ESP_PARTITION_MMAP_DATA);
    *bytes = staging_flash + offset;
    *handle = 1;
    return ESP_OK;
}

void esp_partition_munmap(esp_partition_mmap_handle_t handle)
{
    assert(handle == 1);
}

static struct mock_nvs_iterator {
    unsigned slot;
    int type;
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
    if (!strcmp(partition, "heart_data")) {
        return td_partition_present ? ESP_OK : ESP_ERR_NOT_FOUND;
    }
    assert(!strcmp(partition, "movement"));
    return ESP_OK;
}

esp_err_t nvs_open_from_partition(const char *partition, const char *name, int mode,
                                  nvs_handle_t *handle)
{
    if (!strcmp(partition, "heart_data")) {
        assert(td_partition_present);
        if (!strcmp(name, "td_recovery")) {
            *handle = 3;
            return ESP_OK;
        }
        assert(!strcmp(name, "heart_monitor"));
        *handle = 4;
        return ESP_OK;
    }
    assert(!strcmp(partition, "movement"));
    if (!strcmp(name, "heart_monitor")) {
        *handle = 2;
    } else {
        assert(!strcmp(name, "journal_v1") && mode == NVS_READWRITE);
        *handle = 1;
    }
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) { assert(handle >= 1 && handle <= 4); }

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

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *value)
{
    assert(handle == 1 && key[0] == 'a');
    unsigned sequence = (unsigned)strtoul(key + 1, NULL, 16);
    *value = sequence && sequence <= MOVEMENT_CAPACITY ? td_bpm[sequence - 1] : 0;
    return *value ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

static unsigned monitor_index(const char *key)
{
    assert(key[0] == 'b' && strlen(key) == 5);
    unsigned index = (unsigned)strtoul(key + 1, NULL, 16);
    assert(index < MONITOR_BLOCK_COUNT);
    return index;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value)
{
    if (handle == 4 && (!strcmp(key, "old_namespace") || !strcmp(key, "yd_movement"))) {
        *value = !strcmp(key, "old_namespace") ? td_namespace_phase : yd_monitor_preference;
        return *value ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
    if (handle == 2 || handle == 4) {
        if (!strcmp(key, "clear")) {
            *value = monitor_clearing;
            return monitor_clearing ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
        }
        assert(!strcmp(key, "migrate"));
        *value = monitor_before;
        return monitor_migrating ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
    assert(handle == 1);
    if (!strcmp(key, "td_packed")) {
        *value = td_stage;
        return td_stage ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
    if (strlen(key) == 9 && strchr(td_prefixes, key[0])) {
        unsigned group = (unsigned)strtoul(key + 1, NULL, 16);
        *value = group ? 0 : td_flags[strchr(td_prefixes, key[0]) - td_prefixes];
        return *value ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
    if (!strcmp(key, "save_movement")) {
        *value = review_through;
        return review_through ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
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
    if (handle == 4 && !strcmp(key, "yd_movement")) {
        yd_monitor_preference = value;
        return ESP_OK;
    }
    if (handle == 2 || handle == 4) {
        if (!strcmp(key, "clear")) {
            monitor_clearing = value != 0;
        } else {
            assert(!strcmp(key, "migrate"));
            monitor_migrating = true;
            monitor_before = value;
        }
        return ESP_OK;
    }
    assert(handle == 1);
    if (!strcmp(key, "td_packed")) {
        td_stage = value;
        return ESP_OK;
    }
    if (!strcmp(key, "save_movement")) {
        review_through = value;
        return ESP_OK;
    }
    assert(!strcmp(key, "clock"));
    flash_clock = value;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *size)
{
    if (handle == 3) {
        if (!strcmp(key, "backup_import") && td_import_pending) {
            assert(!data || *size >= sizeof(td_import));
            *size = sizeof(td_import);
            if (data) {
                memcpy(data, &td_import, sizeof(td_import));
            }
            return ESP_OK;
        }
        if (!strcmp(key, "clear_heart") && td_snapshot_key && !strcmp(td_snapshot_key, "td_clear_heart")) {
            if (data) {
                assert(*size >= td_snapshot_size);
                memcpy(data, td_snapshot, td_snapshot_size);
            }
            *size = td_snapshot_size;
            return ESP_OK;
        }
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (handle == 2 || handle == 4) {
        if (!strcmp(key, "pending_bundle")) {
            if (!bundle_present) {
                return ESP_ERR_NVS_NOT_FOUND;
            }
            assert(*size == sizeof(pending_bundle));
            memcpy(data, pending_bundle, *size);
            return ESP_OK;
        }
        if (!strcmp(key, "pending_copy")) {
            if (!copy_present) {
                return ESP_ERR_NVS_NOT_FOUND;
            }
            assert(*size == sizeof(pending_copy));
            memcpy(data, pending_copy, *size);
            return ESP_OK;
        }
        unsigned index = monitor_index(key);
        if (!monitor_present[handle == 4][index]) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        assert(*size == MONITOR_BLOCK_SIZE);
        memcpy(data, monitor_blocks[handle == 4][index], *size);
        return ESP_OK;
    }
    assert(handle == 1);
    if (!strcmp(key, "pending_clear2") || !strcmp(key, "pending_delauto") || !strcmp(key, "clear_heart") ||
        !strcmp(key, "pending_delone2") || !strcmp(key, "pending_delone")) {
        if (!td_snapshot_key || strcmp(key, td_snapshot_key)) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        if (data) {
            assert(*size >= td_snapshot_size);
            memcpy(data, td_snapshot, td_snapshot_size);
        }
        *size = td_snapshot_size;
        return ESP_OK;
    }
    if (!strcmp(key, "heart_v1")) {
        if (!early_monitor_size) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        assert(*size >= early_monitor_size);
        *size = early_monitor_size;
        memcpy(data, early_monitor, *size);
        return ESP_OK;
    }
    if (!strcmp(key, "pending_rewrite")) {
        if (!rewrite_size) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        if (data) {
            assert(*size >= rewrite_size);
            memcpy(data, flash_rewrite, rewrite_size);
        }
        *size = rewrite_size;
        return ESP_OK;
    }
    if (!strcmp(key, "settings_v6")) {
        assert(*size == sizeof(flash_settings_v6));
        if (!settings_v6_size) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        *size = settings_v6_size;
        memcpy(data, flash_settings_v6, *size);
        return ESP_OK;
    }
    if (!strcmp(key, "settings_v3")) {
        assert(*size == sizeof(flash_settings_v3));
        if (!settings_v3_size) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        *size = settings_v3_size;
        memcpy(data, flash_settings_v3, *size);
        return ESP_OK;
    }
    if (!strcmp(key, "settings_v4") || !strcmp(key, "settings_v5")) {
        bool present = !strcmp(key, "settings_v4") ? settings_v4_present : settings_v5_present;
        if (!present) {
            return ESP_ERR_NVS_NOT_FOUND;
        }
        assert(*size == sizeof(flash_settings_v4_v5));
        memcpy(data, flash_settings_v4_v5, *size);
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
    if (handle == 2 || handle == 4) {
        if (!strcmp(key, "pending_bundle")) {
            assert(size == sizeof(pending_bundle));
            memcpy(pending_bundle, data, size);
            bundle_present = true;
            return ESP_OK;
        }
        if (!strcmp(key, "pending_copy")) {
            assert(size == sizeof(pending_copy));
            memcpy(pending_copy, data, size);
            copy_present = true;
            return ESP_OK;
        }
        if (fail_monitor_block || monitor_writes_before_failure == 0) {
            return ESP_FAIL;
        }
        if (monitor_writes_before_failure > 0) {
            --monitor_writes_before_failure;
        }
        unsigned index = monitor_index(key);
        assert(size == MONITOR_BLOCK_SIZE);
        memcpy(monitor_blocks[handle == 4][index], data, size);
        monitor_present[handle == 4][index] = true;
        return ESP_OK;
    }
    assert(handle == 1);
    if (!strcmp(key, "pending_rewrite")) {
        assert(size <= sizeof(flash_rewrite));
        memcpy(flash_rewrite, data, size);
        rewrite_size = size;
        return ESP_OK;
    }
    if (!strcmp(key, "settings_v6")) {
        assert(size == sizeof(flash_settings_v6));
        if (fail_settings_write) {
            return ESP_FAIL;
        }
        memcpy(flash_settings_v6, data, size);
        settings_v6_size = size;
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
    if (handle == 3) {
        if (!strcmp(key, "backup_import") && td_import_pending) {
            td_import_pending = false;
            return ESP_OK;
        }
        if (!strcmp(key, "clear_heart") && td_snapshot_key && !strcmp(td_snapshot_key, "td_clear_heart")) {
            td_snapshot_key = NULL;
            td_snapshot_size = 0;
            return ESP_OK;
        }
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (handle == 2 || handle == 4) {
        if (!strcmp(key, "pending_bundle")) {
            bundle_present = false;
        } else if (!strcmp(key, "pending_copy")) {
            copy_present = false;
        } else if (!strcmp(key, "migrate")) {
            monitor_migrating = false;
        } else if (!strcmp(key, "clear")) {
            monitor_clearing = false;
        } else {
            monitor_present[handle == 4][monitor_index(key)] = false;
        }
        return ESP_OK;
    }
    assert(handle == 1);
    if (td_snapshot_key && !strcmp(key, td_snapshot_key)) {
        td_snapshot_key = NULL;
        td_snapshot_size = 0;
        return ESP_OK;
    }
    if (strlen(key) == 9 && key[0] == 'a') {
        unsigned sequence = (unsigned)strtoul(key + 1, NULL, 16);
        assert(sequence && sequence <= MOVEMENT_CAPACITY);
        td_bpm[sequence - 1] = 0;
        return ESP_OK;
    }
    if (strlen(key) == 9 && strchr(td_prefixes, key[0])) {
        td_flags[strchr(td_prefixes, key[0]) - td_prefixes] = 0;
        return ESP_OK;
    }
    if (!strcmp(key, "heart_v1")) {
        early_monitor_size = 0;
        return ESP_OK;
    }
    if (!strcmp(key, "pending_rewrite")) {
        assert(rewrite_size);
        rewrite_size = 0;
        return ESP_OK;
    }
    if (!strcmp(key, "save_movement")) {
        assert(review_through);
        review_through = 0;
        return ESP_OK;
    }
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
    assert(handle >= 1 && handle <= 4);
    return handle == 1 && fail_commit_after_marker && marker_erased ? ESP_FAIL : ESP_OK;
}

static esp_err_t iterate_from(unsigned first, int type, nvs_iterator_t *iterator)
{
    unsigned limit = type == NVS_TYPE_U32 ? sizeof(td_flags) / sizeof(*td_flags) : MOVEMENT_CAPACITY;
    for (unsigned slot = first; slot < limit; ++slot) {
        bool present = type == NVS_TYPE_U64 ? flash_records[slot] != 0 :
                       type == NVS_TYPE_U8 ? td_bpm[slot] != 0 : td_flags[slot] != 0;
        if (present) {
            iterator_storage = (struct mock_nvs_iterator){.slot = slot, .type = type};
            *iterator = &iterator_storage;
            return ESP_OK;
        }
    }
    *iterator = NULL;
    return ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_entry_find_in_handle(nvs_handle_t handle, int type, nvs_iterator_t *iterator)
{
    if (handle == 2 && type == NVS_TYPE_ANY) {
        for (unsigned i = 0; i < MONITOR_BLOCK_COUNT; ++i) {
            if (monitor_present[0][i]) {
                *iterator = &iterator_storage;
                return ESP_OK;
            }
        }
        *iterator = NULL;
        return ESP_ERR_NVS_NOT_FOUND;
    }
    assert(handle == 1);
    return iterate_from(0, type, iterator);
}

esp_err_t nvs_entry_next(nvs_iterator_t *iterator)
{
    return iterate_from((*iterator)->slot + 1, (*iterator)->type, iterator);
}

esp_err_t nvs_entry_info(nvs_iterator_t iterator, nvs_entry_info_t *entry)
{
    if (iterator->type == NVS_TYPE_U64) {
        snprintf(entry->key, sizeof(entry->key), "f%03x", iterator->slot);
    } else if (iterator->type == NVS_TYPE_U8) {
        snprintf(entry->key, sizeof(entry->key), "a%08x", iterator->slot + 1);
    } else {
        snprintf(entry->key, sizeof(entry->key), "%c00000000", td_prefixes[iterator->slot]);
    }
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

    const uint8_t yunji_v3[] = {5, 0, 42, 0, MOVEMENT_THEME_PINK, 64, 52, 0x80};
    memcpy(flash_settings_v3, yunji_v3, sizeof(yunji_v3));
    settings_v3_size = sizeof(yunji_v3);
    assert(movement_store_get_settings(&settings) == ESP_OK && settings.record_guard_disabled);
    assert(settings.volume == 64 && settings.brightness == 52);
    assert(settings.hourly_reference == 5 && settings.daily_reference == 42);
    assert(settings.heart_analysis_rate == defaults.heart_analysis_rate);
    assert(settings.heart_min_coverage_seconds == defaults.heart_min_coverage_seconds);

    const uint8_t td_v4[] = {6, 0, 30, 0, MOVEMENT_THEME_DARK, 70, 45, 0x80, 134, 0};
    memcpy(flash_settings_v4_v5, td_v4, sizeof(td_v4));
    settings_v4_present = true;
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_DARK && settings.hourly_reference == 6 && settings.daily_reference == 30);
    assert(settings.heart_movement_min_bpm == 134 && settings.record_guard_disabled);
    assert(settings.heart_analysis_rate == defaults.heart_analysis_rate);
    assert(settings.heart_min_coverage_seconds == defaults.heart_min_coverage_seconds);
    settings_v4_present = false;

    flash_settings_v4_v5[9] = 4;
    settings_v5_present = true;
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.heart_movement_min_bpm == 134 && settings.heart_analysis_rate == 4);
    assert(settings.heart_min_coverage_seconds == defaults.heart_min_coverage_seconds);
    settings_v5_present = false;

    movement_settings_t saved = {
        .theme = MOVEMENT_THEME_DARK, .brightness = MOVEMENT_BRIGHTNESS_MIN, .record_guard_disabled = true,
        .hourly_reference = 7, .daily_reference = MOVEMENT_REFERENCE_MAX,
        .heart_analysis_rate = 5, .heart_movement_min_bpm = 135, .heart_min_coverage_seconds = 33,
    };
    assert(movement_store_set_settings(saved) == ESP_OK && settings_v6_size == sizeof(flash_settings_v6));
    assert(!memcmp(flash_settings_v3, yunji_v3, sizeof(yunji_v3)));
    assert(flash_settings == UINT32_C(0x02815a2d));
    assert(reboot() == ESP_OK && log.count == entry_count && log.last_sequence == last_sequence);
    assert(movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_DARK && settings.volume == 0 &&
           settings.brightness == MOVEMENT_BRIGHTNESS_MIN && settings.record_guard_disabled);
    assert(settings.hourly_reference == saved.hourly_reference && settings.daily_reference == saved.daily_reference);
    assert(settings.heart_analysis_rate == 5 && settings.heart_movement_min_bpm == 135 &&
           settings.heart_min_coverage_seconds == 33);
    uint32_t clock;
    assert(movement_store_get_clock(&clock) == ESP_OK && clock == 100);

    uint8_t original[sizeof(flash_settings_v6)];
    memcpy(original, flash_settings_v6, sizeof(original));
    assert(movement_store_set_settings((movement_settings_t){.volume = 101, .brightness = 65}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.theme = MOVEMENT_THEME_DARK, .volume = 60}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.theme = (movement_theme_t)2, .volume = 60, .brightness = 65}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.brightness = 65, .hourly_reference = MOVEMENT_REFERENCE_MAX + 1}) == ESP_ERR_INVALID_ARG);
    assert(movement_store_set_settings((movement_settings_t){.brightness = 65, .daily_reference = MOVEMENT_REFERENCE_MAX + 1}) == ESP_ERR_INVALID_ARG);
    movement_settings_t invalid = saved;
    invalid.heart_analysis_rate = MOVEMENT_HEART_ANALYSIS_RATE_MAX + 1;
    assert(movement_store_set_settings(invalid) == ESP_ERR_INVALID_ARG);
    assert(!memcmp(flash_settings_v6, original, sizeof(original)));

    fail_settings_write = true;
    assert(movement_store_set_settings(defaults) == ESP_FAIL);
    assert(!memcmp(flash_settings_v6, original, sizeof(original)));
    fail_settings_write = false;

    --settings_v6_size;
    assert(reboot() == ESP_OK && log.count == entry_count);
    assert(movement_store_get_settings(&settings) == ESP_ERR_INVALID_STATE);
    assert(settings.theme == defaults.theme && settings.volume == defaults.volume &&
           settings.brightness == defaults.brightness && !settings.record_guard_disabled);
    assert(!settings.hourly_reference && !settings.daily_reference);
    settings.volume = settings.brightness = 100;
    assert(movement_store_set_settings(settings) == ESP_OK);
    assert(reboot() == ESP_OK && movement_store_get_settings(&settings) == ESP_OK);
    assert(settings.theme == MOVEMENT_THEME_PINK && settings.volume == 100 && settings.brightness == 100);
    assert(!settings.record_guard_disabled && !settings.hourly_reference && !settings.daily_reference);
}

static void test_clear_records(void)
{
    const movement_settings_t saved = {
        .theme = MOVEMENT_THEME_DARK, .volume = 40, .brightness = 35, .record_guard_disabled = true,
        .hourly_reference = 4, .daily_reference = 30,
        .heart_analysis_rate = 2, .heart_min_coverage_seconds = 10,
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

    movement_record_t timed = movement_record_with_duration(22, MOVEMENT_CONTRACTION, 60);
    assert(movement_store_import(&log, &timed, 1) == ESP_ERR_INVALID_SIZE && !marker_present);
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

static void reset_journals(void)
{
    memset(flash_records, 0, sizeof(flash_records));
    memset(monitor_present, 0, sizeof(monitor_present));
    memset(td_bpm, 0, sizeof(td_bpm));
    memset(td_flags, 0, sizeof(td_flags));
    td_stage = 0;
    td_namespace_phase = yd_monitor_preference = 0;
    td_partition_present = td_import_pending = false;
    assert(!copy_present && !bundle_present && !monitor_migrating && !monitor_clearing && !td_snapshot_key);
}

static esp_err_t reboot_both(void)
{
    esp_err_t error = reboot();
    return error == ESP_OK ? movement_monitor_store_open(&monitor, &log) : error;
}

static void test_timed_record_persistence(void)
{
    reset_journals();
    uint32_t before = MOVEMENT_CAPACITY - 1;
    flash_records[movement_slot(before)] = (uint64_t)before << 32 | 8;
    assert(reboot() == ESP_OK && log.last_sequence == before);
    assert(movement_store_append(&log, movement_record_with_duration(10, MOVEMENT_FETAL, 0)) == ESP_OK);
    assert(movement_store_append(&log, movement_record_with_duration(11, MOVEMENT_CONTRACTION, 5000)) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == 3 && log.last_sequence == before + 2);
    movement_record_t instant = movement_log_record(&log, 1);
    assert(instant.stamp == 10 && movement_record_duration(instant) == 0);
    assert(movement_record_duration(movement_log_record(&log, 2)) == MOVEMENT_DURATION_UNKNOWN);
    assert(movement_store_update_time(&log, before + 2, 17) == ESP_OK);
    assert(movement_store_delete(&log, before + 1) == ESP_OK);
    assert(reboot() == ESP_OK && log.count == 2 && log.last_sequence == before + 1);
    movement_record_t timed = movement_log_record(&log, 0);
    assert(timed.stamp == 17 && movement_record_kind(timed) == MOVEMENT_CONTRACTION);
    assert(movement_record_duration(timed) == 5000);
}

static void test_copy_edit_delete_and_clear_monitor(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    movement_record_t pending = movement_record_with_heart(60, (movement_heart_record_t){
        .automatic_bpm = 154, .suspected_movement = true, .heart_quality = MOVEMENT_HEART_QUALITY_ESTIMATED,
    });
    movement_record_t sample = movement_record_with_heart(120, (movement_heart_record_t){
        .automatic_bpm = 142, .heart_quality = MOVEMENT_HEART_QUALITY_MEASURED,
    });
    assert(movement_store_append(&log, (movement_record_t){15, MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG}) == ESP_OK);
    assert(movement_monitor_store_append(&monitor, pending) == ESP_OK);
    assert(movement_monitor_store_append(&monitor, sample) == ESP_OK);
    assert(log.count == 1 && monitor.count == 2);

    writes_before_failure = 0;
    assert(movement_monitor_store_save_movements(&monitor, &log, 2) == ESP_FAIL && copy_present);
    writes_before_failure = -1;
    assert(reboot_both() == ESP_OK && !copy_present && log.count == 1);
    assert(!movement_record_heart(movement_log_record(&monitor, 1)).movement_saved);

    fail_monitor_block = true;
    assert(movement_monitor_store_save_movements(&monitor, &log, 2) == ESP_FAIL && copy_present);
    fail_monitor_block = false;
    assert(reboot_both() == ESP_OK && !copy_present);
    assert(log.count == 2 && monitor.count == 2);
    assert(movement_record_heart(movement_log_record(&monitor, 1)).movement_saved);
    uint32_t copy = log.last_sequence;
    assert(movement_record_heart(movement_log_record(&log, 0)).detail_only);
    assert(movement_store_update_time(&log, copy, MOVEMENT_DAY + 74) == ESP_OK);
    assert(reboot_both() == ESP_OK);
    assert(movement_log_record(&log, 0).stamp == MOVEMENT_DAY + 74);
    assert(movement_log_record(&monitor, 1).stamp == 60);
    assert(movement_record_heart(movement_log_record(&monitor, 1)).automatic_bpm == 154);

    assert(movement_store_append(&log, (movement_record_t){80, 0}) == ESP_OK);
    erases_before_failure = 0;
    assert(movement_store_delete(&log, copy) == ESP_FAIL && rewrite_size);
    erases_before_failure = -1;
    assert(reboot_both() == ESP_OK && !rewrite_size && log.count == 2);
    assert(movement_log_record(&log, 0).stamp == 80);
    assert(movement_log_record(&monitor, 1).stamp == 60);
    assert(movement_monitor_store_save_movements(&monitor, &log, 2) == ESP_OK && log.count == 2);

    assert(movement_monitor_store_append(&monitor, pending) == ESP_OK);
    assert(movement_monitor_store_save_movements(&monitor, &log, 3) == ESP_OK && log.count == 3);
    assert(movement_monitor_store_clear(&monitor) == ESP_OK);
    assert(reboot_both() == ESP_OK && !monitor.count && log.count == 3);
    assert(movement_record_heart(movement_log_record(&log, 0)).automatic_bpm == 154);
    assert(movement_log_record(&log, 2).flags == (MOVEMENT_CONTRACTION | MOVEMENT_RECORD_STRONG));
}

static void test_migrate_td_keys_and_yunji_mixed_records(void)
{
    reset_journals();
    // TD used a timestamp plus the U8 BPM and packed U32 review flags.
    flash_records[0] = (UINT64_C(1) << 32) | 17;
    flash_records[1] = (UINT64_C(2) << 32) | 60;
    flash_records[2] = (UINT64_C(3) << 32) | 120;
    td_bpm[1] = 154;
    td_bpm[2] = MOVEMENT_RECORD_NO_SIGNAL_DATA;
    td_flags[0] = td_flags[1] = td_flags[5] = UINT32_C(1) << 1;
    const uint32_t early[] = {27, 144};
    memcpy(early_monitor, early, sizeof(early));
    early_monitor_size = sizeof(early);

    // Suspend legacy normalization after only one timestamp has been tagged.
    writes_before_failure = 1;
    assert(reboot_both() == ESP_FAIL && !td_stage);
    writes_before_failure = -1;
    assert(reboot_both() == ESP_OK && td_stage == 2 && !td_bpm[1] && !td_bpm[2]);
    assert(log.count == 2 && monitor.count == 3 && !early_monitor_size);
    movement_record_t original = movement_log_record(&monitor, 1);
    movement_heart_record_t heart = movement_record_heart(original);
    assert(original.stamp == 60 && heart.automatic_bpm == 154 && heart.movement_saved);
    assert(heart.heart_quality == MOVEMENT_HEART_QUALITY_ESTIMATED);
    assert(movement_record_heart(movement_log_record(&log, 0)).detail_only);
    assert(movement_home_stats(&log, 120).today[MOVEMENT_FETAL] == 1);

    movement_record_t yunji = movement_record_with_heart(180, (movement_heart_record_t){
        .automatic_bpm = 143, .heart_quality = MOVEMENT_HEART_QUALITY_INFERRED,
    });
    assert(movement_store_append(&log, yunji) == ESP_OK);
    fail_monitor_block = true;
    assert(reboot_both() == ESP_FAIL);
    fail_monitor_block = false;
    assert(reboot_both() == ESP_OK && log.count == 2 && monitor.count == 4);
    assert(reboot_both() == ESP_OK && log.count == 2 && monitor.count == 4);
    assert(movement_log_record(&monitor, 0).stamp == 180);
}

static void test_monitor_ring_does_not_replace_details(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    assert(movement_store_append(&log, (movement_record_t){45, MOVEMENT_RECORD_STRONG}) == ESP_OK);
    static movement_record_t entries[MOVEMENT_CAPACITY];
    for (unsigned i = 0; i < MOVEMENT_CAPACITY; ++i) {
        entries[i] = movement_record_from_data(i, MOVEMENT_RECORD_NO_SIGNAL_DATA);
    }
    assert(movement_monitor_store_import(&monitor, entries, MOVEMENT_CAPACITY) == ESP_OK);
    assert(movement_monitor_store_append(&monitor, entries[0]) == ESP_OK);
    assert(reboot_both() == ESP_OK && monitor.count == MOVEMENT_CAPACITY);
    assert(monitor.last_sequence == MOVEMENT_CAPACITY + 1 && movement_log_record(&monitor, monitor.count - 1).stamp == 1);
    assert(log.count == 1 && movement_log_record(&log, 0).flags == MOVEMENT_RECORD_STRONG);
}

static void test_td_replays_interrupted_delete_and_clear(void)
{
    reset_journals();
    flash_records[0] = (UINT64_C(1) << 32) | 10;
    // TD copied the last entry over the deleted entry before losing power.
    flash_records[1] = (UINT64_C(2) << 32) | 30;
    flash_records[2] = (UINT64_C(3) << 32) | 30;
    td_bpm[1] = 154;
    const uint32_t deletion[] = {2, 3, 30};
    memcpy(td_snapshot, deletion, sizeof(deletion));
    td_snapshot[sizeof(deletion)] = 0;
    td_snapshot[sizeof(deletion) + 1] = 0x40;
    td_snapshot_size = sizeof(deletion) + 2;
    td_snapshot_key = "pending_delone2";
    assert(reboot_both() == ESP_ERR_INVALID_STATE && td_snapshot_key && td_bpm[1] == 154);

    td_snapshot[sizeof(deletion) + 1] = 0;
    erases_before_failure = 0;
    assert(reboot_both() == ESP_FAIL && td_snapshot_key);
    erases_before_failure = -1;
    assert(reboot_both() == ESP_OK && !td_snapshot_key);
    assert(log.count == 2 && !monitor.count);
    assert(movement_log_record(&log, 0).stamp == 30 && !movement_log_record(&log, 0).flags);

    reset_journals();
    flash_records[1] = (UINT64_C(2) << 32) | 60;
    early_monitor[0] = 27;
    early_monitor[1] = 144;
    early_monitor_size = 2 * sizeof(uint32_t);
    const uint32_t clear[] = {1, 2};
    memcpy(td_snapshot, clear, sizeof(clear));
    td_snapshot_size = sizeof(clear);
    td_snapshot_key = "pending_clear2";
    assert(reboot_both() == ESP_OK && !td_snapshot_key && !early_monitor_size);
    assert(!log.count && !monitor.count);
}

static void test_td_staging_blocks_writes(void)
{
    reset_journals();
    flash_records[0] = (UINT64_C(1) << 32) | 36;
    td_bpm[0] = 154;
    td_partition_present = td_import_pending = true;
    td_import = (movement_td_import_t){0};
    assert(reboot() == ESP_ERR_INVALID_STATE);
    assert(flash_records[0] == ((UINT64_C(1) << 32) | 36));
    assert(td_bpm[0] == 154 && td_stage == 0);
    td_partition_present = td_import_pending = false;
}

static void test_recovers_td_partition_imports(void)
{
    reset_journals();
    td_partition_present = true;
    td_namespace_phase = 2;
    assert(reboot_both() == ESP_OK);
    movement_record_t heart = movement_record_with_heart(40, (movement_heart_record_t){.automatic_bpm = 154});
    assert(movement_monitor_store_append(&monitor, heart) == ESP_OK);
    heart.stamp = 41;
    assert(movement_monitor_store_append(&monitor, heart) == ESP_OK);
    flash_records[0] = (UINT64_C(1) << 32) | 12;
    flash_records[1] = (UINT64_C(2) << 32) | 13;
    td_import_pending = true;
    td_import = (movement_td_import_t){MOVEMENT_TD_IMPORT_PREPARED, 1, 2, 1, 2};
    fail_monitor_block = true;
    assert(reboot_both() == ESP_FAIL && td_import_pending && log.count == 1);
    fail_monitor_block = false;
    assert(reboot_both() == ESP_OK && !td_import_pending);
    assert(log.count == 1 && monitor.count == 1 && movement_log_record(&monitor, 0).stamp == 40);

    flash_records[1] = (UINT64_C(2) << 32) | 14;
    assert(movement_monitor_store_append(&monitor, heart) == ESP_OK);
    td_import_pending = true;
    td_import = (movement_td_import_t){MOVEMENT_TD_IMPORT_COMMITTED, 1, 1, 1, 1};
    assert(reboot_both() == ESP_OK && !td_import_pending && log.count == 2 && monitor.count == 2);
}

static void test_td_clear_replays_and_legacy_monitor_stays_selected(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    movement_record_t heart = movement_record_with_heart(40, (movement_heart_record_t){.automatic_bpm = 154});
    assert(movement_monitor_store_append(&monitor, heart) == ESP_OK);
    td_partition_present = true;
    flash_records[0] = (UINT64_C(1) << 32) | 12;
    flash_records[1] = (UINT64_C(2) << 32) | 13;
    const uint32_t snapshot[] = {1, 2, 12};
    memcpy(td_snapshot, snapshot, sizeof(snapshot));
    td_snapshot[sizeof(snapshot)] = 0;
    td_snapshot_size = sizeof(snapshot) + 1;
    td_snapshot_key = "td_clear_heart";
    assert(reboot_both() == ESP_OK && !td_snapshot_key && yd_monitor_preference == 1);
    assert(log.count == 1 && monitor.count == 1);
    assert(movement_monitor_store_clear(&monitor) == ESP_OK);
    assert(reboot_both() == ESP_OK && !monitor.count && yd_monitor_preference == 1);
}

static bool upload_chunk(void *context, const uint8_t *data, size_t size)
{
    size_t *offset = context;
    assert(movement_backup_stage_write(*offset, data, size) == ESP_OK);
    *offset += size;
    return true;
}

static void test_flash_stage_import(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    movement_record_t pending = movement_record_with_heart(50, (movement_heart_record_t){
        .automatic_bpm = 154, .suspected_movement = true,
    });
    assert(movement_monitor_store_append(&monitor, pending) == ESP_OK);
    static movement_log_t source, source_monitor;
    movement_heart_record_t reviewed = movement_record_heart(pending);
    reviewed.movement_saved = true;
    movement_record_t confirmed = movement_record_with_heart(pending.stamp, reviewed);
    assert(movement_log_append(&source, movement_record_with_duration(20, MOVEMENT_CONTRACTION, 62)));
    assert(movement_log_append(&source, movement_record_as_detail(confirmed)));
    assert(movement_log_append(&source_monitor, confirmed));
    assert(movement_log_append(&source_monitor, pending));

    size_t size = MOVEMENT_BACKUP_HEADER_SIZE + (source.count + source_monitor.count) * sizeof(movement_record_t);
    size_t sent = 0;
    assert(movement_backup_stage_begin(size) == ESP_OK);
    assert(movement_backup_stream(&source, &source_monitor, MOVEMENT_BACKUP_YUNJI, upload_chunk, &sent) && sent == size);
    movement_backup_plan_t plan;
    assert(movement_backup_stage_prepare(size, &log, &monitor, &plan) == ESP_OK);
    assert(plan.details == 2 && plan.monitor == 1 && plan.reviews.count == 1);
    assert(!log.count && monitor.count == 1);
    fail_monitor_block = true;
    assert(movement_backup_stage_apply(&log, &monitor, &plan) == ESP_FAIL && bundle_present && !log.count);
    fail_monitor_block = false;
    assert(reboot_both() == ESP_OK && !bundle_present && !log.count && monitor.count == 1);
    assert(movement_backup_stage_apply(&log, &monitor, &plan) == ESP_OK);
    assert(reboot_both() == ESP_OK && log.count == 2 && monitor.count == 2);
    assert(movement_record_duration(movement_log_record(&log, 1)) == 62);
    assert(movement_record_heart(movement_log_record(&monitor, 1)).movement_saved);
    assert(!movement_record_heart(movement_log_record(&monitor, 0)).movement_saved);
    assert(movement_backup_stage_prepare(size, &log, &monitor, &plan) == ESP_OK);
    assert(!plan.details && !plan.monitor && !plan.reviews.count);
}

static void test_flash_stage_td_projection(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    assert(movement_store_append(&log, movement_record_with_duration(20, MOVEMENT_FETAL, 62)) == ESP_OK);
    assert(movement_store_append(&log, movement_record_with_duration(20, MOVEMENT_FETAL, 41)) == ESP_OK);

    size_t size = MOVEMENT_BACKUP_HEADER_SIZE + 2 * sizeof(uint32_t);
    size_t sent = 0;
    assert(movement_backup_stage_begin(size) == ESP_OK);
    assert(movement_backup_stream(&log, &monitor, MOVEMENT_BACKUP_TD, upload_chunk, &sent) && sent == size);
    movement_backup_plan_t plan;
    assert(movement_backup_stage_prepare(size, &log, &monitor, &plan) == ESP_OK);
    assert(plan.details == 0 && log.count == 2);

    assert(movement_store_undo(&log) == ESP_OK);
    assert(movement_backup_stage_prepare(size, &log, &monitor, &plan) == ESP_OK);
    assert(plan.details == 1);
    assert(movement_backup_stage_apply(&log, &monitor, &plan) == ESP_OK);
    assert(reboot_both() == ESP_OK && log.count == 2);
    assert(movement_record_duration(movement_log_record(&log, 1)) == 62);
    assert(movement_record_duration(movement_log_record(&log, 0)) == MOVEMENT_DURATION_UNKNOWN);
    assert(movement_backup_stage_prepare(size, &log, &monitor, &plan) == ESP_OK && !plan.details);
}

static void test_bundle_rolls_back_both_journals(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    assert(movement_store_append(&log, (movement_record_t){36, MOVEMENT_CONTRACTION}) == ESP_OK);
    movement_record_t invalid = movement_record_from_data(10, MOVEMENT_RECORD_NO_SIGNAL_DATA);
    for (unsigned i = 0; i < 127; ++i) {
        assert(movement_monitor_store_append(&monitor, invalid) == ESP_OK);
    }
    movement_record_t added_details[] = {{37, 0}, {38, MOVEMENT_RECORD_STRONG}};
    movement_record_t added_monitor[] = {invalid, invalid};
    movement_backup_bundle_t bundle = {
        .details = added_details, .detail_count = 2,
        .monitor = added_monitor, .monitor_count = 2,
    };
    movement_backup_reviews_t reviews = {0};
    monitor_writes_before_failure = 1;
    assert(movement_monitor_store_import_bundle(&monitor, &log, &bundle, &reviews) == ESP_FAIL);
    assert(bundle_present && log.count == 1 && monitor.count == 127);
    assert(flash_records[1] && flash_records[2]);

    monitor_writes_before_failure = -1;
    erases_before_failure = 1;
    assert(reboot_both() == ESP_FAIL && bundle_present);
    erases_before_failure = -1;
    assert(reboot_both() == ESP_OK && !bundle_present);
    assert(log.count == 1 && monitor.count == 127 && monitor.last_sequence == 127);
    assert(movement_monitor_store_import_bundle(&monitor, &log, &bundle, &reviews) == ESP_OK);
    assert(reboot_both() == ESP_OK && log.count == 3 && monitor.count == 129 && !bundle_present);
}

static void test_bundle_replays_review_without_copying_twice(void)
{
    reset_journals();
    assert(reboot_both() == ESP_OK);
    movement_heart_record_t heart = {.automatic_bpm = 154, .suspected_movement = true};
    assert(movement_monitor_store_append(&monitor, movement_record_with_heart(60, heart)) == ESP_OK);
    heart.movement_saved = true;
    movement_record_t reviewed = movement_record_with_heart(60, heart);
    movement_record_t copy = movement_record_as_detail(reviewed);
    movement_backup_bundle_t bundle = {.details = &copy, .detail_count = 1};
    movement_backup_reviews_t reviews;
    assert(movement_backup_missing_monitor(&monitor, &reviewed, 1, &bundle.monitor_count, &reviews) ==
           MOVEMENT_BACKUP_MERGE_OK);
    assert(!bundle.monitor_count && reviews.count == 1 && reviews.slots[0] == 1);
    fail_monitor_block = true;
    assert(movement_monitor_store_import_bundle(&monitor, &log, &bundle, &reviews) == ESP_FAIL);
    assert(bundle_present && log.count == 1);
    fail_monitor_block = false;
    assert(reboot_both() == ESP_OK && !bundle_present);
    assert(movement_record_heart(movement_log_record(&monitor, 0)).movement_saved);
    assert(movement_monitor_store_save_movements(&monitor, &log, monitor.last_sequence) == ESP_OK);
    assert(log.count == 1 && monitor.count == 1);
}

int main(void)
{
    test_atomic_import();
    test_settings_persistence();
    test_wraparound_preserves_existing_slots();
    test_clear_records();
    test_typed_records_at_sequence_limit();
    test_timed_record_persistence();
    test_copy_edit_delete_and_clear_monitor();
    test_migrate_td_keys_and_yunji_mixed_records();
    test_monitor_ring_does_not_replace_details();
    test_td_replays_interrupted_delete_and_clear();
    test_td_staging_blocks_writes();
    test_recovers_td_partition_imports();
    test_td_clear_replays_and_legacy_monitor_stays_selected();
    test_flash_stage_import();
    test_flash_stage_td_projection();
    test_bundle_rolls_back_both_journals();
    test_bundle_replays_review_without_copying_twice();
    puts("Movement storage settings, import, clear, interruption recovery and wraparound: PASS");
}
