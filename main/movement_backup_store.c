#include "movement_backup_store.h"

#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "movement_monitor_store.h"
#include "movement_store.h"

typedef struct {
    movement_record_t record;
    uint16_t reserved;
} plan_record_t;

enum {
    SECTOR_BYTES = 4096,
    UPLOAD_BYTES = (MOVEMENT_BACKUP_MAX_SIZE + SECTOR_BYTES - 1) / SECTOR_BYTES * SECTOR_BYTES,
    PLAN_BYTES = MOVEMENT_CAPACITY * sizeof(plan_record_t),
    BATCH_RECORDS = 32,
    SLOT_BYTES = MOVEMENT_CAPACITY / 8,
};
_Static_assert(sizeof(plan_record_t) == 8 && SECTOR_BYTES % (BATCH_RECORDS * sizeof(plan_record_t)) == 0,
               "Plan batches must stay within a Flash sector");

static const esp_partition_t *stage_partition(void)
{
    const esp_partition_t *partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "td_staging");
    return partition && !partition->encrypted && partition->size >= UPLOAD_BYTES + 2 * PLAN_BYTES ? partition : NULL;
}

bool movement_backup_stage_available(void)
{
    return stage_partition() != NULL;
}

esp_err_t movement_backup_stage_begin(size_t size)
{
    const esp_partition_t *partition = stage_partition();
    if (!partition || size < MOVEMENT_BACKUP_HEADER_SIZE || size > MOVEMENT_BACKUP_MAX_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t erased = (size + SECTOR_BYTES - 1) / SECTOR_BYTES * SECTOR_BYTES;
    return esp_partition_erase_range(partition, 0, erased);
}

esp_err_t movement_backup_stage_write(size_t offset, const void *bytes, size_t size)
{
    const esp_partition_t *partition = stage_partition();
    if (!partition || offset > MOVEMENT_BACKUP_MAX_SIZE || size > MOVEMENT_BACKUP_MAX_SIZE - offset) {
        return ESP_ERR_INVALID_SIZE;
    }
    return esp_partition_write(partition, offset, bytes, size);
}

typedef struct {
    const esp_partition_t *partition;
    const movement_log_t *log;
    movement_backup_reviews_t *reviews;
    bool monitor, confirmed_only;
    esp_err_t error;
    unsigned count, buffered, visited;
    uint8_t local_matched[SLOT_BYTES], incoming_matched[SLOT_BYTES];
    plan_record_t batch[BATCH_RECORDS];
} plan_writer_t;

static bool has_bit(const uint8_t *bits, unsigned index)
{
    return (bits[index / 8] & (UINT8_C(1) << (index % 8))) != 0;
}

static void mark_bit(uint8_t *bits, unsigned index)
{
    bits[index / 8] |= UINT8_C(1) << (index % 8);
}

static unsigned match_local(plan_writer_t *writer, movement_record_t record, bool prefer_confirmed,
                            bool td_fetal_projection)
{
    const movement_log_t *log = writer->log;
    movement_record_t wanted = movement_backup_match_key(record, td_fetal_projection);
    unsigned best = log->count;
    for (unsigned i = log->count; i > 0; --i) {
        unsigned offset = i - 1;
        movement_record_t current = movement_log_record(log, offset);
        if (record.stamp != current.stamp || has_bit(writer->local_matched, offset) ||
            movement_backup_match_key(current, td_fetal_projection).flags != wanted.flags) {
            continue;
        }
        if (!prefer_confirmed || movement_record_heart(current).movement_saved) {
            best = offset;
            break;
        }
        if (best == log->count) {
            best = offset;
        }
    }
    if (best != log->count) {
        mark_bit(writer->local_matched, best);
    }
    return best;
}

static bool flush_plan(plan_writer_t *writer)
{
    if (!writer->buffered) {
        return true;
    }
    size_t offset = UPLOAD_BYTES + (writer->monitor ? PLAN_BYTES : 0) +
                    (writer->count - writer->buffered) * sizeof(plan_record_t);
    if (offset % SECTOR_BYTES == 0) {
        writer->error = esp_partition_erase_range(writer->partition, offset, SECTOR_BYTES);
        if (writer->error != ESP_OK) {
            return false;
        }
    }
    writer->error = esp_partition_write(writer->partition, offset, writer->batch,
                                         writer->buffered * sizeof(plan_record_t));
    writer->buffered = 0;
    return writer->error == ESP_OK;
}

static bool plan_record(void *context, movement_record_t record, bool monitor, unsigned index, bool td_fetal_projection)
{
    plan_writer_t *writer = context;
    if (monitor != writer->monitor) {
        return true;
    }
    if (++writer->visited % 16 == 0) {
        vTaskDelay(1);
    }
    bool confirmed = monitor && movement_record_heart(record).movement_saved;
    if (writer->confirmed_only) {
        if (confirmed) {
            unsigned offset = match_local(writer, record, true, td_fetal_projection);
            if (offset != writer->log->count) {
                mark_bit(writer->incoming_matched, index);
                if (!movement_record_heart(movement_log_record(writer->log, offset)).movement_saved) {
                    mark_bit(writer->reviews->slots, movement_slot(writer->log->last_sequence - offset));
                    ++writer->reviews->count;
                }
            }
        }
        return true;
    }
    if (confirmed ? has_bit(writer->incoming_matched, index) :
        match_local(writer, record, false, td_fetal_projection) != writer->log->count) {
        return true;
    }
    if (writer->count == MOVEMENT_CAPACITY - writer->log->count ||
        writer->count == UINT32_MAX - writer->log->last_sequence) {
        writer->error = ESP_ERR_INVALID_SIZE;
        return false;
    }
    writer->batch[writer->buffered++].record = record;
    ++writer->count;
    return writer->buffered < BATCH_RECORDS || flush_plan(writer);
}

static esp_err_t prepare_journal(const esp_partition_t *partition, const uint8_t *data, size_t size,
                                 const movement_log_t *log, bool monitor, movement_backup_plan_t *plan)
{
    plan_writer_t writer = {.partition = partition, .log = log, .monitor = monitor, .reviews = &plan->reviews};
    if (monitor && log->count) {
        // Reserve matches for confirmed inputs before allowing pending inputs
        // to match them. The second pass writes new records in file order.
        writer.confirmed_only = true;
        if (!movement_backup_scan(data, size, plan_record, &writer)) {
            return ESP_ERR_INVALID_ARG;
        }
        writer.confirmed_only = false;
    }
    if (!movement_backup_scan(data, size, plan_record, &writer) || !flush_plan(&writer)) {
        return writer.error == ESP_OK ? ESP_ERR_INVALID_ARG : writer.error;
    }
    if (monitor) {
        plan->monitor = writer.count;
    } else {
        plan->details = writer.count;
    }
    return ESP_OK;
}

esp_err_t movement_backup_stage_prepare(size_t size, const movement_log_t *details, const movement_log_t *monitor,
                                        movement_backup_plan_t *plan)
{
    const esp_partition_t *partition = stage_partition();
    if (!partition || size < MOVEMENT_BACKUP_HEADER_SIZE || size > MOVEMENT_BACKUP_MAX_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    const void *data;
    esp_partition_mmap_handle_t handle;
    esp_err_t error = esp_partition_mmap(partition, 0, size, ESP_PARTITION_MMAP_DATA, &data, &handle);
    if (error != ESP_OK) {
        return error;
    }
    *plan = (movement_backup_plan_t){0};
    error = prepare_journal(partition, data, size, details, false, plan);
    if (error == ESP_OK) {
        error = prepare_journal(partition, data, size, monitor, true, plan);
    }
    esp_partition_munmap(handle);
    return error;
}

static esp_err_t append_journal(const esp_partition_t *partition, movement_log_t *log, unsigned count, bool monitor)
{
    size_t base = UPLOAD_BYTES + (monitor ? PLAN_BYTES : 0);
    for (unsigned i = 0; i < count; i += BATCH_RECORDS) {
        plan_record_t batch[BATCH_RECORDS];
        unsigned length = count - i < BATCH_RECORDS ? count - i : BATCH_RECORDS;
        esp_err_t error = esp_partition_read(partition, base + i * sizeof(batch[0]), batch, length * sizeof(batch[0]));
        if (error != ESP_OK) {
            return error;
        }
        movement_record_t records[BATCH_RECORDS];
        for (unsigned j = 0; j < length; ++j) {
            records[j] = batch[j].record;
        }
        error = monitor ? movement_monitor_store_import(log, records, length) : movement_store_import(log, records, length);
        if (error != ESP_OK) {
            return error;
        }
        vTaskDelay(1);
    }
    return ESP_OK;
}

static esp_err_t append_plan(movement_log_t *monitor, movement_log_t *details, void *context)
{
    const movement_backup_plan_t *plan = context;
    const esp_partition_t *partition = stage_partition();
    if (!partition) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t error = append_journal(partition, details, plan->details, false);
    return error == ESP_OK ? append_journal(partition, monitor, plan->monitor, true) : error;
}

esp_err_t movement_backup_stage_apply(movement_log_t *details, movement_log_t *monitor, movement_backup_plan_t *plan)
{
    return movement_monitor_store_import_transaction(monitor, details, plan->details, plan->monitor,
                                                     &plan->reviews, append_plan, plan);
}
