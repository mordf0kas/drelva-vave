/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The shared clock (dv_clock.h). */
#include "dv.h"
#include "dv_dsp.h"
#include "dv_clock.h"

static volatile uint8_t playing, restart;
static volatile float to_next_step;         /* samples until the next 1/16 */
static volatile float step_len_now;
static uint32_t block_start, block_pos, last_step_at;

/* external clock */
#define EXT_HISTORY 48u            /* ticks kept: two beats */
static volatile uint32_t now;      /* samples rendered so far */
static uint32_t ext_times[EXT_HISTORY], ext_count;
static uint32_t ext_n[EXT_HISTORY];  /* the master's number for each kept tick: a lost tick leaves a hole in them */
static uint32_t ext_n_last, ext_n_start;         /* the newest tick's number; the number of the tick after Start */
static float ext_period;           /* samples per MIDI tick (24 per quarter) */
static volatile uint8_t ext_locked;
static volatile uint8_t ext_phase_pending, ext_first_step, ext_align;   /* ext_phase_pending: master 1/16s to take */
static uint32_t ext_first_wait;    /* samples waited for first 0xF8 after 0xFA */
static int32_t ext_steps, int_steps;             /* 1/16 boundaries: the master's, ours */
static float ext_phase_ago;        /* how long before this block the master's 1/16 boundary was, in samples */
static uint32_t ext_gaps;          /* ticks lost on the way (SYSTEM shows it) */
static uint32_t ext_pulse_at;      /* sample time of the last external quarter-note beat tick */
static float ext_jitter;           /* how far ticks land from the fitted line, smoothed, in samples */
static int8_t ext_run;             /* ticks in a row far off the line, + late, - early */
static uint16_t ext_clean;         /* ticks since lock/reset without a tempo jump */
static uint8_t suspect_k, suspect_cnt;
static uint32_t suspect_prev_t;

/* outgoing MIDI clock (DV_SET_CLOCK_SEND) */
static volatile uint8_t out_running, out_restart;
static volatile float out_phase;

int dv_is_playing(void) { return playing; }
int dv_clock_is_external(void) { return ext_locked; }
uint32_t dv_clock_now(void) { return now; }
float dv_clock_step_len(void) { return step_len_now; }
uint32_t dv_last_step_sample(void) { return last_step_at; }
int dv_clock_ext_tenths(void) { return ext_locked ? (int)((float)DV_FS * 25.0f / ext_period + 0.5f) : 0; }
unsigned dv_clock_gaps(void) { return ext_gaps; }
float dv_clock_jitter_ms(void) { return ext_jitter * (1000.0f / (float)DV_FS); }
int dv_clock_ext_bpm(void) { return ext_locked ? (int)((float)DV_FS * 2.5f / ext_period + 0.5f) : 0; }
float dv_clock_ext_pulse(void)
{
    if (!ext_locked || ext_period <= 1.0f) return 0.0f;
    float age = (float)(int32_t)(now - ext_pulse_at) / (ext_period * 6.0f);
    if (age < 0.0f) return 1.0f;
    return dv_clampf(1.0f - age * 0.45f, 0.0f, 1.0f);
}

float dv_step_phase(void)
{
    if (!playing || step_len_now <= 0.0f) return 0.0f;
    return dv_clampf(1.0f - to_next_step / step_len_now, 0.0f, 1.0f);
}

void dv_clock_reset(void)
{
    playing = 0;
    to_next_step = 0.0f;
    ext_first_step = 0;
    out_running = 0;
    out_restart = 0;
    out_phase = 0.0f;
}

void dv_clock_toggle(void)
{
    uint8_t next = (uint8_t)!playing;
    if (next) {
        restart = 1;
        ext_align = 1;
        ext_first_step = 0;
        out_restart = 1;
    }
    playing = next;
}

static void reset_window(uint32_t keep_n)
{
    uint32_t cnt = keep_n < ext_count ? keep_n : ext_count;
    uint32_t t[EXT_HISTORY], k[EXT_HISTORY];
    for (uint32_t i = 0; i < cnt; i++) {
        t[i] = ext_times[(ext_count - cnt + i) % EXT_HISTORY];
        k[i] = ext_n[(ext_count - cnt + i) % EXT_HISTORY];
    }
    for (uint32_t i = 0; i < cnt; i++) {
        ext_times[i] = t[i];
        ext_n[i] = k[i];
    }
    ext_count = cnt;
    if (cnt >= 2u && k[cnt - 1u] != k[0])
        ext_period = (float)(int32_t)(t[cnt - 1u] - t[0]) / (float)(k[cnt - 1u] - k[0]);
    ext_run = 0;
    ext_clean = 0;
    suspect_k = 0;
    suspect_cnt = 0;
}

/* One master tick at sample time `at`: confirm suspected lost ticks over 2 subsequent ticks so
 * delayed USB/BLE/TRS ticks never trigger permanent +1-tick drift, while genuinely dropped ticks
 * recover cleanly and tempo jumps adapt quickly. */
static void ext_add_tick(uint32_t at)
{
    uint32_t last_at = ext_count ? ext_times[(ext_count - 1u) % EXT_HISTORY] : at;
    float gap = ext_count ? (float)(int32_t)(at - last_at) : 0.0f;
    uint32_t extra_crossed = 0;

    if (suspect_k > 0u && ext_count) {
        if (gap < ext_period * 0.72f) {
            /* Delayed tick caught up (or BLE burst): not a lost tick */
            suspect_k = 0;
            suspect_cnt = 0;
        } else if (gap > ext_period * 1.30f) {
            /* Second long gap in a row: master slowed down (e.g. half time) */
            ext_times[0] = last_at;
            ext_n[0] = ext_n_last;
            ext_count = 1u;
            ext_period = gap;
            ext_run = 0;
            ext_clean = 0;
            suspect_k = 0;
            suspect_cnt = 0;
        } else {
            suspect_cnt++;
            if (suspect_cnt >= 2u) {
                float total_r = (float)(int32_t)(at - suspect_prev_t) / ext_period;
                float diff = (total_r - 2.0f) - (float)suspect_k;
                if (diff < 0.35f && diff > -0.35f) {
                    uint32_t old_pos = ext_n_last - ext_n_start;
                    uint32_t k_add = suspect_k;
                    uint32_t idx = (ext_count - 1u) % EXT_HISTORY;
                    ext_n[idx] += k_add;
                    ext_n_last += k_add;
                    ext_gaps += k_add;
                    uint32_t new_pos = ext_n_last - ext_n_start;
                    extra_crossed = new_pos / 6u - (old_pos + 6u * 4096u) / 6u + 4096u;
                }
                suspect_k = 0;
                suspect_cnt = 0;
            }
        }
    } else if (ext_count && ext_locked && ext_clean >= 12u && ext_jitter < ext_period * 0.22f) {
        if (gap > ext_period * 1.55f + 4.0f * ext_jitter) {
            float r = gap / ext_period;
            uint32_t k = r > 24.0f ? 24u : (uint32_t)(r + 0.5f);
            float miss = r - (float)k;
            if (k >= 2u && miss < 0.22f && miss > -0.22f) {
                suspect_k = (uint8_t)(k - 1u);
                suspect_cnt = 1u;
                suspect_prev_t = last_at;
            }
        }
    }

    uint32_t n = ext_count ? ext_n_last + 1u : ext_n_start;
    uint32_t prev = ext_count ? ext_n_last : n - 1u;
    ext_times[ext_count % EXT_HISTORY] = at;
    ext_n[ext_count % EXT_HISTORY] = n;
    ext_count++;
    ext_n_last = n;

    if (ext_count >= 2u && !ext_locked) {
        uint32_t dn = n - ext_n[0];
        if (dn > 0u) {
            float p_est = (float)(int32_t)(at - ext_times[0]) / (float)dn;
            if (p_est > 1.0f) ext_period = p_est;
        }
    }

    float fitted = (float)(int32_t)(at - now);
    float slope = ext_period, mx = 0.0f, my = 0.0f;
    uint32_t base = at, n0 = n;
    if (ext_count >= 7u && suspect_k == 0u) {
        uint32_t cnt = ext_count < EXT_HISTORY ? ext_count : EXT_HISTORY, first = ext_count - cnt;
        base = ext_times[first % EXT_HISTORY];
        n0 = ext_n[first % EXT_HISTORY];
        float sx = 0.0f, sy = 0.0f, sxx = 0.0f, sxy = 0.0f;
        for (uint32_t i = 0; i < cnt; i++) {
            float x = (float)(ext_n[(first + i) % EXT_HISTORY] - n0);
            float y = (float)(int32_t)(ext_times[(first + i) % EXT_HISTORY] - base);
            sx += x; sy += y; sxx += x * x; sxy += x * y;
        }
        float fn = (float)cnt, den = fn * sxx - sx * sx;
        float measured = den > 0.0f ? (fn * sxy - sx * sy) / den : ext_period;
        if (measured > 1.0f) {
            if (!ext_locked) {
                ext_period = measured;
                ext_jitter = 0.0f;
                ext_clean = 0;
            } else {
                ext_period += (measured - ext_period) * 0.20f;
            }
            ext_locked = 1;
        }
        slope = measured;
        mx = sx / fn;
        my = sy / fn;
        fitted = (float)(int32_t)(base - now) + my + slope * ((float)(n - n0) - mx);
        float off = (float)(int32_t)(at - now) - fitted;
        float rate = ext_clean < 50u ? 1.0f / (float)(ext_clean + 1u) : 0.02f;
        ext_jitter += ((off < 0.0f ? -off : off) - ext_jitter) * rate;
        if (ext_clean < 65000u) ext_clean++;
        float far = (float)DV_FS / 1000.0f + 4.0f * ext_jitter;
        ext_run = off > far ? (ext_run > 0 ? ext_run + 1 : 1) : off < -far ? (ext_run < 0 ? ext_run - 1 : -1) : 0;
        if (ext_run >= 4 || ext_run <= -4) {
            reset_window(4u);
            ext_jitter = 0.0f;
            slope = ext_period;
        }
    }

    uint32_t pos = n - ext_n_start, before = prev - ext_n_start;
    if (pos % 24u == 0u || (pos / 24u) != ((before + 24u * 4096u) / 24u - 4096u)) ext_pulse_at = at;
    uint32_t crossed = pos / 6u - (before + 6u * 4096u) / 6u + 4096u;
    uint32_t total_crossed = crossed + extra_crossed;
    if (total_crossed) {
        uint32_t b = n - pos % 6u;
        float when = ext_count >= 7u ? (float)(int32_t)(base - now) + my + slope * ((float)(b - n0) - mx)
                                     : fitted - (float)(n - b) * ext_period;
        uint32_t pend = (uint32_t)ext_phase_pending + total_crossed;
        ext_phase_pending = (uint8_t)(pend > 255u ? 255u : pend);
        ext_phase_ago = -when;
    }
}

void dv_midi_realtime(uint8_t status) { dv_midi_realtime_late(status, 0u); }

void dv_midi_realtime_late(uint8_t status, uint32_t samples_ago)
{
    if (dv_setting(DV_SET_CLOCK_SOURCE) == 1) return;   /* internal only */
    if (status == 0xFA) {                       /* start: the next tick is step 0 */
        playing = 1;
        ext_n_start = ext_count ? ext_n_last + 1u : ext_n_start;
        ext_phase_pending = 0;
        ext_first_step = 1;
        ext_first_wait = 0;
        suspect_k = 0;
        suspect_cnt = 0;
    } else if (status == 0xFB) {
        playing = 1;
        ext_align = 1;
    } else if (status == 0xFC) {
        playing = 0;
        ext_first_step = 0;
    } else if (status == 0xF8) {
        uint32_t at = now - (samples_ago < now ? samples_ago : now);   /* when the master sent it */
        uint32_t last = ext_count ? ext_times[(ext_count - 1u) % EXT_HISTORY] : 0u;
        int32_t gap = (int32_t)(at - last);
        if (ext_count && gap > (int32_t)(DV_FS / 2u)) {   /* the clock came back */
            ext_count = 0;
            ext_locked = 0;
            ext_align = 1;
            ext_clean = 0;
            suspect_k = 0;
            suspect_cnt = 0;
        }
        ext_add_tick(at);
    }
}

int dv_clock_begin(int bpm)
{
    int flags = 0;
    float prev_step_len = step_len_now;
    float step_len = (float)DV_FS * 15.0f / (float)bpm;   /* samples per 1/16 */
    if (dv_setting(DV_SET_CLOCK_SOURCE) == 1 ||
        (ext_locked && now - ext_times[(ext_count - 1u) % EXT_HISTORY] > (uint32_t)DV_FS)) {
        ext_locked = 0;                         /* internal only or clock gone: back to our own tempo */
        ext_count = 0;
        ext_align = 1;
        ext_clean = 0;
        suspect_k = 0;
        suspect_cnt = 0;
    }
    if (ext_locked || (ext_count >= 2u && ext_period > 1.0f &&
                       now - ext_times[(ext_count - 1u) % EXT_HISTORY] <= (uint32_t)(DV_FS / 2u))) {
        step_len = ext_period * 6.0f;
        if (playing && !ext_first_step && !ext_phase_pending && ext_count <= 7u &&
            prev_step_len > 1.0f && step_len != prev_step_len) {
            to_next_step *= step_len / prev_step_len;
        }
    }
    step_len_now = step_len;
    if (restart) {
        restart = 0;
        to_next_step = 0.0f;
        flags |= DV_CLOCK_RESTART;
    }
    if (ext_first_step && !ext_phase_pending) {
        ext_first_wait += DV_BLOCK;
        if (ext_first_wait > (uint32_t)(DV_FS / 5u)) {   /* >200 ms with no tick after Start: start anyway */
            ext_first_step = 0;
            ext_align = 1;
            to_next_step = 0.0f;
            flags |= DV_CLOCK_RESTART;
        }
    }
    if (ext_phase_pending) {                    /* a 1/16 boundary of the master is now (or more, ticks lost) */
        ext_steps += (int32_t)ext_phase_pending;
        ext_phase_pending = 0;
        if (ext_first_step) {                   /* after Start: step 0 falls on this tick */
            ext_first_step = 0;
            ext_align = 0;
            to_next_step = 0.0f;
            flags |= DV_CLOCK_RESTART;
            ext_steps = int_steps;
        } else if (ext_align) {                 /* no Start seen: take the nearest boundary */
            ext_align = 0;
            ext_steps = to_next_step > step_len * 0.5f ? int_steps - 1 : int_steps;
        }
        if (playing && ext_locked) {
            /* samples until we play the step the master is playing now (negative: played already) */
            float ago = dv_clampf(ext_phase_ago, -step_len, step_len);   /* (a slow Bluetooth link: up to a step) */
            float error = to_next_step + ago + (float)(ext_steps - int_steps) * step_len
                        - (float)dv_setting(DV_SET_CLOCK_OFFSET) * ((float)DV_FS / 1000.0f);   /* + plays later */
            /* a gentle pull keeps the jitter out; a big error (the master jumped tempo or position) is
               taken faster, so the grid is back in a second or so, not five */
            float big = 2.0f * ((float)DV_FS / 1000.0f) + 3.0f * ext_jitter, mag = error < 0.0f ? -error : error;
            to_next_step -= error * (mag > big ? 0.5f : 0.15f);
        }
    }
    block_start = now;
    block_pos = 0;
    now += DV_BLOCK;
    return flags;
}

/* Audio the platform could not render in time (an overrun that swallowed a whole half buffer): the
 * codec played on, so our time moves on by as much and the steps that fell inside it are owed. Without
 * this the samples we count fall behind the master's and the grid drifts each time the CPU peaks. */
void dv_clock_skip(uint32_t samples)
{
    now += samples;
    if (playing) {
        to_next_step -= (float)samples;
        if (out_running) {
            float tp = step_len_now > 6.0f ? step_len_now * (1.0f / 6.0f) : 1.0f;
            out_phase += (float)samples;
            if (out_phase > 4.0f * tp) out_phase = 4.0f * tp;
        }
    }
}

unsigned dv_clock_chunk(unsigned left, int *step)
{
    unsigned n = left;
    *step = 0;
    if (playing && !ext_first_step) {
        while (to_next_step < 1.0f && *step < 16) {   /* several only after dv_clock_skip */
            last_step_at = block_start + block_pos;
            int_steps++;
            (*step)++;
            to_next_step += step_len_now > 1.0f ? step_len_now : 1.0f;
        }
        if (to_next_step < 1.0f) to_next_step = 1.0f;
        if ((float)n > to_next_step) n = (unsigned)to_next_step;
        if (n == 0) n = 1;
        to_next_step -= (float)n;
    }
    block_pos += n;
    return n;
}

unsigned dv_clock_out(uint8_t *msgs, unsigned max_msgs)
{
    unsigned n = 0;
    if (!dv_setting(DV_SET_CLOCK_SEND) || ext_locked) {
        if (out_running && n < max_msgs) msgs[n++] = 0xFCu;
        out_running = 0;
        out_restart = 0;
        out_phase = 0.0f;
        return n;
    }
    float tp = step_len_now > 6.0f ? step_len_now * (1.0f / 6.0f) : 1.0f;
    if (out_running && !playing && n < max_msgs) {
        msgs[n++] = 0xFCu;
        out_running = 0;
        out_phase = 0.0f;
    }
    if (!playing) return n;
    if (out_restart || !out_running) {
        out_restart = 0;
        out_running = 1;
        out_phase = 0.0f;
        if (n < max_msgs) msgs[n++] = 0xFAu;
        if (n < max_msgs) msgs[n++] = 0xF8u;
    }
    out_phase += (float)DV_BLOCK;
    while (out_phase >= tp) {
        out_phase -= tp;
        if (n < max_msgs) msgs[n++] = 0xF8u;
    }
    return n;
}
