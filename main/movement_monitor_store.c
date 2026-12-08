#include "movement_monitor_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "movement_backup.h"
#include "movement_heart.h"
#include "movement_store.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#define MONITOR_NAMESPACE "heart_monitor"
#define CLEAR_KEY "clear"
#define MIGRATE_KEY "migrate"
#define COPY_KEY "pending_copy"
#define BUNDLE_KEY "pending_bundle"

enum { BLOCK_RECORDS = 128, BLOCK_COUNT = MOVEMENT_CAPACITY / BLOCK_RECORDS };
_Static_assert(MOVEMENT_CAPACITY % BLOCK_RECORDS == 0, "Complete monitoring blocks must fit the ring");

typedef struct {
    uint32_t last_sequence;
    uint32_t stamps[BLOCK_RECORDS]; // Stamp + 1, with zero for an unused slot.
    uint16_t automatic[BLOCK_RECORDS];
} monitor_block_t;
_Static_assert(sizeof(monitor_block_t) == 4 + 6 * BLOCK_RECORDS, "Monitoring block layout must be stable");

typedef struct {
    uint32_t through;
    uint32_t before;
    uint32_t count;
} pending_copy_t;

enum { BUNDLE_PREPARED = 1, BUNDLE_COMMITTED = 2 };

typedef struct {
    uint32_t phase;
    uint32_t details_before, details_count;
    uint32_t monitor_before, monitor_count;
    uint8_t review_slots[MOVEMENT_CAPACITY / 8];
} pending_bundle_t;

static nvs_handle_t s_monitor_store;

static void block_key(char key[10], unsigned index)
{
    snprintf(key, 10, "b%04x", index);
}

static esp_err_t erase_key(const char *key)
{
    esp_err_t error = nvs_erase_key(s_monitor_store, key);
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
}

static esp_err_t commit(esp_err_t error)
{
    return error == ESP_OK ? nvs_commit(s_monitor_store) : error;
}

static esp_err_t finish_clear(void)
{
    esp_err_t error = ESP_OK;
    for (unsigned index = 0; error == ESP_OK && index < BLOCK_COUNT; ++index) {
        char key[10];
        block_key(key, index);
        error = erase_key(key);
    }
    error = commit(error);
    return error == ESP_OK ? commit(erase_key(CLEAR_KEY)) : error;
}

esp_err_t movement_monitor_store_clear(movement_log_t *monitor)
{
    esp_err_t error = commit(nvs_set_u32(s_monitor_store, CLEAR_KEY, 1));
    if (error == ESP_OK) {
        error = finish_clear();
    }
    if (error == ESP_OK) {
        memset(monitor, 0, sizeof(*monitor));
    }
    return error;
}

static esp_err_t restore_monitor(movement_log_t *monitor)
{
    uint32_t clearing;
    esp_err_t error = nvs_get_u32(s_monitor_store, CLEAR_KEY, &clearing);
    if (error == ESP_OK) {
        error = finish_clear();
    } else if (error == ESP_ERR_NVS_NOT_FOUND) {
        error = ESP_OK;
    }
    movement_restore_t restore = {0};
    for (unsigned index = 0; error == ESP_OK && index < BLOCK_COUNT; ++index) {
        char key[10];
        block_key(key, index);
        monitor_block_t block;
        size_t size = sizeof(block);
        error = nvs_get_blob(s_monitor_store, key, &block, &size);
        if (error == ESP_ERR_NVS_NOT_FOUND) {
            error = ESP_OK;
            continue;
        }
        if (error != ESP_OK) {
            return error;
        }
        if (size != sizeof(block) || !block.last_sequence ||
            movement_slot(block.last_sequence) / BLOCK_RECORDS != index) {
            return ESP_ERR_INVALID_STATE;
        }
        unsigned last_slot = movement_slot(block.last_sequence);
        for (unsigned offset = 0; offset < BLOCK_RECORDS; ++offset) {
            if (!block.stamps[offset]) {
                continue;
            }
            unsigned slot = index * BLOCK_RECORDS + offset;
            unsigned distance = (last_slot + MOVEMENT_CAPACITY - slot) % MOVEMENT_CAPACITY;
            movement_record_t record = movement_record_from_data(block.stamps[offset] - 1, block.automatic[offset]);
            if (distance >= block.last_sequence || !movement_record_valid(record) ||
                !movement_record_is_heart(record) || movement_record_heart(record).detail_only ||
                !movement_restore_add(monitor, &restore, block.last_sequence - distance, record)) {
                return ESP_ERR_INVALID_STATE;
            }
        }
        vTaskDelay(1);
    }
    if (error != ESP_OK) {
        return error;
    }
    return movement_restore_finish(monitor, &restore) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static void read_block(const movement_log_t *monitor, unsigned index, monitor_block_t *block)
{
    unsigned first_slot = index * BLOCK_RECORDS;
    unsigned last_slot = first_slot + BLOCK_RECORDS - 1;
    unsigned current_slot = monitor->count ? movement_slot(monitor->last_sequence) : 0;
    unsigned distance = current_slot >= first_slot && current_slot <= last_slot ? 0 :
        (current_slot + MOVEMENT_CAPACITY - last_slot) % MOVEMENT_CAPACITY;
    block->last_sequence = distance < monitor->count ? monitor->last_sequence - distance : 0;
    for (unsigned offset = 0; offset < BLOCK_RECORDS; ++offset) {
        movement_record_t record = monitor->slots[first_slot + offset];
        block->stamps[offset] = record.stamp;
        block->automatic[offset] = movement_record_automatic_data(record);
    }
}

static esp_err_t write_block(unsigned index, const monitor_block_t *block)
{
    char key[10];
    block_key(key, index);
    return commit(nvs_set_blob(s_monitor_store, key, block, sizeof(*block)));
}

static esp_err_t write_latest_block(const movement_log_t *monitor)
{
    unsigned index = movement_slot(monitor->last_sequence) / BLOCK_RECORDS;
    monitor_block_t block;
    read_block(monitor, index, &block);
    return write_block(index, &block);
}

static bool is_monitor_record(movement_record_t record)
{
    return movement_record_valid(record) && movement_record_is_heart(record) &&
           !movement_record_heart(record).detail_only;
}

esp_err_t movement_monitor_store_import(movement_log_t *monitor, const movement_record_t *records, unsigned count)
{
    if (count > MOVEMENT_CAPACITY || count > UINT32_MAX - monitor->last_sequence) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (!is_monitor_record(records[i])) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    for (unsigned i = 0; i < count;) {
        unsigned slot = movement_slot(monitor->last_sequence + 1);
        unsigned index = slot / BLOCK_RECORDS;
        unsigned first = slot % BLOCK_RECORDS;
        unsigned end = count - i < BLOCK_RECORDS - first ? first + count - i : BLOCK_RECORDS;
        monitor_block_t block;
        read_block(monitor, index, &block);
        block.last_sequence = monitor->last_sequence + end - first;
        for (unsigned offset = first; offset < end; ++offset) {
            movement_record_t record = records[i + offset - first];
            block.stamps[offset] = record.stamp + 1;
            block.automatic[offset] = movement_record_automatic_data(record);
        }
        esp_err_t error = write_block(index, &block);
        if (error != ESP_OK) {
            return error;
        }
        for (unsigned offset = first; offset < end; ++offset) {
            movement_log_append(monitor, records[i++]);
        }
        if (i < count) {
            vTaskDelay(1);
        }
    }
    return ESP_OK;
}

esp_err_t movement_monitor_store_append(movement_log_t *monitor, movement_record_t record)
{
    return movement_monitor_store_import(monitor, &record, 1);
}

static esp_err_t mark_copied(movement_log_t *monitor, uint32_t through, const uint8_t *review_slots)
{
    for (unsigned index = 0; index < BLOCK_COUNT; ++index) {
        monitor_block_t block;
        read_block(monitor, index, &block);
        if (!block.last_sequence) {
            continue;
        }
        unsigned last_slot = movement_slot(block.last_sequence);
        bool changed = false;
        for (unsigned offset = 0; offset < BLOCK_RECORDS; ++offset) {
            unsigned slot = index * BLOCK_RECORDS + offset;
            unsigned distance = (last_slot + MOVEMENT_CAPACITY - slot) % MOVEMENT_CAPACITY;
            if (!block.stamps[offset] || block.last_sequence - distance > through ||
                (review_slots && !(review_slots[slot / 8] & (UINT8_C(1) << (slot % 8))))) {
                continue;
            }
            movement_record_t record = movement_record_from_data(block.stamps[offset] - 1, block.automatic[offset]);
            movement_heart_record_t heart = movement_record_heart(record);
            if (heart.suspected_movement && !heart.movement_saved) {
                heart.movement_saved = true;
                block.automatic[offset] = movement_record_automatic_data(movement_record_with_heart(record.stamp, heart));
                changed = true;
            }
        }
        if (changed) {
            esp_err_t error = write_block(index, &block);
            if (error != ESP_OK) {
                return error;
            }
            for (unsigned offset = 0; offset < BLOCK_RECORDS; ++offset) {
                monitor->slots[index * BLOCK_RECORDS + offset].flags = block.automatic[offset] << MOVEMENT_RECORD_HEART_SHIFT;
            }
            vTaskDelay(1);
        }
    }
    return ESP_OK;
}

static esp_err_t recover_copy(movement_log_t *monitor, const movement_log_t *details)
{
    pending_copy_t pending;
    size_t size = sizeof(pending);
    esp_err_t error = nvs_get_blob(s_monitor_store, COPY_KEY, &pending, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (error != ESP_OK) {
        return error;
    }
    if (size != sizeof(pending) || !pending.count || pending.count > MOVEMENT_CAPACITY ||
        pending.count > UINT32_MAX - pending.before || pending.through != monitor->last_sequence) {
        return ESP_ERR_INVALID_STATE;
    }
    if (details->last_sequence == pending.before + pending.count) {
        error = mark_copied(monitor, pending.through, NULL);
    } else if (details->last_sequence != pending.before) {
        return ESP_ERR_INVALID_STATE;
    }
    return error == ESP_OK ? commit(erase_key(COPY_KEY)) : error;
}

static esp_err_t rollback_monitor(movement_log_t *monitor, uint32_t before, unsigned count)
{
    if (monitor->last_sequence < before || monitor->last_sequence - before > count ||
        monitor->last_sequence - before > monitor->count) {
        return ESP_ERR_INVALID_STATE;
    }
    while (monitor->last_sequence > before) {
        unsigned index = movement_slot(monitor->last_sequence) / BLOCK_RECORDS;
        do {
            movement_log_undo(monitor);
        } while (monitor->last_sequence > before && movement_slot(monitor->last_sequence) / BLOCK_RECORDS == index);

        // Recompute the block's newest sequence after trimming. Around a
        // wrapped ring the same block can also retain entries from last lap.
        monitor_block_t block;
        read_block(monitor, index, &block);
        esp_err_t error;
        if (block.last_sequence) {
            error = write_block(index, &block);
        } else {
            char key[10];
            block_key(key, index);
            error = commit(erase_key(key));
        }
        if (error != ESP_OK) {
            return error;
        }
        vTaskDelay(1);
    }
    return ESP_OK;
}

static esp_err_t finish_bundle(movement_log_t *monitor, movement_log_t *details, const pending_bundle_t *pending)
{
    esp_err_t error;
    switch (pending->phase) {
    case BUNDLE_PREPARED:
        error = movement_store_rollback_append(details, pending->details_before, pending->details_count);
        if (error == ESP_OK) {
            error = rollback_monitor(monitor, pending->monitor_before, pending->monitor_count);
        }
        break;
    case BUNDLE_COMMITTED:
        if (details->last_sequence != pending->details_before + pending->details_count ||
            monitor->last_sequence != pending->monitor_before + pending->monitor_count) {
            return ESP_ERR_INVALID_STATE;
        }
        error = mark_copied(monitor, pending->monitor_before, pending->review_slots);
        break;
    default:
        return ESP_ERR_INVALID_STATE;
    }
    return error == ESP_OK ? commit(erase_key(BUNDLE_KEY)) : error;
}

static esp_err_t recover_bundle(movement_log_t *monitor, movement_log_t *details)
{
    pending_bundle_t pending;
    size_t size = sizeof(pending);
    esp_err_t error = nvs_get_blob(s_monitor_store, BUNDLE_KEY, &pending, &size);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (error != ESP_OK) {
        return error;
    }
    if (size != sizeof(pending) || pending.details_count > MOVEMENT_CAPACITY ||
        pending.monitor_count > MOVEMENT_CAPACITY ||
        pending.details_count > UINT32_MAX - pending.details_before ||
        pending.monitor_count > UINT32_MAX - pending.monitor_before) {
        return ESP_ERR_INVALID_STATE;
    }
    return finish_bundle(monitor, details, &pending);
}

esp_err_t movement_monitor_store_import_transaction(movement_log_t *monitor, movement_log_t *details,
                                                   unsigned detail_count, unsigned monitor_count,
                                                   const movement_backup_reviews_t *reviews,
                                                   movement_backup_append_t append, void *context)
{
    if (detail_count > MOVEMENT_CAPACITY - details->count || detail_count > UINT32_MAX - details->last_sequence ||
        monitor_count > MOVEMENT_CAPACITY - monitor->count || monitor_count > UINT32_MAX - monitor->last_sequence) {
        return ESP_ERR_INVALID_SIZE;
    }
    pending_bundle_t pending = {
        .phase = BUNDLE_PREPARED,
        .details_before = details->last_sequence, .details_count = detail_count,
        .monitor_before = monitor->last_sequence, .monitor_count = monitor_count,
    };
    memcpy(pending.review_slots, reviews->slots, sizeof(pending.review_slots));
    esp_err_t error = commit(nvs_set_blob(s_monitor_store, BUNDLE_KEY, &pending, sizeof(pending)));
    if (error == ESP_OK) {
        error = append(monitor, details, context);
    }
    if (error == ESP_OK) {
        pending.phase = BUNDLE_COMMITTED;
        error = commit(nvs_set_blob(s_monitor_store, BUNDLE_KEY, &pending, sizeof(pending)));
    }
    if (error == ESP_OK) {
        // Confirmation bits may be replayed safely after the append transaction commits.
        return finish_bundle(monitor, details, &pending);
    }
    // Hide the uncommitted tail on error. The caller disables writes until
    // boot recovery can decide the durable result from the persisted phase.
    while (details->last_sequence > pending.details_before) {
        movement_log_undo(details);
    }
    while (monitor->last_sequence > pending.monitor_before) {
        movement_log_undo(monitor);
    }
    return error;
}

static esp_err_t append_bundle(movement_log_t *monitor, movement_log_t *details, void *context)
{
    const movement_backup_bundle_t *bundle = context;
    esp_err_t error = movement_store_import(details, bundle->details, bundle->detail_count);
    return error == ESP_OK ? movement_monitor_store_import(monitor, bundle->monitor, bundle->monitor_count) : error;
}

esp_err_t movement_monitor_store_import_bundle(movement_log_t *monitor, movement_log_t *details,
                                              const movement_backup_bundle_t *bundle,
                                              const movement_backup_reviews_t *reviews)
{
    return movement_monitor_store_import_transaction(monitor, details, bundle->detail_count, bundle->monitor_count,
                                                     reviews, append_bundle, (void *)bundle);
}

esp_err_t movement_monitor_store_save_movements(movement_log_t *monitor, movement_log_t *details,
                                               uint32_t through)
{
    if (through != monitor->last_sequence) {
        return ESP_ERR_INVALID_STATE;
    }
    unsigned count;
    movement_heart_history(monitor, true, 0, NULL, 0, &count);
    if (!count) {
        return ESP_OK;
    }
    if (count > MOVEMENT_CAPACITY - details->count || count > UINT32_MAX - details->last_sequence) {
        return ESP_ERR_INVALID_SIZE;
    }
    movement_record_t *copies = malloc(count * sizeof(*copies));
    if (!copies) {
        return ESP_ERR_NO_MEM;
    }
    unsigned copied = 0;
    for (unsigned i = monitor->count; i > 0; --i) {
        movement_record_t record = movement_log_record(monitor, i - 1);
        movement_heart_record_t heart = movement_record_heart(record);
        if (heart.suspected_movement && !heart.movement_saved) {
            copies[copied++] = movement_record_as_detail(record);
        }
    }

    // Replay the source marks only when the separate details journal completed its batch.
    pending_copy_t pending = {.through = through, .before = details->last_sequence, .count = count};
    esp_err_t error = commit(nvs_set_blob(s_monitor_store, COPY_KEY, &pending, sizeof(pending)));
    if (error == ESP_OK) {
        error = movement_store_import(details, copies, count);
    }
    free(copies);
    return error == ESP_OK ? recover_copy(monitor, details) : error;
}

static esp_err_t migrate_mixed_journal(movement_log_t *monitor, movement_log_t *details)
{
    uint32_t before;
    esp_err_t error = nvs_get_u32(s_monitor_store, MIGRATE_KEY, &before);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        unsigned count;
        movement_heart_history(details, false, 0, NULL, 0, &count);
        if (!count) {
            // Also removes regular BPM rows left in details by an earlier clear.
            return movement_store_keep_details(details);
        }
        before = monitor->last_sequence;
        error = commit(nvs_set_u32(s_monitor_store, MIGRATE_KEY, before));
    }
    if (error != ESP_OK || monitor->last_sequence < before) {
        return error != ESP_OK ? error : ESP_ERR_INVALID_STATE;
    }

    unsigned transferred = monitor->last_sequence - before;
    bool block_pending = false;
    for (unsigned i = details->count; i > 0 && error == ESP_OK; --i) {
        movement_record_t record = movement_log_record(details, i - 1);
        if (!movement_record_is_heart(record) || movement_record_heart(record).detail_only) {
            continue;
        }
        if (transferred) {
            --transferred;
        } else {
            if (!movement_log_append(monitor, record)) {
                return ESP_ERR_INVALID_STATE;
            }
            block_pending = monitor->last_sequence % BLOCK_RECORDS != 0;
            if (!block_pending) {
                error = write_latest_block(monitor);
                vTaskDelay(1);
            }
        }
    }
    if (error == ESP_OK && block_pending) {
        error = write_latest_block(monitor);
    }
    if (error == ESP_OK) {
        error = movement_store_keep_details(details);
    }
    return error == ESP_OK ? commit(erase_key(MIGRATE_KEY)) : error;
}

static esp_err_t migrate_experimental_journal(movement_log_t *monitor)
{
    movement_record_t records[MOVEMENT_LEGACY_HEART_CAPACITY];
    unsigned count;
    esp_err_t error = movement_store_read_early_monitor(records, &count);
    if (error != ESP_OK || !count) {
        return error;
    }
    unsigned missing;
    movement_backup_merge_t merge = movement_backup_missing(monitor, records, count, &missing);
    if (merge != MOVEMENT_BACKUP_MERGE_OK) {
        return merge == MOVEMENT_BACKUP_MERGE_FULL ? ESP_ERR_INVALID_SIZE : ESP_ERR_NO_MEM;
    }
    error = movement_monitor_store_import(monitor, records, missing);
    return error == ESP_OK ? movement_store_remove_early_monitor() : error;
}

static esp_err_t existing_movement_monitor(bool *present)
{
    nvs_handle_t old;
    esp_err_t error = nvs_open_from_partition("movement", MONITOR_NAMESPACE, NVS_READONLY, &old);
    if (error == ESP_OK) {
        nvs_iterator_t iterator = NULL;
        error = nvs_entry_find_in_handle(old, NVS_TYPE_ANY, &iterator);
        nvs_release_iterator(iterator);
        nvs_close(old);
    }
    *present = error == ESP_OK;
    return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
}

static esp_err_t open_monitor_namespace(bool td_import_pending)
{
    esp_err_t error = nvs_flash_init_partition("heart_data");
    if (error == ESP_ERR_NOT_FOUND) {
        return nvs_open_from_partition("movement", MONITOR_NAMESPACE, NVS_READWRITE, &s_monitor_store);
    }
    if (error != ESP_OK) {
        return error;
    }
    error = nvs_open_from_partition("heart_data", MONITOR_NAMESPACE, NVS_READWRITE, &s_monitor_store);
    if (error != ESP_OK || td_import_pending) {
        return error;
    }

    // TD publishes this marker only after copying every monitoring block.
    uint32_t phase;
    error = nvs_get_u32(s_monitor_store, "old_namespace", &phase);
    if (error == ESP_OK) {
        if (phase == 1 || phase == 2) {
            return ESP_OK;
        }
        error = ESP_ERR_INVALID_STATE;
    }
    bool use_movement = false;
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        uint32_t preferred;
        error = nvs_get_u32(s_monitor_store, "yd_movement", &preferred);
        if (error == ESP_OK) {
            use_movement = preferred == 1;
            if (!use_movement) {
                error = ESP_ERR_INVALID_STATE;
            }
        } else if (error == ESP_ERR_NVS_NOT_FOUND) {
            error = existing_movement_monitor(&use_movement);
            if (error == ESP_OK && use_movement) {
                // Keep older Yunji journals and incomplete TD copies on the
                // original partition, even if that journal is later cleared.
                error = commit(nvs_set_u32(s_monitor_store, "yd_movement", 1));
            }
        }
    }
    if (error != ESP_OK || use_movement) {
        nvs_close(s_monitor_store);
    }
    return error == ESP_OK && use_movement ?
           nvs_open_from_partition("movement", MONITOR_NAMESPACE, NVS_READWRITE, &s_monitor_store) : error;
}

static esp_err_t recover_td_backup(movement_log_t *monitor, const movement_log_t *details,
                                   const movement_td_import_t *pending)
{
    if (!pending->phase) {
        return ESP_OK;
    }
    bool committed = pending->phase == MOVEMENT_TD_IMPORT_COMMITTED;
    if (details->last_sequence != pending->details_before + (committed ? pending->details_count : 0)) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t error;
    if (committed) {
        error = monitor->last_sequence == pending->monitor_before + pending->monitor_count ?
                ESP_OK : ESP_ERR_INVALID_STATE;
    } else {
        error = rollback_monitor(monitor, pending->monitor_before, pending->monitor_count);
    }
    return error == ESP_OK ? movement_store_finish_td_import() : error;
}

esp_err_t movement_monitor_store_open(movement_log_t *monitor, movement_log_t *details)
{
    movement_td_import_t td;
    esp_err_t error = movement_store_read_td_import(&td);
    if (error == ESP_OK) {
        error = open_monitor_namespace(td.phase != 0);
    }
    if (error != ESP_OK) {
        return error;
    }
    memset(monitor, 0, sizeof(*monitor));
    error = restore_monitor(monitor);
    if (error == ESP_OK) {
        error = recover_td_backup(monitor, details, &td);
    }
    if (error == ESP_OK) {
        error = recover_bundle(monitor, details);
    }
    if (error == ESP_OK) {
        error = recover_copy(monitor, details);
    }
    if (error == ESP_OK) {
        error = migrate_experimental_journal(monitor);
    }
    if (error == ESP_OK) {
        error = migrate_mixed_journal(monitor, details);
    }
    if (error != ESP_OK) {
        nvs_close(s_monitor_store);
    }
    return error;
}
