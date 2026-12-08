#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    MOVEMENT_HEART_PCM_HZ = 16000,
    MOVEMENT_HEART_ENVELOPE_HZ = 100,
    MOVEMENT_HEART_WINDOW_SECONDS = 4,
    MOVEMENT_HEART_WINDOW = MOVEMENT_HEART_WINDOW_SECONDS * MOVEMENT_HEART_ENVELOPE_HZ,
    MOVEMENT_HEART_ANALYSIS_RATE_MIN = 1,
    MOVEMENT_HEART_ANALYSIS_RATE_DEFAULT = 2,
    MOVEMENT_HEART_ANALYSIS_RATE_MAX = 5,
    MOVEMENT_HEART_MAX_WINDOW_TRACKS = MOVEMENT_HEART_WINDOW_SECONDS * MOVEMENT_HEART_ANALYSIS_RATE_MAX,
    MOVEMENT_HEART_MIN_BPM = 115,
    MOVEMENT_HEART_MAX_BPM = 190,
    MOVEMENT_HEART_RECENT_WINDOWS = 4,
    MOVEMENT_HEART_REQUIRED_WINDOWS = 3,
    MOVEMENT_HEART_REQUIRED_CLEAR_WINDOWS = 2,
    MOVEMENT_HEART_REQUIRED_PAIRS = 2,
    MOVEMENT_LEGACY_HEART_CAPACITY = 24,
    MOVEMENT_HEART_HISTORY_ROWS = 6,
    MOVEMENT_HEART_TREND_POINTS = 12,
    MOVEMENT_HEART_SESSION_MINUTES = 60,
    MOVEMENT_HEART_MINUTE_SECONDS = 60,
    MOVEMENT_HEART_MINUTE_FRAMES = MOVEMENT_HEART_MINUTE_SECONDS * MOVEMENT_HEART_ENVELOPE_HZ,
    MOVEMENT_HEART_COVERAGE_SECONDS_MIN = 5,
    MOVEMENT_HEART_COVERAGE_SECONDS_DEFAULT = 10,
    MOVEMENT_HEART_COVERAGE_SECONDS_MAX = 55,
    MOVEMENT_HEART_WAVEFORM_HZ = 20,
    MOVEMENT_HEART_WAVEFORM_SECONDS = 8,
    MOVEMENT_HEART_WAVEFORM_POINTS = MOVEMENT_HEART_WAVEFORM_HZ * MOVEMENT_HEART_WAVEFORM_SECONDS,
    MOVEMENT_HEART_MAX_GAIN_DB = 42,
};

static inline bool movement_heart_analysis_rate_valid(unsigned rate)
{
    return rate >= MOVEMENT_HEART_ANALYSIS_RATE_MIN && rate <= MOVEMENT_HEART_ANALYSIS_RATE_MAX;
}

static inline bool movement_heart_coverage_seconds_valid(unsigned seconds)
{
    return seconds >= MOVEMENT_HEART_COVERAGE_SECONDS_MIN && seconds <= MOVEMENT_HEART_COVERAGE_SECONDS_MAX;
}

typedef struct {
    int64_t end_us, paused_us;
} movement_heart_session_t;

// The session clock is monotonic. A disabled or expired session has zero minutes left.
void movement_heart_session_begin(movement_heart_session_t *session, int64_t now_us);
bool movement_heart_session_pause(movement_heart_session_t *session, int64_t now_us);
void movement_heart_session_resume(movement_heart_session_t *session, int64_t now_us);
unsigned movement_heart_session_seconds_left(const movement_heart_session_t *session, int64_t now_us);
// Schedule a completed audio minute at least one timer minute after capture started or the previous record.
int64_t movement_heart_minute_record_time(int64_t previous_us, int64_t audio_ready_us);

typedef struct {
    unsigned analyzed_windows;
    uint16_t seconds;
    uint16_t input_peak, band_mean, clipped_samples;
    uint8_t candidate_bpm, stable_bpm, agreeing_windows, paired_windows;
    uint8_t inferred_beats;
} movement_heart_diagnostics_t;

typedef struct {
    unsigned db, clipped_seconds, quiet_seconds;
} movement_heart_gain_t;

// Update once per completed second of captured audio.
void movement_heart_gain_update(movement_heart_gain_t *gain, const movement_heart_diagnostics_t *meter);

typedef struct {
    uint16_t heart_band, low_band;
} movement_heart_wave_point_t;

typedef struct {
    movement_heart_wave_point_t points[MOVEMENT_HEART_WAVEFORM_POINTS];
    unsigned count;
} movement_heart_waveform_t;

typedef struct {
    uint8_t bpm;
    bool paired;
    bool clear_pair;
} movement_heart_candidate_t;

typedef struct {
    uint8_t bpm;
    bool inferred;
    bool estimated;
    unsigned index; // Zero-based completed audio minute.
} movement_heart_minute_t;

typedef struct {
    float highpass[2];
    float lowpass[2];
    float notch_50[2];
    float notch_60[2];
    float smoothed[2];
    float smoothed_difference[2];
    float envelope[MOVEMENT_HEART_WINDOW];
    uint8_t band_shape[MOVEMENT_HEART_WINDOW];
    float frame_energy, frame_difference, previous_band_sample;
    int32_t sample_sum;
    unsigned frame_samples;
    unsigned frame_index;
    unsigned analysis_rate;
    unsigned analysis_phase;
    unsigned clipped_by_interval[MOVEMENT_HEART_MAX_WINDOW_TRACKS];
    unsigned clip_slot;
    movement_heart_candidate_t candidates[MOVEMENT_HEART_RECENT_WINDOWS * MOVEMENT_HEART_MAX_WINDOW_TRACKS];
    unsigned next_candidate, missed_candidates;
    movement_heart_diagnostics_t diagnostics;
    bool suspected_movement;
    unsigned meter_frames, meter_peak, meter_clipped;
    float meter_sum;
    movement_heart_waveform_t waveform;
    movement_heart_wave_point_t wave_peak;
    unsigned wave_next, wave_frames;
    struct {
        uint32_t covered[(MOVEMENT_HEART_MINUTE_FRAMES + 31) / 32];
        unsigned index, frames, covered_frames;
        float cycles;
        movement_heart_minute_t result;
        uint8_t minimum_coverage_seconds; // Zero selects the default for a fresh detector.
        bool used_inference, used_single_sound, ready;
    } minute;
    struct {
        float dc, lowpass, low_sum, residual_sum, baseline;
        unsigned baseline_frames, event_frames, dominant_frames, quiet_frames;
        unsigned event_start_frame, suspected_start_frame;
        bool frame_clipped, event_clipped;
    } motion;
} movement_heart_detector_t;

// Initialize the detector to zero before starting capture. Process every sample
// and return the latest confirmed BPM in the block, or zero if there was none.
int movement_heart_push(movement_heart_detector_t *detector, const int16_t *pcm, size_t count);
// Start a fresh analysis window while preserving captured audio time and minute evidence.
void movement_heart_set_analysis_rate(movement_heart_detector_t *detector, unsigned rate);
// Returns true once per completed audio minute. Zero BPM means insufficient reliable data.
bool movement_heart_take_minute(movement_heart_detector_t *detector, movement_heart_minute_t *minute);
// Reconfirm the rhythm after missing samples while retaining the waveform and counters.
void movement_heart_reset_analysis(movement_heart_detector_t *detector);
bool movement_heart_take_suspected_movement(movement_heart_detector_t *detector);
// Take a qualified movement and optionally return its zero-based start frame at MOVEMENT_HEART_ENVELOPE_HZ.
bool movement_heart_take_suspected_movement_at(movement_heart_detector_t *detector, unsigned *start_frame);
// True while a potentially valid movement from this audio minute still needs to settle.
bool movement_heart_has_pending_motion(const movement_heart_detector_t *detector, unsigned minute_index);
// Copy the most recent measured peaks in time order, oldest first.
void movement_heart_copy_waveform(const movement_heart_detector_t *detector, movement_heart_waveform_t *waveform);
