#include "movement_heart.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SECOND_US INT64_C(1000000)
#define MINUTE_US (MOVEMENT_HEART_MINUTE_SECONDS * SECOND_US)

void movement_heart_session_begin(movement_heart_session_t *session, int64_t now_us)
{
    *session = (movement_heart_session_t){
        .end_us = now_us + MOVEMENT_HEART_SESSION_MINUTES * MINUTE_US,
    };
}

bool movement_heart_session_pause(movement_heart_session_t *session, int64_t now_us)
{
    if (now_us >= session->end_us) {
        return false;
    }
    session->paused_us = session->end_us - now_us;
    session->end_us = 0;
    return true;
}

void movement_heart_session_resume(movement_heart_session_t *session, int64_t now_us)
{
    if (session->paused_us) {
        session->end_us = now_us + session->paused_us;
        session->paused_us = 0;
    }
}

unsigned movement_heart_session_seconds_left(const movement_heart_session_t *session, int64_t now_us)
{
    int64_t left_us = session->paused_us ? session->paused_us : session->end_us - now_us;
    return left_us > 0 ? (unsigned)((left_us + SECOND_US - 1) / SECOND_US) : 0;
}

int64_t movement_heart_minute_record_time(int64_t previous_us, int64_t audio_ready_us)
{
    int64_t due_us = previous_us + MINUTE_US;
    return audio_ready_us < due_us ? due_us : audio_ready_us;
}

enum {
    DECIMATE = 4,
    FRAME_SAMPLES = MOVEMENT_HEART_PCM_HZ / MOVEMENT_HEART_ENVELOPE_HZ,
    FRAMES_PER_MINUTE = MOVEMENT_HEART_MINUTE_FRAMES,
    MIN_LAG = FRAMES_PER_MINUTE / MOVEMENT_HEART_MAX_BPM,
    MAX_LAG = FRAMES_PER_MINUTE / MOVEMENT_HEART_MIN_BPM + 1,
    SLOW_LAG = 120, // Compare against slower periods down to 50 BPM.
    MAX_RATE_DELTA_BPM = 4,
    MIN_MEASURED_INTERVALS = 3,
    MIN_INTERVALS_FOR_HARMONIC = 5,
    BEAT_PEAK_SLOTS = MOVEMENT_HEART_WINDOW / MIN_LAG + 3,
    ECHO_PROFILE_RADIUS = MOVEMENT_HEART_ENVELOPE_HZ / 20,
    MIN_ECHO_PAIRS = 4,
    MOTION_WARMUP_FRAMES = 2 * MOVEMENT_HEART_ENVELOPE_HZ,
    MOTION_MIN_FRAMES = 18,
    MOTION_MAX_FRAMES = 120,
    MOTION_RECOVERY_FRAMES = 12,
    WAVEFORM_FRAMES = MOVEMENT_HEART_ENVELOPE_HZ / MOVEMENT_HEART_WAVEFORM_HZ,
    MIN_GAIN_DB = 30,
    GAIN_STEP_DB = 6,
    GAIN_CLIPPED_SAMPLES = MOVEMENT_HEART_PCM_HZ / 100,
    GAIN_LOWER_SECONDS = 2,
    GAIN_RAISE_SECONDS = 8,
    // Allow headroom when the next 6 dB step doubles the sample amplitude.
    GAIN_RAISE_MAX_PEAK = 12000,
};

void movement_heart_gain_update(movement_heart_gain_t *gain, const movement_heart_diagnostics_t *meter)
{
    bool overloaded = gain->db > MIN_GAIN_DB && meter->clipped_samples >= GAIN_CLIPPED_SAMPLES;
    bool quiet = gain->db < MOVEMENT_HEART_MAX_GAIN_DB && !meter->clipped_samples &&
                 meter->input_peak <= GAIN_RAISE_MAX_PEAK;
    gain->clipped_seconds = overloaded ? gain->clipped_seconds + 1 : 0;
    gain->quiet_seconds = quiet ? gain->quiet_seconds + 1 : 0;
    if (gain->clipped_seconds == GAIN_LOWER_SECONDS) {
        gain->db -= GAIN_STEP_DB;
        gain->clipped_seconds = 0;
    } else if (gain->quiet_seconds == GAIN_RAISE_SECONDS) {
        gain->db += GAIN_STEP_DB;
        gain->quiet_seconds = 0;
    }
}

typedef struct {
    float b0, b1, b2, a1, a2;
} biquad_t;

// Second-order Butterworth high/low passes at 32 and 120 Hz, at 4 kHz.
static const biquad_t heart_highpass = {0.9650809863f, -1.9301619727f, 0.9650809863f, -1.9289422633f, 0.9313816821f};
static const biquad_t heart_lowpass = {0.0078202080f, 0.0156404161f, 0.0078202080f, -1.7347257688f, 0.7660066009f};
// Narrow Q=20 notches for mains hum at the same sample rate.
static const biquad_t mains_50 = {0.9980423625f, -1.9899314619f, 0.9980423625f, -1.9899314619f, 0.9960847249f};
static const biquad_t mains_60 = {0.9976528144f, -1.9864503918f, 0.9976528144f, -1.9864503918f, 0.9953056288f};

static float filter_sample(const biquad_t *filter, float state[2], float sample)
{
    float output = filter->b0 * sample + state[0];
    state[0] = filter->b1 * sample - filter->a1 * output + state[1];
    state[1] = filter->b2 * sample - filter->a2 * output;
    return output;
}

static float correlation(const int16_t envelope[], unsigned lag, int32_t total_energy)
{
    int32_t cross = 0;
    for (unsigned i = 0; i < MOVEMENT_HEART_WINDOW - lag; ++i) {
        cross += envelope[i] * envelope[i + lag];
    }
    int32_t a_energy = total_energy, b_energy = total_energy;
    for (unsigned i = 0; i < lag; ++i) {
        int a = envelope[MOVEMENT_HEART_WINDOW - 1 - i], b = envelope[i];
        a_energy -= a * a;
        b_energy -= b * b;
    }
    float energy = sqrtf((float)a_energy * (float)b_energy);
    return energy > 0 ? cross / energy : 0;
}

static float peak_offset(float left, float center, float right)
{
    float curvature = 2 * center - left - right;
    return curvature > 0 ? 0.5f * (right - left) / curvature : 0;
}

typedef struct {
    float primary_phase, second_offset;
} heart_sound_shape_t;

static heart_sound_shape_t find_heart_sound_shape(const float envelope[], float lag)
{
    // Align the cycles at the interpolated period. Rounding it before folding
    // can smear the weaker second sound by several frames across the window.
    float cycle[MAX_LAG] = {0};
    unsigned period = (unsigned)(lag + 0.5f);
    float step = lag / period;
    for (float start = 0; start + lag <= MOVEMENT_HEART_WINDOW - 1; start += lag) {
        for (unsigned phase = 0; phase < period; ++phase) {
            float at = start + phase * step;
            unsigned frame = (unsigned)at;
            cycle[phase] += envelope[frame] + (at - frame) * (envelope[frame + 1] - envelope[frame]);
        }
    }
    unsigned primary = 0;
    float mean = 0;
    for (unsigned phase = 0; phase < period; ++phase) {
        mean += cycle[phase];
        if (cycle[phase] > cycle[primary]) {
            primary = phase;
        }
    }
    mean /= period;
    heart_sound_shape_t shape = {.primary_phase = primary * step};
    float prominence = cycle[primary] - mean;
    unsigned separation = period / 5;
    float trough = cycle[primary];
    for (unsigned offset = 1; offset <= period - separation; ++offset) {
        unsigned phase = (primary + offset) % period;
        float level = cycle[phase];
        trough = fminf(trough, level);
        if (offset < separation || level < mean + 0.20f * prominence ||
            level - trough < 0.18f * prominence ||
            level <= cycle[(phase + period - 1) % period] ||
            level < cycle[(phase + 1) % period]) {
            continue;
        }
        for (unsigned after = offset + 1; after < period; ++after) {
            if (level - cycle[(primary + after) % period] >= 0.18f * prominence) {
                shape.second_offset = offset * step;
                return shape;
            }
        }
    }
    return shape;
}

static float find_beat_peak(const float envelope[], float expected, float radius, float threshold)
{
    int start = (int)fmaxf(1, ceilf(expected - radius));
    int end = (int)fminf(MOVEMENT_HEART_WINDOW - 2, floorf(expected + radius));
    int best = 0;
    for (int i = start; i <= end; ++i) {
        float level = envelope[i];
        if (level >= threshold && (!best || level > envelope[best]) &&
            level > envelope[i - 1] && level >= envelope[i + 1]) {
            best = i;
        }
    }
    if (!best) {
        return -1;
    }
    return best + peak_offset(envelope[best - 1], envelope[best], envelope[best + 1]);
}

static bool has_distinct_heart_sounds(const movement_heart_detector_t *detector, heart_sound_shape_t shape,
                                     float lag, float threshold)
{
    unsigned pairs[2] = {0}, primary_shape_sum[2] = {0}, distinct[2] = {0};
    unsigned cycle = 0;
    const float *envelope = detector->envelope;
    for (float expected = shape.primary_phase - lag; expected < MOVEMENT_HEART_WINDOW; expected += lag, ++cycle) {
        float primary = find_beat_peak(envelope, expected, 0.17f * lag, threshold);
        if (primary < 0) {
            continue;
        }
        float second = find_beat_peak(envelope, primary + shape.second_offset, 0.13f * lag, 0.45f * threshold);
        if (second < 0) {
            continue;
        }
        int first_shape = detector->band_shape[(unsigned)(primary + 0.5f)];
        int second_shape = detector->band_shape[(unsigned)(second + 0.5f)];
        int difference = first_shape - second_shape;
        unsigned parity = cycle % 2;
        ++pairs[parity];
        primary_shape_sum[parity] += first_shape;
        // A delayed copy preserves its spectral shape even if it is quieter.
        if (7 * abs(difference) > (first_shape > second_shape ? first_shape : second_shape)) {
            ++distinct[difference > 0];
        }
    }
    unsigned consistent = distinct[0] > distinct[1] ? distinct[0] : distinct[1];
    if (!pairs[0] || !pairs[1] || consistent < 4 || 4 * consistent < 3 * (pairs[0] + pairs[1])) {
        return false;
    }
    // The primary sound must have a similar spectrum in both the strong and weak cycles.
    int a = (int)(primary_shape_sum[0] * pairs[1]);
    int b = (int)(primary_shape_sum[1] * pairs[0]);
    return 5 * abs(a - b) <= (a > b ? a : b);
}

typedef struct {
    float peaks[BEAT_PEAK_SLOTS];
    float period, latest_interval_end;
    uint32_t measured_mask, inferred_mask;
    unsigned count, measured, inferred;
} beat_intervals_t;

static void measure_beat_intervals(const float envelope[], float lag, float peak_phase, float threshold,
                                   beat_intervals_t *result)
{
    result->latest_interval_end = -1;
    // Follow the same heart sound in each cycle, so the other sound does not count twice.
    float *peaks = result->peaks;
    unsigned count = 0;
    float radius = 0.17f * lag;
    for (float expected = peak_phase - lag; expected < MOVEMENT_HEART_WINDOW + radius; expected += lag) {
        peaks[count++] = find_beat_peak(envelope, expected, radius, threshold);
    }
    result->count = count;

    float sum = 0, minimum = MOVEMENT_HEART_WINDOW, maximum = 0;
    for (unsigned i = 1; i < count; ++i) {
        float interval = peaks[i] - peaks[i - 1];
        if (peaks[i - 1] >= 0 && peaks[i] >= 0 && fabsf(interval - lag) <= 0.20f * lag) {
            sum += interval;
            minimum = fminf(minimum, interval);
            maximum = fmaxf(maximum, interval);
            result->latest_interval_end = peaks[i];
            result->measured_mask |= UINT32_C(1) << i;
            ++result->measured;
        }
    }
    if (result->measured < MIN_MEASURED_INTERVALS) {
        return;
    }
    unsigned cycles = result->measured;
    if (cycles >= 5) {
        sum -= minimum + maximum;
        cycles -= 2;
    }
    float period = sum / cycles;

    // A single empty cycle is plausible only with measured, matching intervals on both sides.
    for (unsigned i = 2; i + 2 < count; ++i) {
        if (peaks[i] >= 0 || peaks[i - 2] < 0 || peaks[i - 1] < 0 || peaks[i + 1] < 0 || peaks[i + 2] < 0) {
            continue;
        }
        float before = peaks[i - 1] - peaks[i - 2];
        float after = peaks[i + 2] - peaks[i + 1];
        float gap = peaks[i + 1] - peaks[i - 1];
        if (fabsf(before - period) <= 0.15f * period && fabsf(after - period) <= 0.15f * period &&
            fabsf(gap - 2 * period) <= 0.20f * period) {
            sum += gap;
            cycles += 2;
            result->inferred_mask |= UINT32_C(1) << i;
            ++result->inferred;
        }
    }
    result->period = sum / cycles;
}

static bool has_delayed_copy_pattern(const movement_heart_detector_t *detector, const beat_intervals_t *intervals,
                                     float second_offset, float lag, float threshold)
{
    const float *envelope = detector->envelope;
    unsigned compared = 0, similar = 0;
    float minimum_ratio = INFINITY, maximum_ratio = 0;
    for (unsigned i = 0; i < intervals->count; ++i) {
        float first_peak = intervals->peaks[i];
        if (first_peak < 0) {
            continue;
        }
        float second_peak = find_beat_peak(envelope, first_peak + second_offset, 0.13f * lag, 0.45f * threshold);
        if (second_peak < 0) {
            continue;
        }
        int first = (int)(first_peak + 0.5f), second = (int)(second_peak + 0.5f);
        if (first < ECHO_PROFILE_RADIUS || second >= MOVEMENT_HEART_WINDOW - ECHO_PROFILE_RADIUS) {
            continue;
        }
        ++compared;
        float first_level = envelope[first], second_level = envelope[second];
        float ratio = second_level / first_level;
        minimum_ratio = fminf(minimum_ratio, ratio);
        maximum_ratio = fmaxf(maximum_ratio, ratio);

        int first_shape = detector->band_shape[first], second_shape = detector->band_shape[second];
        if (10 * abs(first_shape - second_shape) > (first_shape > second_shape ? first_shape : second_shape)) {
            continue;
        }
        // Compare the shape at equal peak height without a division for every frame.
        float difference = 0, total = 0;
        for (int offset = -ECHO_PROFILE_RADIUS; offset <= ECHO_PROFILE_RADIUS; ++offset) {
            float a = envelope[first + offset] * second_level;
            float b = envelope[second + offset] * first_level;
            difference += fabsf(a - b);
            total += a + b;
        }
        similar += difference <= 0.22f * total;
    }
    // Similar spectra alone are weak evidence. A delayed copy also repeats its envelope at nearly fixed attenuation.
    return compared >= MIN_ECHO_PAIRS && 5 * similar >= 4 * compared &&
           maximum_ratio - minimum_ratio <= 0.12f * maximum_ratio;
}

static movement_heart_candidate_t estimate_window(const movement_heart_detector_t *detector,
                                                  beat_intervals_t *intervals, unsigned tracks)
{
    const movement_heart_candidate_t rejected = {0};
    const float *envelope = detector->envelope;
    float sum = 0, first_half_sum = 0, peak = 0, recent_peak = 0, energy = 0;
    for (unsigned i = 0; i < MOVEMENT_HEART_WINDOW; ++i) {
        float level = envelope[i];
        sum += level;
        if (i + 1 == MOVEMENT_HEART_WINDOW / 2) {
            first_half_sum = sum;
        }
        peak = fmaxf(peak, level);
        if (i >= MOVEMENT_HEART_WINDOW - MOVEMENT_HEART_ENVELOPE_HZ) {
            recent_peak = fmaxf(recent_peak, level);
        }
        energy += level * level;
    }
    float mean = sum / MOVEMENT_HEART_WINDOW;
    energy /= MOVEMENT_HEART_WINDOW;
    // A quiet but measurable input can still have a clear rhythm. Check for
    // silence separately because filter tails can keep the overlap active.
    if (!detector->diagnostics.input_peak || !detector->diagnostics.band_mean) {
        return rejected;
    }
    unsigned clipped = 0;
    for (unsigned i = 0; i < tracks; ++i) {
        clipped += detector->clipped_by_interval[i];
    }
    // Reject nearly flat envelopes, clipping and isolated handling transients.
    float peak_threshold = fmaxf(1.15f * mean, 0.18f * peak);
    if (mean < 0.5f || peak > 14 * mean || recent_peak < peak_threshold ||
        energy < 1.04f * mean * mean || clipped >= FRAME_SAMPLES) {
        return rejected;
    }

    // Bound samples to +/-1024 so every 400-frame sum fits in int32_t.
    // The ESP32-C3 can then correlate with integer multiplies between DMA reads.
    int16_t centered[MOVEMENT_HEART_WINDOW];
    float scale = 1024.0f / peak;
    int32_t total_energy = 0;
    for (unsigned i = 0; i < MOVEMENT_HEART_WINDOW; ++i) {
        int sample = (int)((envelope[i] - mean) * scale);
        centered[i] = (int16_t)sample;
        total_energy += sample * sample;
    }
    float scores[SLOW_LAG + 2];
    for (unsigned lag = MIN_LAG - 1; lag <= SLOW_LAG + 1; ++lag) {
        scores[lag] = correlation(centered, lag, total_energy);
    }
    unsigned best = 0;
    float strength = 0.15f;
    for (unsigned lag = MIN_LAG; lag <= MAX_LAG; ++lag) {
        float score = scores[lag];
        if (score > strength && score > scores[lag - 1] && score >= scores[lag + 1]) {
            best = lag;
            strength = score;
        }
    }
    if (!best) {
        return rejected;
    }
    float doubled_score = 0, rival_score = 0;
    for (unsigned lag = MIN_LAG; lag <= SLOW_LAG; ++lag) {
        float score = scores[lag];
        unsigned nearest_multiple = (lag + best / 2) / best;
        int difference = (int)lag - (int)(nearest_multiple * best);
        if (difference < -3 || difference > 3) {
            if (score > scores[lag - 1] && score >= scores[lag + 1]) {
                rival_score = fmaxf(rival_score, score);
            }
        } else if (nearest_multiple == 2) {
            doubled_score = fmaxf(doubled_score, score);
        } else if (nearest_multiple > 2 && score > strength + 0.12f) {
            return rejected;
        }
    }
    bool doubled_is_stronger = doubled_score > strength + 0.12f;
    if (rival_score >= strength - 0.06f &&
        (!doubled_is_stronger || rival_score >= doubled_score - 0.14f)) {
        return rejected;
    }
    // Interpolate around the maximum to avoid quantizing BPM to whole frames.
    float lag = best + peak_offset(scores[best - 1], strength, scores[best + 1]);
    int bpm = (int)(FRAMES_PER_MINUTE / lag + 0.5f);
    if (bpm < MOVEMENT_HEART_MIN_BPM || bpm > MOVEMENT_HEART_MAX_BPM) {
        return rejected;
    }

    heart_sound_shape_t shape = find_heart_sound_shape(envelope, lag);
    bool paired = shape.second_offset > 0;
    // A strong period with an obscured second sound can support an estimate.
    if (!paired && strength < 0.50f) {
        return rejected;
    }
    measure_beat_intervals(envelope, lag, shape.primary_phase, peak_threshold, intervals);
    // Require a recent measured interval. A lone new peak can still line up with old audio after a gap.
    if (intervals->latest_interval_end < MOVEMENT_HEART_WINDOW - 2.2f * lag) {
        return rejected;
    }
    if (paired && has_delayed_copy_pattern(detector, intervals, shape.second_offset, lag, peak_threshold)) {
        // Keep a strong rate as a single-sound estimate when both peaks plausibly come from the same sound.
        if (strength < 0.50f) {
            return rejected;
        }
        paired = false;
    }
    // Alternating strong and weak beats can correlate more at twice the period.
    // Accept the shorter period only when repeated pairs contain distinct sounds.
    if ((strength < 0.35f || doubled_is_stronger) &&
        (!paired || doubled_score < 0.55f || intervals->measured < MIN_INTERVALS_FOR_HARMONIC ||
         !has_distinct_heart_sounds(detector, shape, lag, peak_threshold))) {
        return rejected;
    }
    if (intervals->period > 0) {
        int measured_bpm = (int)(FRAMES_PER_MINUTE / intervals->period + 0.5f);
        if (measured_bpm >= MOVEMENT_HEART_MIN_BPM && measured_bpm <= MOVEMENT_HEART_MAX_BPM) {
            bpm = measured_bpm;
        }
    }
    // A window spanning initial silence can correlate well on just its last few beats.
    bool active_throughout = fminf(first_half_sum, sum - first_half_sum) >= 0.25f * sum;
    return (movement_heart_candidate_t){
        .bpm = (uint8_t)bpm,
        .paired = paired,
        .clear_pair = paired && active_throughout && strength >= 0.80f,
    };
}

static int confirm_rate(movement_heart_detector_t *detector, movement_heart_candidate_t candidate, unsigned tracks)
{
    const unsigned window_count = MOVEMENT_HEART_RECENT_WINDOWS * tracks;
    unsigned slot = detector->next_candidate;
    unsigned track = slot % tracks;
    unsigned previous_slot = (slot + window_count - tracks) % window_count;
    movement_heart_candidate_t previous = detector->candidates[previous_slot];
    if (!previous.bpm) {
        // Reuse independent evidence across one unconfirmed window. Signal loss clears the entire history.
        previous_slot = (previous_slot + window_count - tracks) % window_count;
        previous = detector->candidates[previous_slot];
    }
    detector->candidates[slot] = candidate;
    detector->next_candidate = (slot + 1) % window_count;
    int bpm = candidate.bpm;
    detector->diagnostics.candidate_bpm = (uint8_t)bpm;
    detector->diagnostics.agreeing_windows = 0;
    detector->diagnostics.paired_windows = 0;
    if (!bpm) {
        // Allow a full window's duration without a usable rate before discarding old evidence.
        if (++detector->missed_candidates == tracks) {
            memset(detector->candidates, 0, sizeof(detector->candidates));
        }
        return 0;
    }
    detector->missed_candidates = 0;
    int agreeing = 0, paired = 0;
    // Confirm with non-overlapping windows from the same track.
    for (unsigned i = track; i < window_count; i += tracks) {
        movement_heart_candidate_t observation = detector->candidates[i];
        if (abs(observation.bpm - bpm) <= MAX_RATE_DELTA_BPM) {
            ++agreeing;
            paired += observation.paired;
        }
    }
    detector->diagnostics.agreeing_windows = (uint8_t)agreeing;
    detector->diagnostics.paired_windows = (uint8_t)paired;
    // Shorten acquisition only when independent windows both show
    // a clear pair and agree on the rate.
    bool repeated_clear_pair = candidate.clear_pair && previous.clear_pair &&
                               abs(previous.bpm - bpm) <= MAX_RATE_DELTA_BPM;
    int required = repeated_clear_pair ? MOVEMENT_HEART_REQUIRED_CLEAR_WINDOWS : MOVEMENT_HEART_REQUIRED_WINDOWS;
    if (agreeing < required) {
        return 0;
    }
    return bpm;
}

static unsigned add_minute_interval(movement_heart_detector_t *detector, float from, float to, unsigned cycles)
{
    int window_start = (int)detector->minute.frames - MOVEMENT_HEART_WINDOW;
    int start = window_start + (int)(from + 0.5f);
    int end = window_start + (int)(to + 0.5f);
    unsigned added = 0;
    // Sliding windows observe the same beats more than once. Each frame of
    // the minute contributes at most once, even when a later window fills a gap.
    for (int frame = start < 0 ? 0 : start; frame < end; ++frame) {
        uint32_t bit = UINT32_C(1) << (frame % 32);
        uint32_t *word = &detector->minute.covered[frame / 32];
        if (!(*word & bit)) {
            *word |= bit;
            ++added;
        }
    }
    detector->minute.covered_frames += added;
    detector->minute.cycles += cycles * added / (float)(end - start);
    return added;
}

static void add_minute_window(movement_heart_detector_t *detector, const beat_intervals_t *intervals)
{
    for (unsigned i = 1; i < intervals->count; ++i) {
        uint32_t bit = UINT32_C(1) << i;
        if (intervals->measured_mask & bit) {
            add_minute_interval(detector, intervals->peaks[i - 1], intervals->peaks[i], 1);
        } else if (intervals->inferred_mask & bit) {
            detector->minute.used_inference |=
                add_minute_interval(detector, intervals->peaks[i - 1], intervals->peaks[i + 1], 2) != 0;
        }
    }
}

static void finish_minute(movement_heart_detector_t *detector)
{
    unsigned minimum_seconds = detector->minute.minimum_coverage_seconds;
    if (!minimum_seconds) {
        minimum_seconds = MOVEMENT_HEART_COVERAGE_SECONDS_DEFAULT;
    }
    unsigned bpm = 0;
    if (detector->minute.covered_frames >= minimum_seconds * MOVEMENT_HEART_ENVELOPE_HZ) {
        // Divide by the time actually covered by measured or bounded inferred beats.
        bpm = (unsigned)(FRAMES_PER_MINUTE * detector->minute.cycles / detector->minute.covered_frames + 0.5f);
    }
    bool valid = bpm >= MOVEMENT_HEART_MIN_BPM && bpm <= MOVEMENT_HEART_MAX_BPM;
    detector->minute.result = (movement_heart_minute_t){
        .bpm = valid ? (uint8_t)bpm : 0,
        .inferred = valid && detector->minute.used_inference,
        .estimated = valid && detector->minute.used_single_sound,
        .index = detector->minute.index,
    };
    detector->minute.ready = true;
    ++detector->minute.index;
    detector->minute.frames = detector->minute.covered_frames = 0;
    detector->minute.cycles = 0;
    detector->minute.used_inference = false;
    detector->minute.used_single_sound = false;
    memset(detector->minute.covered, 0, sizeof(detector->minute.covered));
}

bool movement_heart_take_minute(movement_heart_detector_t *detector, movement_heart_minute_t *minute)
{
    if (!detector->minute.ready) {
        return false;
    }
    *minute = detector->minute.result;
    detector->minute.ready = false;
    return true;
}

static void update_meter(movement_heart_detector_t *detector, float frame)
{
    detector->meter_sum += frame;
    if (++detector->meter_frames != MOVEMENT_HEART_ENVELOPE_HZ) {
        return;
    }
    ++detector->diagnostics.seconds;
    detector->diagnostics.input_peak = (uint16_t)detector->meter_peak;
    float mean = detector->meter_sum / MOVEMENT_HEART_ENVELOPE_HZ;
    detector->diagnostics.band_mean = (uint16_t)fminf(mean + 0.5f, UINT16_MAX);
    detector->diagnostics.clipped_samples = (uint16_t)detector->meter_clipped;
    detector->meter_frames = detector->meter_peak = detector->meter_clipped = 0;
    detector->meter_sum = 0;
}

static void motion_sample(movement_heart_detector_t *detector, float sample)
{
    // Take this path before the heart-sound bandpass. At 4 kHz the two
    // one-pole stages reject drift below about 2.5 Hz and roll off above 22 Hz.
    detector->motion.dc += 0.0039f * (sample - detector->motion.dc);
    float input = sample - detector->motion.dc;
    detector->motion.lowpass += 0.034f * (input - detector->motion.lowpass);
    detector->motion.low_sum += fabsf(detector->motion.lowpass);
    detector->motion.residual_sum += fabsf(input - detector->motion.lowpass);
}

static void update_motion(movement_heart_detector_t *detector, float level)
{
    float residual = detector->motion.residual_sum / (FRAME_SAMPLES / DECIMATE);
    bool clipped = detector->motion.frame_clipped;
    detector->motion.low_sum = detector->motion.residual_sum = 0;
    detector->motion.frame_clipped = false;
    if (detector->motion.baseline_frames < MOTION_WARMUP_FRAMES) {
        ++detector->motion.baseline_frames;
        detector->motion.baseline += 0.02f * (level - detector->motion.baseline);
        return;
    }

    // Use a low threshold in quiet rooms and raise it with the measured background.
    bool loud = level >= fmaxf(18.0f, 3.0f * detector->motion.baseline);
    bool dominant = loud && level > 1.15f * residual;
    if (!dominant && !detector->motion.event_frames) {
        if (!loud) {
            detector->motion.baseline += 0.02f * (level - detector->motion.baseline);
        }
        return;
    }
    // Nearby heart sounds can be loud in both bands. Use low-band dominance
    // at the edges so those beats do not lengthen a short movement candidate.
    if (!detector->motion.event_frames) {
        detector->motion.event_start_frame = detector->minute.index * FRAMES_PER_MINUTE + detector->minute.frames;
    }
    ++detector->motion.event_frames;
    detector->motion.dominant_frames += dominant;
    detector->motion.event_clipped |= clipped;
    detector->motion.quiet_frames = dominant ? 0 : detector->motion.quiet_frames + 1;
    if (detector->motion.quiet_frames < MOTION_RECOVERY_FRAMES) {
        return;
    }

    // A candidate needs a bounded low-frequency burst and a return to baseline.
    // Clipped or sustained events are consistent with handling artifacts.
    unsigned duration = detector->motion.event_frames - detector->motion.quiet_frames;
    if (!detector->suspected_movement && duration >= MOTION_MIN_FRAMES && duration <= MOTION_MAX_FRAMES &&
        detector->motion.dominant_frames * 2 >= duration && !detector->motion.event_clipped) {
        detector->motion.suspected_start_frame = detector->motion.event_start_frame;
        detector->suspected_movement = true;
    }
    detector->motion.event_frames = detector->motion.dominant_frames = detector->motion.quiet_frames = 0;
    detector->motion.event_clipped = false;
}

static void update_waveform(movement_heart_detector_t *detector, float heart, float low)
{
    detector->wave_peak.heart_band = (uint16_t)fminf(fmaxf(heart, detector->wave_peak.heart_band), UINT16_MAX);
    detector->wave_peak.low_band = (uint16_t)fminf(fmaxf(low, detector->wave_peak.low_band), UINT16_MAX);
    if (++detector->wave_frames == WAVEFORM_FRAMES) {
        detector->waveform.points[detector->wave_next] = detector->wave_peak;
        detector->wave_next = (detector->wave_next + 1) % MOVEMENT_HEART_WAVEFORM_POINTS;
        if (detector->waveform.count < MOVEMENT_HEART_WAVEFORM_POINTS) {
            ++detector->waveform.count;
        }
        detector->wave_frames = 0;
        detector->wave_peak = (movement_heart_wave_point_t){0};
    }
}

void movement_heart_copy_waveform(const movement_heart_detector_t *detector, movement_heart_waveform_t *waveform)
{
    unsigned capacity = MOVEMENT_HEART_WAVEFORM_POINTS;
    unsigned count = detector->waveform.count;
    unsigned first = (detector->wave_next + capacity - count) % capacity;
    unsigned before_wrap = capacity - first;
    unsigned leading = count < before_wrap ? count : before_wrap;
    memcpy(waveform->points, detector->waveform.points + first, leading * sizeof(waveform->points[0]));
    memcpy(waveform->points + leading, detector->waveform.points, (count - leading) * sizeof(waveform->points[0]));
    waveform->count = count;
}

int movement_heart_push(movement_heart_detector_t *detector, const int16_t *pcm, size_t count)
{
    unsigned rate = detector->analysis_rate ? detector->analysis_rate : MOVEMENT_HEART_ANALYSIS_RATE_DEFAULT;
    unsigned tracks = MOVEMENT_HEART_WINDOW_SECONDS * rate;
    int estimate = 0;
    for (size_t i = 0; i < count; ++i) {
        int sample = pcm[i];
        unsigned magnitude = (unsigned)abs(sample);
        if (magnitude > detector->meter_peak) {
            detector->meter_peak = magnitude;
        }
        if (magnitude >= 32760) {
            ++detector->clipped_by_interval[detector->clip_slot];
            ++detector->meter_clipped;
            detector->motion.frame_clipped = true;
        }
        detector->sample_sum += sample;
        if (++detector->frame_samples % DECIMATE == 0) {
            float filtered = detector->sample_sum / (float)DECIMATE;
            motion_sample(detector, filtered);
            filtered = filter_sample(&heart_highpass, detector->highpass, filtered);
            filtered = filter_sample(&heart_lowpass, detector->lowpass, filtered);
            filtered = filter_sample(&mains_50, detector->notch_50, filtered);
            filtered = filter_sample(&mains_60, detector->notch_60, filtered);
            detector->frame_energy += fabsf(filtered);
            detector->frame_difference += fabsf(filtered - detector->previous_band_sample);
            detector->previous_band_sample = filtered;
            detector->sample_sum = 0;
        }
        if (detector->frame_samples != FRAME_SAMPLES) {
            continue;
        }
        float frame = detector->frame_energy / (FRAME_SAMPLES / DECIMATE);
        float low = detector->motion.low_sum / (FRAME_SAMPLES / DECIMATE);
        update_motion(detector, low);
        update_meter(detector, frame);
        // Smooth the rectified envelope over tens of milliseconds before comparing cycles.
        detector->smoothed[0] += 0.42f * (frame - detector->smoothed[0]);
        detector->smoothed[1] += 0.42f * (detector->smoothed[0] - detector->smoothed[1]);
        float difference = detector->frame_difference / (FRAME_SAMPLES / DECIMATE);
        detector->smoothed_difference[0] += 0.42f * (difference - detector->smoothed_difference[0]);
        detector->smoothed_difference[1] += 0.42f * (detector->smoothed_difference[0] - detector->smoothed_difference[1]);
        // Normalize the first difference by amplitude for a low-cost description of each sound's spectrum.
        float shape = 1024 * detector->smoothed_difference[1] / fmaxf(detector->smoothed[1], 0.001f);
        detector->band_shape[detector->frame_index] = (uint8_t)fminf(shape + 0.5f, UINT8_MAX);
        update_waveform(detector, detector->smoothed[1], low);
        detector->envelope[detector->frame_index++] = detector->smoothed[1];
        detector->frame_samples = 0;
        detector->frame_energy = 0;
        detector->frame_difference = 0;
        ++detector->minute.frames;
        // Carry fractional frames forward so three intervals span exactly one second.
        detector->analysis_phase += rate;
        bool interval_end = detector->analysis_phase >= MOVEMENT_HEART_ENVELOPE_HZ;
        if (interval_end) {
            detector->analysis_phase -= MOVEMENT_HEART_ENVELOPE_HZ;
        }
        if (detector->frame_index == MOVEMENT_HEART_WINDOW) {
            ++detector->diagnostics.analyzed_windows;
            beat_intervals_t intervals = {0};
            movement_heart_candidate_t candidate = estimate_window(detector, &intervals, tracks);
            int bpm = confirm_rate(detector, candidate, tracks);
            detector->diagnostics.inferred_beats = candidate.bpm ? (uint8_t)intervals.inferred : 0;
            detector->diagnostics.stable_bpm = (uint8_t)bpm;
            if (bpm && intervals.period > 0) {
                unsigned covered = detector->minute.covered_frames;
                add_minute_window(detector, &intervals);
                detector->minute.used_single_sound |= !candidate.paired && detector->minute.covered_frames > covered;
            }
            unsigned hop_frames = (MOVEMENT_HEART_ENVELOPE_HZ - detector->analysis_phase + rate - 1) / rate;
            unsigned overlap = MOVEMENT_HEART_WINDOW - hop_frames;
            memmove(detector->envelope, detector->envelope + hop_frames,
                    overlap * sizeof(detector->envelope[0]));
            memmove(detector->band_shape, detector->band_shape + hop_frames,
                    overlap * sizeof(detector->band_shape[0]));
            detector->frame_index = overlap;
            if (bpm) {
                estimate = bpm;
            }
        }
        if (interval_end) {
            // Reuse the oldest interval only after its last overlapping analysis.
            detector->clip_slot = (detector->clip_slot + 1) % tracks;
            detector->clipped_by_interval[detector->clip_slot] = 0;
        }
        if (detector->minute.frames == FRAMES_PER_MINUTE) {
            finish_minute(detector);
        }
    }
    return estimate;
}

static void reset_rate_windows(movement_heart_detector_t *detector)
{
    detector->frame_index = 0;
    detector->analysis_phase = 0;
    memset(detector->clipped_by_interval, 0, sizeof(detector->clipped_by_interval));
    detector->clip_slot = 0;
    detector->next_candidate = 0;
    detector->missed_candidates = 0;
    memset(detector->candidates, 0, sizeof(detector->candidates));
    detector->diagnostics.candidate_bpm = 0;
    detector->diagnostics.inferred_beats = 0;
    detector->diagnostics.stable_bpm = 0;
    detector->diagnostics.agreeing_windows = 0;
    detector->diagnostics.paired_windows = 0;
}

void movement_heart_set_analysis_rate(movement_heart_detector_t *detector, unsigned rate)
{
    if (!movement_heart_analysis_rate_valid(rate) || detector->analysis_rate == rate) {
        return;
    }
    detector->analysis_rate = rate;
    reset_rate_windows(detector);
}

void movement_heart_reset_analysis(movement_heart_detector_t *detector)
{
    reset_rate_windows(detector);
    detector->frame_samples = 0;
    detector->frame_energy = 0;
    detector->frame_difference = 0;
    detector->previous_band_sample = 0;
    memset(detector->highpass, 0, sizeof(detector->highpass));
    memset(detector->lowpass, 0, sizeof(detector->lowpass));
    memset(detector->notch_50, 0, sizeof(detector->notch_50));
    memset(detector->notch_60, 0, sizeof(detector->notch_60));
    memset(detector->smoothed, 0, sizeof(detector->smoothed));
    memset(detector->smoothed_difference, 0, sizeof(detector->smoothed_difference));
    detector->sample_sum = 0;
    detector->meter_frames = detector->meter_peak = detector->meter_clipped = 0;
    detector->meter_sum = 0;
    detector->wave_peak = (movement_heart_wave_point_t){0};
    detector->wave_frames = 0;
    memset(&detector->motion, 0, sizeof(detector->motion));
    detector->suspected_movement = false;
}

bool movement_heart_take_suspected_movement(movement_heart_detector_t *detector)
{
    return movement_heart_take_suspected_movement_at(detector, NULL);
}

bool movement_heart_take_suspected_movement_at(movement_heart_detector_t *detector, unsigned *start_frame)
{
    if (!detector->suspected_movement) {
        return false;
    }
    detector->suspected_movement = false;
    if (start_frame) {
        *start_frame = detector->motion.suspected_start_frame;
    }
    return true;
}

bool movement_heart_has_pending_motion(const movement_heart_detector_t *detector, unsigned minute_index)
{
    return detector->motion.event_frames && !detector->motion.event_clipped &&
           detector->motion.event_frames - detector->motion.quiet_frames <= MOTION_MAX_FRAMES &&
           detector->motion.event_start_frame / FRAMES_PER_MINUTE == minute_index;
}
