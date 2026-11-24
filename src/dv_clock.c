/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The shared clock (dv_clock.h). Moved out of dv_core.c unchanged in behaviour, so Ecossistema follows
 * an outside clock the same way. */
#include "dv.h"
#include "dv_dsp.h"
#include "dv_clock.h"

static uint8_t playing;
static volatile uint8_t restart;
static float to_next_step;         /* samples until the next 1/16 */
static float step_len_now;
static uint32_t block_start, block_pos, last_step_at;

/* external clock */
#define EXT_HISTORY 48u            /* ticks kept: two beats */
static uint32_t now;               /* samples rendered so far */
static uint32_t ext_times[EXT_HISTORY], ext_count;
static float ext_period;           /* samples per MIDI tick (24 per quarter) */
static uint8_t ext_locked, ext_tick;             /* ext_tick: 0..5 inside the 1/16 */
static volatile uint8_t ext_phase_pending, ext_first_step, ext_align;
static int32_t ext_steps, int_steps;             /* 1/16 boundaries: the master's, ours */
static float ext_phase_ago;        /* how long before this block the master's 1/16 boundary was, in samples */
static uint32_t ext_gaps;          /* ticks that came a tick or more late: lost on the way (SYSTEM shows it) */
static float ext_jitter;           /* how far ticks land from the fitted line, smoothed, in samples */

int dv_is_playing(void) { return playing; }
int dv_clock_is_external(void) { return ext_locked; }
uint32_t dv_clock_now(void) { return now; }
float dv_clock_step_len(void) { return step_len_now; }
uint32_t dv_last_step_sample(void) { return last_step_at; }
int dv_clock_ext_tenths(void) { return ext_locked ? (int)((float)DV_FS * 25.0f / ext_period + 0.5f) : 0; }
unsigned dv_clock_gaps(void) { return ext_gaps; }
float dv_clock_jitter_ms(void) { return ext_jitter * (1000.0f / (float)DV_FS); }
int dv_clock_ext_bpm(void) { return ext_locked ? (int)((float)DV_FS * 2.5f / ext_period + 0.5f) : 0; }

float dv_step_phase(void)
{
    if (!playing || step_len_now <= 0.0f) return 0.0f;
    return dv_clampf(1.0f - to_next_step / step_len_now, 0.0f, 1.0f);
}

void dv_clock_reset(void)
{
    playing = 0;
    to_next_step = 0.0f;
}

void dv_clock_toggle(void)
{
    playing = !playing;
    if (playing) { restart = 1; ext_align = 1; }
}

/* one master tick at sample time `at`: the history, the tempo and, every sixth tick, the master's 1/16 */
static void ext_add_tick(uint32_t at)
{
    ext_times[ext_count % EXT_HISTORY] = at;
    ext_count++;
    float fitted = (float)(int32_t)(at - now);            /* the tick's time on the fitted line, from now */
    if (ext_count >= 7u) {                  /* a 1/16 of history at least */
        /* a straight line through the recent ticks (least squares): its slope is the tick length, and
           ticks that arrive bunched (Bluetooth sends several per connection event) average out */
        uint32_t n = ext_count < EXT_HISTORY ? ext_count : EXT_HISTORY, first = ext_count - n;
        uint32_t base = ext_times[first % EXT_HISTORY];
        float sx = 0.0f, sy = 0.0f, sxx = 0.0f, sxy = 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            float x = (float)i, y = (float)(int32_t)(ext_times[(first + i) % EXT_HISTORY] - base);
            sx += x; sy += y; sxx += x * x; sxy += x * y;
        }
        float fn = (float)n, den = fn * sxx - sx * sx;
        float measured = den > 0.0f ? (fn * sxy - sx * sy) / den : ext_period;
        if (measured > 1.0f) {
            ext_period = ext_locked ? ext_period + (measured - ext_period) * 0.15f : measured;
            ext_locked = 1;
        }
        float mx = sx / fn, my = sy / fn;
        fitted = (float)(int32_t)(base - now) + my + measured * ((float)(n - 1u) - mx);
        float off = (float)(int32_t)(at - now) - fitted;
        ext_jitter += ((off < 0.0f ? -off : off) - ext_jitter) * 0.02f;
    }
    if (ext_tick == 0) { ext_phase_pending = 1; ext_phase_ago = -fitted; }
    ext_tick = (uint8_t)((ext_tick + 1u) % 6u);
}

void dv_midi_realtime(uint8_t status) { dv_midi_realtime_late(status, 0u); }

void dv_midi_realtime_late(uint8_t status, uint32_t samples_ago)
{
    if (dv_setting(DV_SET_CLOCK_SOURCE) == 1) return;   /* internal only */
    if (status == 0xFA) {                       /* start: the next tick is step 0 */
        playing = 1;
        ext_tick = 0;
        ext_first_step = 1;
    } else if (status == 0xFB) {
        playing = 1;
        ext_align = 1;
    } else if (status == 0xFC) {
        playing = 0;
    } else if (status == 0xF8) {
        uint32_t at = now - (samples_ago < now ? samples_ago : now);   /* when the master sent it */
        uint32_t last = ext_count ? ext_times[(ext_count - 1u) % EXT_HISTORY] : 0u;
        int32_t gap = (int32_t)(at - last);
        if (ext_locked && (float)gap > ext_period * 1.7f && gap <= (int32_t)(DV_FS / 2u)) ext_gaps++;
        if (ext_count && gap > (int32_t)(DV_FS / 2u)) {   /* the clock came back */
            ext_count = 0;
            ext_locked = 0;
            ext_align = 1;
        }
        ext_add_tick(at);
    }
}

int dv_clock_begin(int bpm)
{
    int flags = 0;
    float step_len = (float)DV_FS * 15.0f / (float)bpm;   /* samples per 1/16 */
    if (ext_locked && now - ext_times[(ext_count - 1u) % EXT_HISTORY] > (uint32_t)DV_FS) {
        ext_locked = 0;                         /* clock gone: back to our own tempo */
        ext_count = 0;
    }
    if (ext_locked) step_len = ext_period * 6.0f;
    step_len_now = step_len;
    if (restart) {
        restart = 0;
        to_next_step = 0.0f;
        flags |= DV_CLOCK_RESTART;
    }
    if (ext_phase_pending) {                    /* a 1/16 boundary of the master is now */
        ext_phase_pending = 0;
        ext_steps++;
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
                        + (float)dv_setting(DV_SET_CLOCK_OFFSET) * ((float)DV_FS / 1000.0f);
            to_next_step -= error * 0.15f;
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
    if (playing) to_next_step -= (float)samples;
}

unsigned dv_clock_chunk(unsigned left, int *step)
{
    unsigned n = left;
    *step = 0;
    if (playing) {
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
