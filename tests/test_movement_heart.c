#include "movement_heart.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

typedef enum {
    SILENCE, TONE, SINGLE_PULSE, ISOLATED_PAIR, PAIRED_PULSES, JITTERED_PAIRS,
    PAIRED_PULSES_WEAK_SECOND, QUIET_PAIRED_PULSES, PAIRED_PULSES_WITH_MOTION,
    PAIRED_PULSES_WITH_CLIP, CLIPPED, MISSING_ONE_OF_FIVE, MISSING_ALTERNATE,
    WEAK_ALTERNATE, NOISY_GAP, NOISY_GAP_WITH_SPIKE, SLOW_PAIRS_NEAR_HALF_PERIOD, SLOW_PAIRS_WITH_ECHO,
    SINGLE_PULSE_WITH_ECHO,
} signal_t;

static double pulse(double time, double duration, double hz, double amplitude)
{
    const double turn = 6.283185307179586;
    if (time < 0 || time >= duration) {
        return 0;
    }
    double window = 0.5 * (1 - cos(turn * time / duration));
    return amplitude * window * sin(turn * hz * time);
}

static int feed_samples(movement_heart_detector_t *detector, unsigned total, int bpm, signal_t signal)
{
    static const double beat_delays[] = {0.15, 0.72, 0.48, 0.04, 0.94, 0.71, 0.36, 0.16,
                                         0.35, 0.89, 0.45, 0.64, 0.07, 0.77, 0.28, 0.13,
                                         0.04, 0.50, 0.31, 0.81, 0.33, 0.57, 0.71, 0.09,
                                         0.29, 0.49, 0.46, 0.91, 0.61, 0.36, 0.68, 0.14};
    int16_t chunk[137];
    uint32_t noise = 129;
    int estimate = 0;
    for (unsigned base = 0; base < total; base += 137) {
        unsigned count = total - base < 137 ? total - base : 137;
        for (unsigned i = 0; i < count; ++i) {
            double time = (double)(base + i) / MOVEMENT_HEART_PCM_HZ;
            const double period = 60.0 / bpm;
            double phase = fmod(time, period);
            double value = 0;
            switch (signal) {
            case SILENCE:
                break;
            case TONE:
                value = 2500 * sin(6.283185307179586 * 60 * time);
                break;
            case SINGLE_PULSE:
                value = pulse(phase, 0.038, 52, 2600);
                break;
            case SINGLE_PULSE_WITH_ECHO:
                noise = noise * UINT32_C(1664525) + UINT32_C(1013904223);
                value = pulse(phase, 0.050, 52, 2600) + 0.55 * pulse(phase - 0.135, 0.050, 52, 2600) +
                        ((int)(noise >> 24) - 128) / 4.0;
                break;
            case ISOLATED_PAIR:
                value = pulse(time - 2.5, 0.050, 52, 2600) + pulse(time - 2.635, 0.032, 78, 1800);
                break;
            case PAIRED_PULSES:
            case JITTERED_PAIRS:
            case PAIRED_PULSES_WEAK_SECOND:
            case QUIET_PAIRED_PULSES:
            case PAIRED_PULSES_WITH_MOTION:
            case PAIRED_PULSES_WITH_CLIP:
            case MISSING_ONE_OF_FIVE:
            case MISSING_ALTERNATE:
            case WEAK_ALTERNATE:
            case NOISY_GAP:
            case NOISY_GAP_WITH_SPIKE:
            case SLOW_PAIRS_WITH_ECHO:
            case SLOW_PAIRS_NEAR_HALF_PERIOD: {
                unsigned beat = (unsigned)(time / period);
                if (signal == JITTERED_PAIRS) {
                    phase -= 0.045 * beat_delays[beat % (sizeof(beat_delays) / sizeof(beat_delays[0]))];
                }
                noise = noise * UINT32_C(1664525) + UINT32_C(1013904223);
                double second_amplitude = signal == PAIRED_PULSES_WEAK_SECOND ? 780 : 1800;
                double second_delay = signal == SLOW_PAIRS_NEAR_HALF_PERIOD ? 0.370 : 0.135;
                double strength = signal == WEAK_ALTERNATE && beat % 2 ? 0.30 : 1;
                if ((signal == MISSING_ONE_OF_FIVE && beat % 5 == 0) ||
                    (signal == MISSING_ALTERNATE && beat % 2 == 0) ||
                    (signal == NOISY_GAP && time >= 10 && time < 15) ||
                    (signal == NOISY_GAP_WITH_SPIKE && time >= 66)) {
                    strength = 0;
                }
                if (signal == SLOW_PAIRS_WITH_ECHO) {
                    second_delay = bpm == 80 ? 0.50 * period : 0.54 * period;
                    second_amplitude = 1560;
                }
                value = strength * (pulse(phase, 0.050, 52, 2600) +
                                    pulse(phase - second_delay, 0.032, 78, second_amplitude));
                double background = (int)(noise >> 24) - 128;
                if (signal == SLOW_PAIRS_WITH_ECHO) {
                    double delay = bpm == 80 ? 0.080 : 0.100;
                    value += 0.65 * (pulse(phase - delay, 0.050, 52, 2600) +
                                     pulse(phase - delay - second_delay, 0.032, 78, second_amplitude));
                    background /= 4;
                }
                if (signal == NOISY_GAP_WITH_SPIKE) {
                    value += pulse(time - 67.5, 0.050, 52, 1700);
                    background /= 4;
                }
                value += background;
                if (signal == QUIET_PAIRED_PULSES) {
                    value /= 160;
                }
                if (signal == PAIRED_PULSES_WITH_MOTION) {
                    value += pulse(time - 17.0, 0.62, 11, 1800);
                }
                if (signal == PAIRED_PULSES_WITH_CLIP && time >= 1.1 && time < 1.12) {
                    value = (base + i) % 2 ? INT16_MIN : INT16_MAX;
                }
                break;
            }
            case CLIPPED:
                value = phase < 0.04 ? INT16_MAX : pulse(phase - 0.135, 0.032, 78, 1800);
                break;
            }
            chunk[i] = (int16_t)value;
        }
        int result = movement_heart_push(detector, chunk, count);
        if (result) {
            estimate = result;
        }
    }
    return estimate;
}

static int feed(movement_heart_detector_t *detector, unsigned seconds, int bpm, signal_t signal)
{
    return feed_samples(detector, seconds * MOVEMENT_HEART_PCM_HZ, bpm, signal);
}

static void test_stable_estimates(void)
{
    const int rates[] = {118, 145, 184};
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        movement_heart_detector_t detector = {0};
        int result = feed(&detector, 12, rates[i], PAIRED_PULSES);
        assert(result > 0 && abs(result - rates[i]) <= 2);
        assert(detector.diagnostics.seconds == 12 && detector.diagnostics.input_peak > 1000);
        assert(detector.diagnostics.band_mean > 0 && !detector.diagnostics.clipped_samples);
        assert(!movement_heart_take_suspected_movement(&detector));
        assert(abs(detector.diagnostics.candidate_bpm - rates[i]) <= 2);
        assert(detector.diagnostics.agreeing_windows >= MOVEMENT_HEART_REQUIRED_WINDOWS);
        assert(detector.diagnostics.paired_windows >= MOVEMENT_HEART_REQUIRED_PAIRS);
    }
}

static void test_overlapping_analysis(void)
{
    const unsigned rates[] = {1, 2, 3, 4, 5};
    for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        unsigned rate = rates[i];
        movement_heart_detector_t detector = {0};
        if (rate != MOVEMENT_HEART_ANALYSIS_RATE_DEFAULT) {
            movement_heart_set_analysis_rate(&detector, rate);
        }
        assert(!feed(&detector, 6, 145, PAIRED_PULSES));
        assert(detector.diagnostics.analyzed_windows == 2 * rate + 1);
        assert(detector.diagnostics.candidate_bpm == 145 && detector.diagnostics.agreeing_windows == 1);
        assert(abs(feed(&detector, 4, 145, PAIRED_PULSES) - 145) <= 2);
        assert(detector.diagnostics.analyzed_windows == 6 * rate + 1);
        assert(detector.diagnostics.agreeing_windows == 2);
        assert(abs(feed(&detector, 2, 145, PAIRED_PULSES) - 145) <= 2);
        assert(detector.diagnostics.analyzed_windows == 8 * rate + 1);
    }

    movement_heart_detector_t quiet = {0};
    assert(!feed(&quiet, 6, 145, SILENCE) && quiet.diagnostics.analyzed_windows == 5);

    movement_heart_detector_t weak = {0};
    assert(abs(feed(&weak, 16, 145, PAIRED_PULSES_WEAK_SECOND) - 145) <= 2);
    assert(!movement_heart_take_suspected_movement(&weak));
}

static void test_quiet_heart_sounds(void)
{
    movement_heart_detector_t quiet = {0};
    assert(abs(feed(&quiet, 12, 145, QUIET_PAIRED_PULSES) - 145) <= 2);
    assert(quiet.diagnostics.band_mean == 1);
    assert(!movement_heart_take_suspected_movement(&quiet));
}

static void test_inferred_beat_between_observations(void)
{
    movement_heart_detector_t detector = {0};
    assert(feed(&detector, 20, 145, MISSING_ONE_OF_FIVE) == 145);
    assert(detector.diagnostics.stable_bpm == 145 && detector.diagnostics.inferred_beats == 1);
    movement_heart_reset_analysis(&detector);
    assert(!detector.diagnostics.inferred_beats);
}

static void test_alternating_strength_keeps_the_correct_rate(void)
{
    movement_heart_detector_t weak = {0};
    assert(feed(&weak, 16, 145, WEAK_ALTERNATE) == 145);
    assert(!weak.diagnostics.inferred_beats);

    movement_heart_detector_t missing = {0};
    assert(!feed(&missing, 24, 145, MISSING_ALTERNATE));
    assert(!missing.diagnostics.inferred_beats);

    movement_heart_detector_t slow = {0};
    assert(!feed(&slow, 24, 75, SLOW_PAIRS_NEAR_HALF_PERIOD));
}

static void test_heart_rate_stops_when_only_background_remains(void)
{
    movement_heart_detector_t detector = {0};
    assert(feed(&detector, 11, 145, NOISY_GAP) == 145);
    assert(detector.diagnostics.stable_bpm == 0 && detector.diagnostics.inferred_beats == 0);

    detector = (movement_heart_detector_t){0};
    assert(feed(&detector, 24, 145, NOISY_GAP) == 145);
    assert(detector.diagnostics.stable_bpm == 145);
}

static void test_isolated_pulse_cannot_reconfirm_an_old_rate(void)
{
    movement_heart_detector_t detector = {0};
    // The spike arrives just before the next regular save would be due.
    assert(feed(&detector, 68, 145, NOISY_GAP_WITH_SPIKE) == 145);
    assert(!detector.diagnostics.candidate_bpm && !detector.diagnostics.stable_bpm);
}

static void test_echoes_cannot_double_a_slower_rhythm(void)
{
    movement_heart_detector_t echo = {0};
    assert(!feed(&echo, 20, 80, SLOW_PAIRS_WITH_ECHO));

    echo = (movement_heart_detector_t){0};
    assert(!feed(&echo, 20, 75, SLOW_PAIRS_WITH_ECHO));
}

static void test_clear_pairs_confirm_earlier(void)
{
    movement_heart_detector_t clear = {0};
    assert(abs(feed(&clear, 8, 145, PAIRED_PULSES) - 145) <= 2);
    assert(clear.diagnostics.analyzed_windows == 9);
    assert(clear.diagnostics.agreeing_windows == MOVEMENT_HEART_REQUIRED_CLEAR_WINDOWS);

    movement_heart_detector_t irregular = {0};
    assert(!feed(&irregular, 8, 145, JITTERED_PAIRS));
    assert(irregular.diagnostics.agreeing_windows == MOVEMENT_HEART_REQUIRED_CLEAR_WINDOWS);
    assert(irregular.diagnostics.paired_windows == MOVEMENT_HEART_REQUIRED_PAIRS);

    irregular = (movement_heart_detector_t){0};
    assert(abs(feed(&irregular, 12, 145, JITTERED_PAIRS) - 145) <= 2);
    assert(irregular.diagnostics.agreeing_windows == MOVEMENT_HEART_REQUIRED_WINDOWS);
}

static void test_waveform_rolls_in_time_order(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_waveform_t waveform = {0};
    movement_heart_copy_waveform(&detector, &waveform);
    assert(waveform.count == 0);
    assert(!feed(&detector, 6, 145, SILENCE));
    assert(!feed(&detector, 4, 145, PAIRED_PULSES));
    movement_heart_copy_waveform(&detector, &waveform);
    assert(waveform.count == MOVEMENT_HEART_WAVEFORM_POINTS);
    unsigned heart_peak = 0, low_peak = 0;
    for (unsigned i = 0; i < waveform.count; ++i) {
        movement_heart_wave_point_t point = waveform.points[i];
        if (i < waveform.count / 2) {
            assert(point.heart_band == 0 && point.low_band == 0);
        }
        heart_peak = point.heart_band > heart_peak ? point.heart_band : heart_peak;
        low_peak = point.low_band > low_peak ? point.low_band : low_peak;
    }
    assert(heart_peak > 100 && low_peak > 0);
}

static bool estimates_motion(double duration, double hz, double amplitude)
{
    movement_heart_detector_t detector = {0};
    int16_t pcm[160];
    for (unsigned frame = 0; frame < 650; ++frame) {
        for (unsigned i = 0; i < 160; ++i) {
            double time = (frame * 160 + i) / (double)MOVEMENT_HEART_PCM_HZ;
            double value = pulse(time - 2.5, duration, hz, amplitude);
            pcm[i] = (int16_t)fmax(INT16_MIN, fmin(INT16_MAX, value));
        }
        assert(!movement_heart_push(&detector, pcm, 160));
    }
    return movement_heart_take_suspected_movement(&detector);
}

static void test_movement_candidates(void)
{
    assert(estimates_motion(0.62, 11, 42));
    assert(estimates_motion(0.62, 11, 600));
    assert(!estimates_motion(0.035, 11, 600));
    assert(!estimates_motion(2.5, 11, 600));
    assert(!estimates_motion(0.62, 80, 600));
    assert(!estimates_motion(0.62, 11, 50000));

    movement_heart_detector_t faster = {0};
    assert(abs(feed(&faster, 25, 154, PAIRED_PULSES_WITH_MOTION) - 154) <= 2);
    assert(movement_heart_take_suspected_movement(&faster));

    movement_heart_detector_t detector = {0};
    assert(abs(feed(&detector, 24, 145, PAIRED_PULSES_WITH_MOTION) - 145) <= 2);
    assert(movement_heart_take_suspected_movement(&detector));
    assert(!movement_heart_take_suspected_movement(&detector));
    assert(detector.diagnostics.seconds == 24);
    assert(abs(feed(&detector, 48, 145, PAIRED_PULSES_WITH_MOTION) - 145) <= 2);
    assert(detector.diagnostics.seconds == 72 && detector.diagnostics.stable_bpm > 0);
    assert(movement_heart_take_suspected_movement(&detector));
    feed(&detector, 1, 145, SILENCE);
    assert(feed(&detector, 3, 145, SILENCE) == 0 && detector.diagnostics.stable_bpm == 0);
}

static void check_movement_at_minute_boundary(bool interrupted_rate)
{
    enum { CHUNK_SAMPLES = 240 };
    const unsigned movement_start_frame = interrupted_rate ? 5900 : 5930;
    const unsigned minute_samples = MOVEMENT_HEART_MINUTE_SECONDS * MOVEMENT_HEART_PCM_HZ;
    movement_heart_detector_t detector = {0};
    uint32_t noise = 129;
    unsigned detection_sample = 0, paired_after_gap = 0, minutes = 0;
    for (unsigned base = 0; base < 2 * minute_samples; base += CHUNK_SAMPLES) {
        int16_t pcm[CHUNK_SAMPLES];
        for (unsigned i = 0; i < CHUNK_SAMPLES; ++i) {
            double time = (base + i) / (double)MOVEMENT_HEART_PCM_HZ;
            double phase = fmod(time, 60.0 / 145);
            double beats = 0;
            if (!interrupted_rate || time < 44.0 || time >= 58.0) {
                beats = pulse(phase, 0.050, 52, 2600) + pulse(phase - 0.135, 0.032, 78, 1800);
            }
            noise = noise * UINT32_C(1664525) + UINT32_C(1013904223);
            pcm[i] = (int16_t)(beats + pulse(time - movement_start_frame / (double)MOVEMENT_HEART_ENVELOPE_HZ,
                                           0.62, 11, 1800) + ((int)(noise >> 24) - 128) / 4.0);
        }
        unsigned end_sample = base + CHUNK_SAMPLES;
        int bpm = movement_heart_push(&detector, pcm, CHUNK_SAMPLES);
        if (interrupted_rate && !paired_after_gap && end_sample > 58 * MOVEMENT_HEART_PCM_HZ &&
            bpm == 145 && detector.diagnostics.paired_windows >= MOVEMENT_HEART_REQUIRED_PAIRS) {
            paired_after_gap = end_sample;
        }

        unsigned start_frame;
        if (movement_heart_take_suspected_movement_at(&detector, &start_frame)) {
            assert(!detection_sample);
            detection_sample = end_sample;
            assert(start_frame >= movement_start_frame && start_frame < movement_start_frame + 10);
            assert(start_frame / MOVEMENT_HEART_MINUTE_FRAMES == 0);
            assert(!movement_heart_has_pending_motion(&detector, 0));
            assert(!movement_heart_take_suspected_movement(&detector));
        }

        movement_heart_minute_t minute;
        if (movement_heart_take_minute(&detector, &minute)) {
            assert(minute.index == minutes && minute.bpm == 145);
            assert(movement_heart_has_pending_motion(&detector, minute.index) == (!minutes && !interrupted_rate));
            assert(!movement_heart_has_pending_motion(&detector, minute.index + 1));
            ++minutes;
        }
    }
    assert(minutes == 2 && detection_sample);
    if (interrupted_rate) {
        assert(detection_sample < minute_samples && paired_after_gap > minute_samples);
        assert(paired_after_gap - detection_sample < 12 * MOVEMENT_HEART_PCM_HZ);
    } else {
        assert(detection_sample > minute_samples && detection_sample < minute_samples + MOVEMENT_HEART_PCM_HZ);
    }
}

static void test_movement_audio_clock_after_reset(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_minute_t minute;
    assert(!feed(&detector, 62, 145, SILENCE));
    assert(movement_heart_take_minute(&detector, &minute) && minute.index == 0);
    movement_heart_reset_analysis(&detector);
    assert(detector.minute.index == 1 && detector.minute.frames == 2 * MOVEMENT_HEART_ENVELOPE_HZ);
    assert(abs(feed(&detector, 24, 145, PAIRED_PULSES_WITH_MOTION) - 145) <= 2);
    unsigned start_frame;
    assert(movement_heart_take_suspected_movement_at(&detector, &start_frame));
    assert(start_frame >= 79 * MOVEMENT_HEART_ENVELOPE_HZ && start_frame < 80 * MOVEMENT_HEART_ENVELOPE_HZ);
}

static void test_non_qualifying_signals(void)
{
    const signal_t rejected[] = {SILENCE, TONE, ISOLATED_PAIR, CLIPPED};
    for (unsigned i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        movement_heart_detector_t detector = {0};
        assert(feed(&detector, 24, 150, rejected[i]) == 0);
    }
    movement_heart_detector_t detector = {0};
    assert(feed(&detector, 24, 75, PAIRED_PULSES) == 0);
}

static void test_clipping_stays_until_it_leaves_the_window(void)
{
    movement_heart_detector_t detector = {0};
    assert(!feed(&detector, 5, 145, PAIRED_PULSES_WITH_CLIP));
    assert(detector.diagnostics.clipped_samples == 0 && detector.diagnostics.candidate_bpm == 0);

    detector = (movement_heart_detector_t){0};
    assert(!feed(&detector, 6, 145, PAIRED_PULSES_WITH_CLIP));
    assert(detector.diagnostics.candidate_bpm == 145);
}

static void test_stability_resets(void)
{
    movement_heart_detector_t detector = {0};
    assert(abs(feed(&detector, 8, 145, PAIRED_PULSES) - 145) <= 2);
    feed(&detector, 1, 145, SILENCE);
    assert(detector.diagnostics.stable_bpm == 0);
    assert(!feed(&detector, 7, 145, SILENCE));
    assert(feed(&detector, 6, 145, PAIRED_PULSES) == 0);
    assert(feed(&detector, 4, 160, PAIRED_PULSES) == 0);
    assert(abs(feed(&detector, 8, 160, PAIRED_PULSES) - 160) <= 2);
}

static void test_sample_gap_restarts_confirmation(void)
{
    movement_heart_detector_t detector = {0};
    assert(feed(&detector, 12, 145, PAIRED_PULSES) == 145);
    unsigned windows = detector.diagnostics.analyzed_windows;
    unsigned points = detector.waveform.count;

    movement_heart_reset_analysis(&detector);

    assert(!detector.diagnostics.candidate_bpm && !detector.diagnostics.stable_bpm);
    assert(detector.diagnostics.analyzed_windows == windows && detector.diagnostics.seconds == 12);
    assert(detector.waveform.count == points);
    assert(!feed(&detector, 6, 145, PAIRED_PULSES));
    assert(feed(&detector, 6, 145, PAIRED_PULSES) == 145);
}

static void test_meter_uses_completed_seconds(void)
{
    static int16_t samples[MOVEMENT_HEART_PCM_HZ];
    movement_heart_detector_t detector = {0};
    samples[100] = INT16_MIN;
    samples[120] = INT16_MAX;
    assert(movement_heart_push(&detector, samples, MOVEMENT_HEART_PCM_HZ / 2) == 0);
    assert(detector.diagnostics.seconds == 0);
    assert(movement_heart_push(&detector, samples + MOVEMENT_HEART_PCM_HZ / 2, MOVEMENT_HEART_PCM_HZ / 2) == 0);
    assert(detector.diagnostics.seconds == 1 && detector.diagnostics.input_peak == 32768);
    assert(detector.diagnostics.clipped_samples == 2 && detector.diagnostics.band_mean > 0);
    samples[100] = samples[120] = 0;
    assert(movement_heart_push(&detector, samples, MOVEMENT_HEART_PCM_HZ) == 0);
    assert(detector.diagnostics.seconds == 2 && detector.diagnostics.input_peak == 0);
    assert(detector.diagnostics.clipped_samples == 0);
}

static void test_gain_steps_after_sustained_changes(void)
{
    movement_heart_gain_t gain = {.db = MOVEMENT_HEART_MAX_GAIN_DB};
    const movement_heart_diagnostics_t clipped = {.input_peak = 32768, .clipped_samples = 160};
    const movement_heart_diagnostics_t normal = {.input_peak = 18000};
    const movement_heart_diagnostics_t quiet = {.input_peak = 12000};

    movement_heart_gain_update(&gain, &clipped);
    movement_heart_gain_update(&gain, &normal);
    movement_heart_gain_update(&gain, &clipped);
    assert(gain.db == 42);
    movement_heart_gain_update(&gain, &clipped);
    assert(gain.db == 36);
    movement_heart_gain_update(&gain, &clipped);
    movement_heart_gain_update(&gain, &clipped);
    assert(gain.db == 30);
    for (unsigned i = 0; i < 10; ++i) {
        movement_heart_gain_update(&gain, &clipped);
        movement_heart_gain_update(&gain, &normal);
        assert(gain.db == 30);
    }
    for (unsigned i = 0; i < 7; ++i) {
        movement_heart_gain_update(&gain, &quiet);
        assert(gain.db == 30);
    }
    movement_heart_gain_update(&gain, &normal);
    for (unsigned i = 0; i < 7; ++i) {
        movement_heart_gain_update(&gain, &quiet);
        assert(gain.db == 30);
    }
    movement_heart_gain_update(&gain, &quiet);
    assert(gain.db == 36);
    for (unsigned i = 0; i < 8; ++i) {
        movement_heart_gain_update(&gain, &quiet);
    }
    assert(gain.db == 42);
}

static void test_hour_session(void)
{
    const int64_t start = INT64_C(9000000);
    const int64_t second = INT64_C(1000000);
    const int64_t minute = 60 * second;
    movement_heart_session_t session = {0};
    assert(movement_heart_session_seconds_left(&session, start) == 0);

    movement_heart_session_begin(&session, start);
    assert(session.end_us == start + 60 * minute);
    assert(movement_heart_session_seconds_left(&session, start + second - 1) == 3600);
    assert(movement_heart_session_seconds_left(&session, start + second) == 3599);
    for (unsigned i = 0; i < 60; ++i) {
        const int64_t due = start + i * minute;
        assert(movement_heart_session_seconds_left(&session, due) == (60 - i) * 60);
    }
    assert(movement_heart_session_seconds_left(&session, session.end_us - 1) == 1);
    assert(movement_heart_session_seconds_left(&session, session.end_us) == 0);

    movement_heart_session_begin(&session, start);
    const int64_t paused_at = start + 13 * minute + 1;
    const int64_t continue_at = paused_at + 100 * minute;
    assert(movement_heart_session_pause(&session, paused_at));
    assert(movement_heart_session_seconds_left(&session, continue_at) == 47 * 60);
    movement_heart_session_resume(&session, continue_at);
    assert(movement_heart_session_seconds_left(&session, continue_at + second - 2) == 47 * 60);
    assert(movement_heart_session_seconds_left(&session, continue_at + second - 1) == 47 * 60 - 1);
    assert(session.end_us == continue_at + 47 * minute - 1);
    assert(!movement_heart_session_pause(&session, session.end_us));
}

static void test_minute_record_time_uses_both_clocks(void)
{
    const int64_t start = INT64_C(9000000);
    const int64_t second = INT64_C(1000000);
    const int64_t minute = 60 * second;
    int64_t first = movement_heart_minute_record_time(start, start + 57 * second);
    assert(first == start + minute);
    int64_t second_record = movement_heart_minute_record_time(first, start + 114 * second);
    assert(second_record == start + 2 * minute);

    // Late audio waits for its full minute, and later records stay at least one minute apart.
    int64_t late_audio = second_record + 62 * second;
    int64_t late = movement_heart_minute_record_time(second_record, late_audio);
    assert(late == late_audio);
    assert(movement_heart_minute_record_time(late, late + 58 * second) == late + minute);
}

static void test_full_minute_with_inferred_beats(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_minute_t minute;
    unsigned samples = MOVEMENT_HEART_MINUTE_SECONDS * MOVEMENT_HEART_PCM_HZ;
    assert(feed_samples(&detector, samples - 1, 145, MISSING_ONE_OF_FIVE) == 145);
    assert(!movement_heart_take_minute(&detector, &minute));
    const int16_t last = 0;
    movement_heart_push(&detector, &last, 1);
    assert(movement_heart_take_minute(&detector, &minute) && abs(minute.bpm - 145) <= 2 && minute.inferred);
    assert(!movement_heart_take_minute(&detector, &minute));
}

static void test_minute_uses_both_halves(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_minute_t minute;
    assert(feed(&detector, 30, 130, PAIRED_PULSES) == 130);
    assert(!movement_heart_take_minute(&detector, &minute));
    movement_heart_reset_analysis(&detector);
    assert(feed(&detector, 30, 160, PAIRED_PULSES) == 160);
    assert(movement_heart_take_minute(&detector, &minute) && abs(minute.bpm - 145) <= 2);
}

static void test_analysis_rate_change_keeps_the_current_minute(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_minute_t minute;
    assert(feed(&detector, 30, 130, PAIRED_PULSES) == 130);
    unsigned previous_windows = detector.diagnostics.analyzed_windows;
    movement_heart_set_analysis_rate(&detector, 3);
    assert(detector.diagnostics.seconds == 30 && detector.diagnostics.stable_bpm == 0);
    assert(detector.waveform.count == MOVEMENT_HEART_WAVEFORM_POINTS);
    assert(!feed(&detector, 4, 160, PAIRED_PULSES));
    assert(detector.diagnostics.analyzed_windows == previous_windows + 1);
    assert(feed(&detector, 25, 160, PAIRED_PULSES) == 160);
    assert(detector.diagnostics.analyzed_windows == previous_windows + 76);
    assert(!movement_heart_take_minute(&detector, &minute));
    feed(&detector, 1, 160, PAIRED_PULSES);
    assert(movement_heart_take_minute(&detector, &minute) && abs(minute.bpm - 145) <= 2);
    assert(!movement_heart_take_minute(&detector, &minute));
}

static void test_three_analyses_span_one_second(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_set_analysis_rate(&detector, 3);
    feed(&detector, 4, 145, SILENCE);
    assert(detector.diagnostics.analyzed_windows == 1);
    const unsigned samples_per_frame = MOVEMENT_HEART_PCM_HZ / MOVEMENT_HEART_ENVELOPE_HZ;
    feed_samples(&detector, 33 * samples_per_frame, 145, SILENCE);
    assert(detector.diagnostics.analyzed_windows == 1);
    feed_samples(&detector, samples_per_frame, 145, SILENCE);
    assert(detector.diagnostics.analyzed_windows == 2);
    feed_samples(&detector, 33 * samples_per_frame, 145, SILENCE);
    assert(detector.diagnostics.analyzed_windows == 3);
    feed_samples(&detector, 33 * samples_per_frame, 145, SILENCE);
    assert(detector.diagnostics.analyzed_windows == 4 && detector.diagnostics.seconds == 5);
}

static void test_minute_requires_signal_coverage(void)
{
    movement_heart_detector_t detector = {0};
    movement_heart_minute_t minute;
    feed(&detector, 8, 145, PAIRED_PULSES);
    feed(&detector, 52, 145, SILENCE);
    assert(movement_heart_take_minute(&detector, &minute) && !minute.bpm && !minute.inferred);
    feed(&detector, 16, 145, PAIRED_PULSES);
    feed(&detector, 43, 145, SILENCE);
    assert(!movement_heart_take_minute(&detector, &minute));
    feed(&detector, 1, 145, SILENCE);
    assert(movement_heart_take_minute(&detector, &minute) && abs(minute.bpm - 145) <= 2 && !minute.inferred);
}

static void test_minute_uses_saved_coverage_threshold(void)
{
    movement_heart_detector_t detector = {.minute.minimum_coverage_seconds = 48};
    movement_heart_minute_t minute;
    feed(&detector, 20, 145, PAIRED_PULSES);
    feed(&detector, 40, 145, SILENCE);
    assert(movement_heart_take_minute(&detector, &minute) && !minute.bpm);

    feed(&detector, 20, 145, PAIRED_PULSES);
    feed(&detector, 39, 145, SILENCE);
    detector.minute.minimum_coverage_seconds = MOVEMENT_HEART_COVERAGE_SECONDS_DEFAULT;
    assert(!movement_heart_take_minute(&detector, &minute));
    feed(&detector, 1, 145, SILENCE);
    assert(movement_heart_take_minute(&detector, &minute) && abs(minute.bpm - 145) <= 2);
}

static void test_stable_single_pulses_produce_a_minute_estimate(void)
{
    movement_heart_detector_t detector = {0};
    assert(!feed(&detector, 10, 145, SINGLE_PULSE));
    assert(detector.diagnostics.candidate_bpm == 145 && detector.diagnostics.agreeing_windows == 2);
    assert(!detector.diagnostics.paired_windows && !detector.diagnostics.stable_bpm);

    detector = (movement_heart_detector_t){0};
    movement_heart_minute_t minute;
    unsigned samples = MOVEMENT_HEART_MINUTE_SECONDS * MOVEMENT_HEART_PCM_HZ;
    assert(feed_samples(&detector, samples - 1, 145, SINGLE_PULSE) == 145);
    assert(!detector.diagnostics.paired_windows && detector.diagnostics.agreeing_windows == 4);
    assert(!movement_heart_take_minute(&detector, &minute));
    const int16_t last = 0;
    movement_heart_push(&detector, &last, 1);
    assert(movement_heart_take_minute(&detector, &minute) && minute.bpm == 145 && minute.estimated);
}

static void test_unstable_paired_bursts_do_not_add_coverage(void)
{
    movement_heart_detector_t detector = {0};
    for (unsigned i = 0; i < 4; ++i) {
        assert(!feed(&detector, 6, 145, PAIRED_PULSES));
        assert(detector.diagnostics.paired_windows > 0 && !detector.diagnostics.stable_bpm);
        assert(!feed(&detector, 9, 145, SILENCE));
        assert(!detector.minute.covered_frames);
    }
    movement_heart_minute_t minute;
    assert(movement_heart_take_minute(&detector, &minute) && !minute.bpm && !minute.estimated);
}

static void test_delayed_copy_keeps_single_sound_quality(void)
{
    movement_heart_detector_t detector = {0};
    assert(!feed(&detector, 8, 145, SINGLE_PULSE_WITH_ECHO));
    assert(detector.diagnostics.candidate_bpm == 145 && !detector.diagnostics.paired_windows);

    detector = (movement_heart_detector_t){0};
    movement_heart_minute_t minute;
    assert(feed(&detector, MOVEMENT_HEART_MINUTE_SECONDS, 145, SINGLE_PULSE_WITH_ECHO) == 145);
    assert(movement_heart_take_minute(&detector, &minute) && minute.bpm == 145 && minute.estimated && !minute.inferred);
}

int main(void)
{
    test_stable_estimates();
    test_non_qualifying_signals();
    test_clipping_stays_until_it_leaves_the_window();
    test_overlapping_analysis();
    test_quiet_heart_sounds();
    test_inferred_beat_between_observations();
    test_alternating_strength_keeps_the_correct_rate();
    test_heart_rate_stops_when_only_background_remains();
    test_isolated_pulse_cannot_reconfirm_an_old_rate();
    test_echoes_cannot_double_a_slower_rhythm();
    test_clear_pairs_confirm_earlier();
    test_waveform_rolls_in_time_order();
    test_stability_resets();
    test_sample_gap_restarts_confirmation();
    test_meter_uses_completed_seconds();
    test_gain_steps_after_sustained_changes();
    test_hour_session();
    test_minute_record_time_uses_both_clocks();
    test_full_minute_with_inferred_beats();
    test_minute_uses_both_halves();
    test_analysis_rate_change_keeps_the_current_minute();
    test_three_analyses_span_one_second();
    test_minute_requires_signal_coverage();
    test_minute_uses_saved_coverage_threshold();
    test_stable_single_pulses_produce_a_minute_estimate();
    test_delayed_copy_keeps_single_sound_quality();
    test_unstable_paired_bursts_do_not_add_coverage();
    test_movement_candidates();
    check_movement_at_minute_boundary(false);
    check_movement_at_minute_boundary(true);
    test_movement_audio_clock_after_reset();
    puts("Heart analysis cadence, complete-minute rates, weak pulses, waveforms and movement candidates: PASS");
}
