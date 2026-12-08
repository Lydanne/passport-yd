#pragma once

#include "movement_heart.h"

#include <stdbool.h>
#include <stdint.h>

// Queue feedback from the app task. Zero volume leaves the speaker silent.
void movement_sound_saved(uint8_t volume);
void movement_sound_blocked(uint8_t volume);

typedef enum {
    MOVEMENT_SOUND_HEART_IDLE,
    MOVEMENT_SOUND_HEART_RUNNING,
    MOVEMENT_SOUND_HEART_STOPPING,
    MOVEMENT_SOUND_HEART_ERROR,
} movement_sound_heart_state_t;

typedef struct {
    int64_t at_us; // Earliest record time on the device's monotonic clock.
    uint8_t bpm;
    bool inferred;
    bool estimated;
    bool suspected_movement;
} movement_heart_estimate_t;

// Called by the app task. The same worker owns capture and tone playback.
void movement_sound_set_heart_settings(uint8_t analyses_per_second, uint8_t movement_min_bpm,
                                       uint8_t minimum_coverage_seconds);
// A new full session sets its own deadline after warm-up, using the supplied deadline until then.
bool movement_sound_start_heart_check(int64_t deadline_us, bool start_full_session);
void movement_sound_cancel_heart_check(void);
void movement_sound_heart_stopped(uint8_t volume);
void movement_sound_clear_heart_signal(void);
movement_sound_heart_state_t movement_sound_heart_state(void);
// Returns zero until the current full session has finished warming up.
int64_t movement_sound_heart_deadline(void);
movement_heart_diagnostics_t movement_sound_heart_diagnostics(void);
// Copy only when a newer waveform has been published.
bool movement_sound_read_heart_waveform(movement_heart_waveform_t *waveform, uint32_t *revision);
// Consume a due minute up to the capture failure time. A pending movement can defer it while capturing.
bool movement_sound_take_heart_estimate(int64_t cutoff_us, movement_heart_estimate_t *estimate);
