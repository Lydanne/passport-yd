#include <assert.h>
#include <math.h>
#include <stdio.h>

// Use the production worker and detector, with deterministic I2S and app clocks.
#include "../main/movement_sound.c"

enum { SECOND_US = 1000000, MINUTE_US = 60 * SECOND_US, BLOCKS_PER_MINUTE = 60000 / CHUNK_MS };

typedef struct {
    unsigned movement_ms, silence_start_ms, silence_end_ms;
} test_signal_t;

static const test_signal_t recovery_crosses_minute = {.movement_ms = 59300};
static const test_signal_t paired_rate_returns = {
    .movement_ms = 59000, .silence_start_ms = 44000, .silence_end_ms = 58000,
};
static const test_signal_t paired_rate_returns_late = {
    .movement_ms = 59000, .silence_start_ms = 44000, .silence_end_ms = 80000,
};

typedef struct {
    const test_signal_t *signal;
    unsigned duration_us, block_us, cancel_after, fault_after;
    bool full_session;
} test_capture_t;

struct test_queue {
    sound_request_t item;
    bool ready;
};

static struct test_queue s_commands;
static test_capture_t s_test;
static uint32_t s_noise;
static unsigned s_reads, s_writes;
static bool s_check_failed_read;
static int64_t s_test_now, s_pcm_began, s_deadline;
static movement_heart_estimate_t s_records[2];
static int64_t s_written_at[2];

static double pulse(double at, double duration, double hz, double amplitude)
{
    if (at < 0 || at >= duration) {
        return 0;
    }
    const double turn = 6.283185307179586;
    return amplitude * 0.5 * (1 - cos(turn * at / duration)) * sin(turn * hz * at);
}

static void feed_pcm(int16_t pcm[CHUNK_SAMPLES], const test_signal_t *signal, unsigned first_sample)
{
    for (unsigned i = 0; i < CHUNK_SAMPLES; ++i) {
        double at = (first_sample + i) / (double)SAMPLE_RATE;
        double phase = fmod(at, 60.0 / 145);
        double beats = 0;
        if (at < signal->silence_start_ms / 1000.0 || at >= signal->silence_end_ms / 1000.0) {
            beats = pulse(phase, 0.050, 52, 2600) + pulse(phase - 0.135, 0.032, 78, 1800);
        }
        s_noise = s_noise * UINT32_C(1664525) + UINT32_C(1013904223);
        pcm[i] = (int16_t)(beats + pulse(at - signal->movement_ms / 1000.0, 0.62, 11, 1800) +
                           ((int)(s_noise >> 24) - 128) / 4.0);
    }
}

static void poll_estimates(void)
{
    int64_t actual = movement_sound_heart_deadline();
    if (actual) {
        s_deadline = actual;
    }
    int64_t cutoff = s_test_now < s_deadline ? s_test_now : s_deadline;
    movement_heart_estimate_t estimate;
    while (movement_sound_take_heart_estimate(cutoff, &estimate)) {
        assert(s_writes < 2);
        assert(estimate.at_us == s_pcm_began + (s_writes + 1) * MINUTE_US);
        assert(estimate.at_us <= cutoff);
        s_written_at[s_writes] = s_test_now - s_pcm_began;
        s_records[s_writes++] = estimate;
    }
}

int64_t esp_timer_get_time(void) { return s_test_now; }
esp_err_t bsp_audio_init(void) { return ESP_OK; }
esp_err_t bsp_audio_wake(void) { return ESP_OK; }
esp_err_t bsp_audio_sleep(void) { poll_estimates(); return ESP_OK; }
uint32_t bsp_audio_rx_overruns(void) { return 0; }
void bsp_audio_set_volume(uint8_t percent) { assert(percent == 0); }

esp_err_t bsp_audio_set_format(uint32_t hz, uint8_t bits, uint8_t channels)
{
    assert(hz == SAMPLE_RATE && bits == 16 && channels == 1);
    return ESP_OK;
}

esp_err_t bsp_audio_set_input_gain(unsigned db)
{
    assert(db == MOVEMENT_HEART_MAX_GAIN_DB);
    return ESP_OK;
}

esp_err_t bsp_audio_read(void *pcm, size_t bytes)
{
    assert(bytes == CHUNK_SAMPLES * sizeof(int16_t));
    poll_estimates();
    if (s_test.cancel_after && s_reads == s_test.cancel_after) {
        assert(s_writes == 0);
        movement_sound_cancel_heart_check();
        poll_estimates();
    }
    if (s_test.fault_after && s_reads == s_test.fault_after) {
        assert(s_writes == 0);
        s_check_failed_read = true;
        return ESP_FAIL;
    }
    if (s_test.signal && s_reads >= HEART_WARMUP_CHUNKS) {
        feed_pcm(pcm, s_test.signal, (s_reads - HEART_WARMUP_CHUNKS) * CHUNK_SAMPLES);
    } else {
        memset(pcm, 0, bytes);
    }
    ++s_reads;
    s_test_now += s_test.block_us;
    return ESP_OK;
}

esp_err_t bsp_audio_write(const void *pcm, size_t bytes)
{
    (void)pcm;
    (void)bytes;
    assert(false); // These fixtures do not request feedback tones.
    return ESP_FAIL;
}

const char *esp_err_to_name(esp_err_t error) { (void)error; return "test audio error"; }

void test_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
    if (s_check_failed_read) {
        // The app can run after I2S fails and before the worker finishes logging or closing.
        s_check_failed_read = false;
        assert(movement_sound_heart_state() == MOVEMENT_SOUND_HEART_RUNNING);
        s_test_now += 3 * SECOND_US;
        poll_estimates();
        assert(s_writes == 0);
    }
}

QueueHandle_t xQueueCreate(unsigned size, unsigned item_size)
{
    assert(size == SOUND_QUEUE_LENGTH && item_size == sizeof(sound_request_t));
    return &s_commands;
}

BaseType_t xQueuePeek(QueueHandle_t queue, void *item, TickType_t wait)
{
    (void)wait;
    assert(queue == &s_commands);
    if (!queue->ready) {
        return pdFALSE;
    }
    *(sound_request_t *)item = queue->item;
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait)
{
    if (!xQueuePeek(queue, item, wait)) {
        return pdFALSE;
    }
    queue->ready = false;
    return pdTRUE;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t wait)
{
    (void)wait;
    assert(queue == &s_commands && !queue->ready);
    queue->item = *(const sound_request_t *)item;
    queue->ready = true;
    return pdTRUE;
}

unsigned uxQueueSpacesAvailable(QueueHandle_t queue)
{
    assert(queue == &s_commands);
    return SOUND_QUEUE_LENGTH - queue->ready;
}

void vQueueDelete(QueueHandle_t queue) { (void)queue; assert(false); }
void vTaskDelay(TickType_t ticks) { (void)ticks; assert(false); }

BaseType_t xTaskCreate(TaskFunction_t entry, const char *name, unsigned stack, void *arg,
                       unsigned priority, TaskHandle_t *task)
{
    assert(entry == sound_task && name && stack && arg == &s_commands && priority == SOUND_TASK_PRIORITY && !task);
    return pdPASS;
}

static void run_capture(test_capture_t test)
{
    s_test = test;
    if (!s_test.block_us) {
        s_test.block_us = CHUNK_MS * 1000;
    }
    s_noise = 129;
    s_reads = s_writes = 0;
    s_check_failed_read = false;
    s_test_now = SECOND_US;
    s_pcm_began = s_test_now + HEART_WARMUP_CHUNKS * s_test.block_us;
    s_deadline = s_pcm_began + (test.duration_us ? test.duration_us : 2 * MINUTE_US);
    assert(movement_sound_start_heart_check(s_deadline, test.full_session));
    assert(movement_sound_heart_deadline() == 0);

    sound_request_t command;
    assert(xQueueReceive(&s_commands, &command, 0) && command.sound == SOUND_HEART_CHECK);
    capture_heart(&s_commands, command);
    poll_estimates();
    assert(movement_sound_heart_state() == (test.fault_after ? MOVEMENT_SOUND_HEART_ERROR : MOVEMENT_SOUND_HEART_IDLE));
}

static void test_capture_timing(void)
{
    // 60 seconds of PCM finish in 56 seconds with this faster I2S clock.
    run_capture((test_capture_t){.block_us = 14000, .duration_us = 61 * SECOND_US});
    assert(s_writes == 1 && s_written_at[0] >= MINUTE_US && s_written_at[0] < MINUTE_US + 14000);

    run_capture((test_capture_t){.duration_us = MINUTE_US});
    assert(s_writes == 1 && s_written_at[0] == MINUTE_US);
    run_capture((test_capture_t){.duration_us = MINUTE_US - 1});
    assert(s_writes == 0);

    // A read error before the device clock reaches 60 seconds freezes the queued minute.
    run_capture((test_capture_t){.block_us = 14000, .fault_after = HEART_WARMUP_CHUNKS + 4200, .full_session = true});
    assert(s_writes == 0 && !s_check_failed_read && s_test_now > s_pcm_began + MINUTE_US);
    assert(movement_sound_heart_deadline() == s_pcm_began + INT64_C(3600000000));

    run_capture((test_capture_t){.cancel_after = HEART_WARMUP_CHUNKS - 1, .full_session = true});
    assert(s_writes == 0 && movement_sound_heart_deadline() == 0);
}

static void test_movement_boundary(test_signal_t signal, bool marked, int64_t earliest, int64_t latest)
{
    run_capture((test_capture_t){.signal = &signal});
    assert(s_writes == 2 && s_records[0].bpm == 145 && s_records[1].bpm == 145);
    assert(s_records[0].suspected_movement == marked && !s_records[1].suspected_movement);
    assert(s_written_at[0] >= earliest && s_written_at[0] <= latest && s_written_at[1] == 2 * MINUTE_US);
}

static void test_pending_movement(void)
{
    // These signals straddle the minute by recovery time or by the arrival of a reliable BPM.
    test_movement_boundary(recovery_crosses_minute, true, MINUTE_US + 1, 61 * SECOND_US);
    test_movement_boundary(paired_rate_returns, true, 64 * SECOND_US, 66 * SECOND_US);
    test_movement_boundary(paired_rate_returns_late, false, 71 * SECOND_US, 72 * SECOND_US);

    run_capture((test_capture_t){.signal = &paired_rate_returns, .cancel_after = HEART_WARMUP_CHUNKS + BLOCKS_PER_MINUTE});
    assert(s_writes == 1 && s_records[0].bpm == 145 && !s_records[0].suspected_movement);
    assert(s_written_at[0] == MINUTE_US);

    run_capture((test_capture_t){.signal = &paired_rate_returns, .duration_us = MINUTE_US});
    assert(s_writes == 1 && s_records[0].bpm == 145 && !s_records[0].suspected_movement);
}

int main(void)
{
    movement_sound_set_heart_settings(2, 140, 10);
    test_capture_timing();
    test_pending_movement();
    puts("Movement audio worker timing, fault cutoff, and motion ownership: PASS");
}
