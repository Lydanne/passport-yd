#include "movement_sound.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "bsp_audio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

enum {
    SAMPLE_RATE = MOVEMENT_HEART_PCM_HZ,
    CHUNK_MS = 15,
    CHUNK_SAMPLES = SAMPLE_RATE * CHUNK_MS / 1000,
    FADE_IN_SAMPLES = SAMPLE_RATE * 5 / 1000,
    FADE_OUT_SAMPLES = SAMPLE_RATE * 20 / 1000,
    DRAIN_MS = 100,
    DRAIN_CHUNKS = (DRAIN_MS + CHUNK_MS - 1) / CHUNK_MS,
    SOUND_QUEUE_LENGTH = 5,
    HEART_WARMUP_CHUNKS = 20,
    HEART_ESTIMATE_QUEUE_LENGTH = 48,
    HEART_MOVEMENT_MINUTES = 2,
    HEART_RATE_NEARBY_FRAMES = MOVEMENT_HEART_WINDOW_SECONDS * MOVEMENT_HEART_REQUIRED_WINDOWS *
                              MOVEMENT_HEART_ENVELOPE_HZ,
    HEART_WAVEFORM_REFRESH_US = 2000000,
    // Drain I2S RX before the LVGL task at priority 4 can fill the DMA queue.
    SOUND_TASK_PRIORITY = 5,
};

typedef enum {
    SOUND_SAVED, SOUND_BLOCKED, SOUND_HEART_CHECK, SOUND_HEART_STOPPED,
} sound_t;

typedef struct {
    sound_t sound;
    uint8_t volume;
    bool start_full_session;
    int64_t deadline_us;
} sound_request_t;

static const char *const TAG = "movement_sound";
static QueueHandle_t s_requests;
static atomic_int s_heart_state;
static atomic_uchar s_heart_movement_min_bpm;
static atomic_uchar s_heart_analysis_rate = MOVEMENT_HEART_ANALYSIS_RATE_DEFAULT;
static atomic_uchar s_heart_min_coverage_seconds = MOVEMENT_HEART_COVERAGE_SECONDS_DEFAULT;
static portMUX_TYPE s_signal_lock = portMUX_INITIALIZER_UNLOCKED;
static movement_heart_estimate_t s_heart_estimates[HEART_ESTIMATE_QUEUE_LENGTH];
static unsigned s_heart_estimate_head, s_heart_estimate_count;
// Only the latest completed minute can wait for a nearby movement decision.
static bool s_heart_estimate_tail_waiting;
static int64_t s_heart_record_cutoff_us = INT64_MAX;
static int64_t s_heart_deadline_us;
static movement_heart_diagnostics_t s_diagnostics;
static movement_heart_waveform_t s_waveform;
static uint32_t s_waveform_revision;
static unsigned s_previous_windows;
static bool s_discard_heart_signal;

static void publish_heart_diagnostics(const movement_heart_detector_t *detector)
{
    portENTER_CRITICAL(&s_signal_lock);
    if (!s_discard_heart_signal) {
        s_diagnostics = detector->diagnostics;
        s_diagnostics.analyzed_windows += s_previous_windows;
    }
    portEXIT_CRITICAL(&s_signal_lock);
}

static void publish_heart_waveform(const movement_heart_detector_t *detector)
{
    portENTER_CRITICAL(&s_signal_lock);
    if (!s_discard_heart_signal) {
        movement_heart_copy_waveform(detector, &s_waveform);
        ++s_waveform_revision;
    }
    portEXIT_CRITICAL(&s_signal_lock);
}

static void reset_heart_signal(bool clear)
{
    portENTER_CRITICAL(&s_signal_lock);
    s_previous_windows = clear ? 0 : s_diagnostics.analyzed_windows;
    s_discard_heart_signal = clear;
    s_diagnostics = (movement_heart_diagnostics_t){.analyzed_windows = s_previous_windows};
    s_waveform.count = 0;
    ++s_waveform_revision;
    s_heart_estimate_head = s_heart_estimate_count = 0;
    s_heart_estimate_tail_waiting = false;
    if (!clear) {
        s_heart_record_cutoff_us = INT64_MAX;
        s_heart_deadline_us = 0;
    }
    portEXIT_CRITICAL(&s_signal_lock);
}

static void set_heart_record_cutoff(int64_t at_us)
{
    portENTER_CRITICAL(&s_signal_lock);
    s_heart_record_cutoff_us = at_us;
    s_heart_estimate_tail_waiting = false;
    portEXIT_CRITICAL(&s_signal_lock);
}

static void fill_note_chunk(int16_t pcm[CHUNK_SAMPLES], int period, unsigned chunk, int chunks)
{
    // One period of a 1 kHz sine at 16 kHz.
    static const int16_t wave[] = {
        0, 6123, 11314, 14782, 16000, 14782, 11314, 6123,
        0, -6123, -11314, -14782, -16000, -14782, -11314, -6123,
    };
    const int wave_samples = (int)(sizeof(wave) / sizeof(wave[0]));
    const int tone_samples = chunks * CHUNK_SAMPLES;
    for (int i = 0; i < CHUNK_SAMPLES; ++i) {
        int sample = (int)chunk * CHUNK_SAMPLES + i;
        int phase = (sample % period) * wave_samples;
        int index = phase / period;
        int level = wave[index];
        level += (wave[(index + 1) % wave_samples] - level) * (phase % period) / period;
        int remaining = tone_samples - 1 - sample;
        if (sample < FADE_IN_SAMPLES) {
            level = level * sample / FADE_IN_SAMPLES;
        } else if (remaining < FADE_OUT_SAMPLES) {
            level = level * remaining / FADE_OUT_SAMPLES;
        }
        pcm[i] = level;
    }
}

static unsigned tone_chunks(sound_t sound)
{
    if (sound == SOUND_HEART_STOPPED) {
        return 9;
    }
    return sound == SOUND_SAVED ? 6 : 7;
}

static esp_err_t write_tone_chunk(sound_t sound, unsigned chunk, int16_t pcm[CHUNK_SAMPLES])
{
    if (sound == SOUND_SAVED && chunk < 5) {
        fill_note_chunk(pcm, 16, chunk, 5);
    } else if (sound == SOUND_HEART_STOPPED && chunk < 8) {
        fill_note_chunk(pcm, 24, chunk, 8);
    } else if (sound == SOUND_BLOCKED && chunk < 2) {
        fill_note_chunk(pcm, 20, chunk, 2);
    } else if (sound == SOUND_BLOCKED && chunk >= 3 && chunk < 6) {
        fill_note_chunk(pcm, 30, chunk - 3, 3);
    } else {
        memset(pcm, 0, CHUNK_SAMPLES * sizeof(pcm[0]));
    }
    return bsp_audio_write(pcm, CHUNK_SAMPLES * sizeof(pcm[0]));
}

static esp_err_t play_tone(sound_t sound)
{
    int16_t pcm[CHUNK_SAMPLES];
    for (unsigned chunk = 0; chunk < tone_chunks(sound); ++chunk) {
        esp_err_t error = write_tone_chunk(sound, chunk, pcm);
        if (error != ESP_OK) {
            return error;
        }
    }
    return ESP_OK;
}

static esp_err_t open_audio(uint8_t volume)
{
    esp_err_t error = bsp_audio_init();
    if (error == ESP_OK) {
        bsp_audio_set_volume(volume);
        error = bsp_audio_wake();
    }
    return error == ESP_OK ? bsp_audio_set_format(SAMPLE_RATE, 16, 1) : error;
}

static void suspend_audio(void)
{
    esp_err_t error = bsp_audio_sleep();
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Audio suspend failed: %s", esp_err_to_name(error));
    }
}

static void play_tones(QueueHandle_t requests, sound_request_t request)
{
    uint8_t volume = request.volume;
    esp_err_t error = open_audio(volume);
    while (error == ESP_OK) {
        if (volume != request.volume) {
            volume = request.volume;
            bsp_audio_set_volume(volume);
        }
        error = play_tone(request.sound);
        // Let all six 15 ms DMA buffers drain before sleeping or using the microphone.
        if (error != ESP_OK || xQueuePeek(requests, &request, pdMS_TO_TICKS(DRAIN_MS)) != pdTRUE) {
            break;
        }
        if (request.sound == SOUND_HEART_CHECK) {
            vTaskDelay(pdMS_TO_TICKS(DRAIN_MS));
            break;
        }
        xQueueReceive(requests, &request, 0);
    }
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Recording tone failed: %s", esp_err_to_name(error));
    }
    suspend_audio();
}

typedef struct {
    unsigned index, movement_start_frame;
    bool waiting_for_rate, marked;
} heart_movement_minute_t;

typedef struct {
    // A movement can only wait for evidence from its own minute or the next.
    heart_movement_minute_t movement_minutes[HEART_MOVEMENT_MINUTES];
    unsigned last_rate_frame, deferred_minute;
    uint8_t last_bpm;
    bool has_deferred_minute;
} heart_observations_t;

static heart_movement_minute_t *heart_movement_for(heart_observations_t *observations, unsigned index)
{
    heart_movement_minute_t *movement = &observations->movement_minutes[index % HEART_MOVEMENT_MINUTES];
    if (movement->index != index) {
        *movement = (heart_movement_minute_t){.index = index};
    }
    return movement;
}

static void observe_heart_movement(heart_observations_t *observations, movement_heart_detector_t *detector, int bpm)
{
    unsigned frame = detector->minute.index * MOVEMENT_HEART_MINUTE_FRAMES + detector->minute.frames;
    if (bpm && detector->diagnostics.paired_windows >= MOVEMENT_HEART_REQUIRED_PAIRS) {
        observations->last_rate_frame = frame;
        observations->last_bpm = (uint8_t)bpm;
    }
    unsigned start_frame;
    if (movement_heart_take_suspected_movement_at(detector, &start_frame)) {
        heart_movement_minute_t *movement = heart_movement_for(observations, start_frame / MOVEMENT_HEART_MINUTE_FRAMES);
        movement->movement_start_frame = start_frame;
        movement->waiting_for_rate = !movement->marked;
    }

    const uint8_t minimum_bpm = atomic_load_explicit(&s_heart_movement_min_bpm, memory_order_relaxed);
    for (unsigned i = 0; i < HEART_MOVEMENT_MINUTES; ++i) {
        heart_movement_minute_t *movement = &observations->movement_minutes[i];
        if (!movement->waiting_for_rate) {
            continue;
        }
        unsigned start = movement->movement_start_frame;
        unsigned rate_at = observations->last_rate_frame;
        unsigned distance = rate_at < start ? start - rate_at : rate_at - start;
        if (observations->last_bpm && distance <= HEART_RATE_NEARBY_FRAMES) {
            movement->marked = observations->last_bpm >= minimum_bpm;
            movement->waiting_for_rate = false;
        } else if (frame - start >= HEART_RATE_NEARBY_FRAMES) {
            movement->waiting_for_rate = false;
        }
    }
}

static bool heart_movement_pending(const movement_heart_detector_t *detector, const heart_movement_minute_t *movement)
{
    return !movement->marked && (movement->waiting_for_rate || movement_heart_has_pending_motion(detector, movement->index));
}

static void settle_heart_estimate_tail(bool suspected_movement)
{
    portENTER_CRITICAL(&s_signal_lock);
    if (s_heart_estimate_tail_waiting) {
        unsigned tail = (s_heart_estimate_head + s_heart_estimate_count - 1) % HEART_ESTIMATE_QUEUE_LENGTH;
        s_heart_estimates[tail].suspected_movement = suspected_movement;
        s_heart_estimate_tail_waiting = false;
    }
    portEXIT_CRITICAL(&s_signal_lock);
}

static void settle_heart_movement(heart_observations_t *observations, const movement_heart_detector_t *detector)
{
    if (!observations->has_deferred_minute) {
        return;
    }
    const heart_movement_minute_t *movement = heart_movement_for(observations, observations->deferred_minute);
    if (!heart_movement_pending(detector, movement)) {
        settle_heart_estimate_tail(movement->marked);
        observations->has_deferred_minute = false;
    }
}

static void publish_heart_minute(heart_observations_t *observations, const movement_heart_detector_t *detector,
                                 int64_t at, movement_heart_minute_t minute)
{
    const heart_movement_minute_t *movement = heart_movement_for(observations, minute.index);
    const movement_heart_estimate_t estimate = {
        .at_us = at, .bpm = minute.bpm, .inferred = minute.inferred,
        .estimated = minute.estimated,
        .suspected_movement = minute.bpm && movement->marked,
    };
    bool waiting = minute.bpm && heart_movement_pending(detector, movement);

    portENTER_CRITICAL(&s_signal_lock);
    bool queued = s_heart_estimate_count < HEART_ESTIMATE_QUEUE_LENGTH;
    if (queued) {
        unsigned tail = (s_heart_estimate_head + s_heart_estimate_count) % HEART_ESTIMATE_QUEUE_LENGTH;
        s_heart_estimates[tail] = estimate;
        ++s_heart_estimate_count;
        s_heart_estimate_tail_waiting = waiting;
    }
    portEXIT_CRITICAL(&s_signal_lock);

    if (!queued) {
        ESP_LOGW(TAG, "Heart estimate queue full");
    }
    observations->has_deferred_minute = queued && waiting;
    observations->deferred_minute = minute.index;
}

static void reset_heart_movement_rate(heart_observations_t *observations)
{
    observations->last_bpm = 0;
    for (unsigned i = 0; i < HEART_MOVEMENT_MINUTES; ++i) {
        observations->movement_minutes[i].waiting_for_rate = false;
    }
}

static bool set_heart_gain(unsigned db)
{
    esp_err_t error = bsp_audio_set_input_gain(db);
    if (error != ESP_OK) {
        set_heart_record_cutoff(esp_timer_get_time());
        ESP_LOGW(TAG, "Microphone gain change failed: %s", esp_err_to_name(error));
        return false;
    }
    ESP_LOGI(TAG, "Heart microphone ADC gain: %u dB", db);
    return true;
}

static void restart_heart_analysis(movement_heart_detector_t *detector, heart_observations_t *observations)
{
    movement_heart_reset_analysis(detector);
    reset_heart_movement_rate(observations);
}

static bool sample_heart(QueueHandle_t requests, movement_heart_detector_t *detector, int64_t deadline_us,
                         bool start_full_session)
{
    int16_t pcm[CHUNK_SAMPLES];
    esp_err_t error = open_audio(0);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Microphone open failed: %s", esp_err_to_name(error));
        return false;
    }
    movement_heart_gain_t gain = {.db = MOVEMENT_HEART_MAX_GAIN_DB};
    if (!set_heart_gain(gain.db)) {
        return false;
    }
    int64_t last_record_us = 0;
    heart_observations_t observations = {0};
    unsigned analysis_rate = atomic_load_explicit(&s_heart_analysis_rate, memory_order_relaxed);
    movement_heart_set_analysis_rate(detector, analysis_rate);
    sound_request_t feedback = {0};
    unsigned feedback_chunk = 0, feedback_chunks = 0, muted_chunks = 0;
    unsigned warmup_chunks = HEART_WARMUP_CHUNKS;
    unsigned discard_chunks = 0;
    unsigned reported_seconds = 0, reported_windows = 0;
    int64_t next_waveform_at = 0;
    uint32_t rx_overruns = bsp_audio_rx_overruns();
    while (esp_timer_get_time() < deadline_us &&
           movement_sound_heart_state() == MOVEMENT_SOUND_HEART_RUNNING) {
        if (!muted_chunks && xQueuePeek(requests, &feedback, 0) == pdTRUE &&
            (feedback.sound == SOUND_SAVED || feedback.sound == SOUND_BLOCKED)) {
            // Leave the stop tone queued until the current capture has exited.
            xQueueReceive(requests, &feedback, 0);
            bsp_audio_set_volume(feedback.volume);
            feedback_chunk = 0;
            feedback_chunks = tone_chunks(feedback.sound);
            muted_chunks = feedback_chunks + DRAIN_CHUNKS;
            gain.clipped_seconds = gain.quiet_seconds = 0;
        }
        error = bsp_audio_read(pcm, sizeof(pcm));
        int64_t at = esp_timer_get_time();
        if (error != ESP_OK) {
            // Freeze record eligibility before logging or stopping the codec can block.
            set_heart_record_cutoff(at);
            ESP_LOGW(TAG, "Microphone read failed: %s", esp_err_to_name(error));
            return false;
        }
        if (at > deadline_us || movement_sound_heart_state() != MOVEMENT_SOUND_HEART_RUNNING) {
            break;
        }
        uint32_t current_overruns = bsp_audio_rx_overruns();
        if (current_overruns != rx_overruns) {
            rx_overruns = current_overruns;
            bool had_rate = detector->diagnostics.candidate_bpm || detector->diagnostics.stable_bpm;
            restart_heart_analysis(detector, &observations);
            gain.clipped_seconds = gain.quiet_seconds = 0;
            if (had_rate) {
                publish_heart_diagnostics(detector);
            }
        } else if (warmup_chunks) {
            if (!--warmup_chunks) {
                // Count the first complete minute from the end of microphone warm-up.
                last_record_us = at;
                if (start_full_session) {
                    movement_heart_session_t session;
                    movement_heart_session_begin(&session, at);
                    deadline_us = session.end_us;
                    portENTER_CRITICAL(&s_signal_lock);
                    if (movement_sound_heart_state() == MOVEMENT_SOUND_HEART_RUNNING) {
                        s_heart_deadline_us = deadline_us;
                    }
                    portEXIT_CRITICAL(&s_signal_lock);
                }
            }
        } else if (discard_chunks) {
            --discard_chunks;
        } else {
            unsigned requested_rate = atomic_load_explicit(&s_heart_analysis_rate, memory_order_relaxed);
            if (requested_rate != analysis_rate && !detector->frame_samples) {
                // Switch at a complete frame boundary and keep the current minute's measured beats.
                analysis_rate = requested_rate;
                movement_heart_set_analysis_rate(detector, analysis_rate);
                reset_heart_movement_rate(&observations);
                publish_heart_diagnostics(detector);
            }
            // Keep draining RX and advancing the analysis clock while masking our own prompt.
            if (muted_chunks) {
                memset(pcm, 0, sizeof(pcm));
            }
            detector->minute.minimum_coverage_seconds = atomic_load_explicit(&s_heart_min_coverage_seconds,
                                                                             memory_order_relaxed);
            int bpm = movement_heart_push(detector, pcm, CHUNK_SAMPLES);
            observe_heart_movement(&observations, detector, bpm);
            movement_heart_minute_t minute;
            if (movement_heart_take_minute(detector, &minute)) {
                settle_heart_movement(&observations, detector);
                // Host audio and the device clock can advance at different speeds in the simulator.
                last_record_us = movement_heart_minute_record_time(last_record_us, at);
                publish_heart_minute(&observations, detector, last_record_us, minute);
            }
            bool new_second = detector->diagnostics.seconds != reported_seconds;
            if (new_second && !muted_chunks) {
                unsigned before = gain.db;
                movement_heart_gain_update(&gain, &detector->diagnostics);
                if (gain.db != before) {
                    if (!set_heart_gain(gain.db)) {
                        return false;
                    }
                    // Drain queued samples at the previous gain before confirming a new rhythm.
                    discard_chunks = DRAIN_CHUNKS;
                    restart_heart_analysis(detector, &observations);
                }
            }
            bool meter_changed = new_second || detector->diagnostics.analyzed_windows != reported_windows;
            if (meter_changed) {
                reported_seconds = detector->diagnostics.seconds;
                reported_windows = detector->diagnostics.analyzed_windows;
                publish_heart_diagnostics(detector);
            }
            if (detector->waveform.count && at >= next_waveform_at) {
                publish_heart_waveform(detector);
                next_waveform_at = at + HEART_WAVEFORM_REFRESH_US;
            }
        }
        settle_heart_movement(&observations, detector);
        if (muted_chunks) {
            if (feedback_chunk < feedback_chunks) {
                if (write_tone_chunk(feedback.sound, feedback_chunk, pcm) == ESP_OK) {
                    ++feedback_chunk;
                } else {
                    ESP_LOGW(TAG, "Recording tone failed during monitoring");
                    feedback_chunk = feedback_chunks;
                }
            }
            --muted_chunks;
        }
    }
    return true;
}

static void capture_heart(QueueHandle_t requests, sound_request_t request)
{
    bool success = true;
    if (esp_timer_get_time() < request.deadline_us && movement_sound_heart_state() == MOVEMENT_SOUND_HEART_RUNNING) {
        movement_heart_detector_t *detector = calloc(1, sizeof(*detector));
        success = detector && sample_heart(requests, detector, request.deadline_us, request.start_full_session);
        if (detector) {
            settle_heart_estimate_tail(false);
            publish_heart_diagnostics(detector);
            publish_heart_waveform(detector);
            suspend_audio();
            free(detector);
        }
    }
    int expected = MOVEMENT_SOUND_HEART_RUNNING;
    int state = success ? MOVEMENT_SOUND_HEART_IDLE : MOVEMENT_SOUND_HEART_ERROR;
    if (!atomic_compare_exchange_strong(&s_heart_state, &expected, state)) {
        atomic_store(&s_heart_state, MOVEMENT_SOUND_HEART_IDLE);
    }
}

static void sound_task(void *context)
{
    QueueHandle_t requests = context;
    sound_request_t request;
    for (;;) {
        if (xQueueReceive(requests, &request, portMAX_DELAY) == pdTRUE) {
            if (request.sound == SOUND_HEART_CHECK) {
                capture_heart(requests, request);
            } else {
                play_tones(requests, request);
            }
        }
    }
}

static bool queue_request(sound_request_t request)
{
    if (!s_requests) {
        s_requests = xQueueCreate(SOUND_QUEUE_LENGTH, sizeof(sound_request_t));
        if (!s_requests) {
            ESP_LOGW(TAG, "Could not allocate audio queue");
            return false;
        }
        if (xTaskCreate(sound_task, "movement_sound", 4096, s_requests, SOUND_TASK_PRIORITY, NULL) != pdPASS) {
            vQueueDelete(s_requests);
            s_requests = NULL;
            ESP_LOGW(TAG, "Could not start audio task");
            return false;
        }
    }
    // Only the app task submits requests. Leave room for an end-of-session tone.
    if (request.sound != SOUND_HEART_STOPPED && uxQueueSpacesAvailable(s_requests) <= 1) {
        return false;
    }
    return xQueueSend(s_requests, &request, 0) == pdTRUE;
}

void movement_sound_saved(uint8_t volume)
{
    if (volume) {
        queue_request((sound_request_t){.sound = SOUND_SAVED, .volume = volume});
    }
}

void movement_sound_blocked(uint8_t volume)
{
    if (volume) {
        queue_request((sound_request_t){.sound = SOUND_BLOCKED, .volume = volume});
    }
}

void movement_sound_set_heart_settings(uint8_t analyses_per_second, uint8_t movement_min_bpm,
                                       uint8_t minimum_coverage_seconds)
{
    atomic_store_explicit(&s_heart_movement_min_bpm, movement_min_bpm, memory_order_relaxed);
    atomic_store_explicit(&s_heart_analysis_rate, analyses_per_second, memory_order_relaxed);
    atomic_store_explicit(&s_heart_min_coverage_seconds, minimum_coverage_seconds, memory_order_relaxed);
}

bool movement_sound_start_heart_check(int64_t deadline_us, bool start_full_session)
{
    movement_sound_heart_state_t state = movement_sound_heart_state();
    if (state == MOVEMENT_SOUND_HEART_RUNNING || state == MOVEMENT_SOUND_HEART_STOPPING) {
        return false;
    }
    reset_heart_signal(false);
    atomic_store(&s_heart_state, MOVEMENT_SOUND_HEART_RUNNING);
    if (!queue_request((sound_request_t){.sound = SOUND_HEART_CHECK, .start_full_session = start_full_session,
                                        .deadline_us = deadline_us})) {
        atomic_store(&s_heart_state, MOVEMENT_SOUND_HEART_ERROR);
        return false;
    }
    return true;
}

void movement_sound_cancel_heart_check(void)
{
    // Order cancellation with the publication that completes the first warm-up.
    portENTER_CRITICAL(&s_signal_lock);
    int expected = MOVEMENT_SOUND_HEART_RUNNING;
    atomic_compare_exchange_strong(&s_heart_state, &expected, MOVEMENT_SOUND_HEART_STOPPING);
    portEXIT_CRITICAL(&s_signal_lock);
}

void movement_sound_heart_stopped(uint8_t volume)
{
    if (volume) {
        queue_request((sound_request_t){.sound = SOUND_HEART_STOPPED, .volume = volume});
    }
}

void movement_sound_clear_heart_signal(void)
{
    reset_heart_signal(true);
}

movement_sound_heart_state_t movement_sound_heart_state(void)
{
    return (movement_sound_heart_state_t)atomic_load(&s_heart_state);
}

int64_t movement_sound_heart_deadline(void)
{
    portENTER_CRITICAL(&s_signal_lock);
    int64_t deadline = s_heart_deadline_us;
    portEXIT_CRITICAL(&s_signal_lock);
    return deadline;
}

movement_heart_diagnostics_t movement_sound_heart_diagnostics(void)
{
    portENTER_CRITICAL(&s_signal_lock);
    movement_heart_diagnostics_t diagnostics = s_diagnostics;
    portEXIT_CRITICAL(&s_signal_lock);
    return diagnostics;
}

bool movement_sound_read_heart_waveform(movement_heart_waveform_t *waveform, uint32_t *revision)
{
    portENTER_CRITICAL(&s_signal_lock);
    bool changed = *revision != s_waveform_revision;
    if (changed) {
        *waveform = s_waveform;
        *revision = s_waveform_revision;
    }
    portEXIT_CRITICAL(&s_signal_lock);
    return changed;
}

bool movement_sound_take_heart_estimate(int64_t cutoff_us, movement_heart_estimate_t *estimate)
{
    bool taken = false;
    portENTER_CRITICAL(&s_signal_lock);
    if (s_heart_estimate_count) {
        const movement_heart_estimate_t *head = &s_heart_estimates[s_heart_estimate_head];
        bool waiting = s_heart_estimate_count == 1 && s_heart_estimate_tail_waiting &&
                       movement_sound_heart_state() == MOVEMENT_SOUND_HEART_RUNNING;
        if (!waiting && head->at_us <= cutoff_us && head->at_us <= s_heart_record_cutoff_us) {
            *estimate = *head;
            s_heart_estimate_head = (s_heart_estimate_head + 1) % HEART_ESTIMATE_QUEUE_LENGTH;
            if (!--s_heart_estimate_count) {
                s_heart_estimate_tail_waiting = false;
            }
            taken = true;
        }
    }
    portEXIT_CRITICAL(&s_signal_lock);
    return taken;
}
