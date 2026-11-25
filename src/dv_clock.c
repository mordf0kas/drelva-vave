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
static uint32_t ext_n[EXT_HISTORY];  /* the master's number for each kept tick: a lost tick leaves a hole in them */
static uint32_t ext_n_last, ext_n_start;         /* the newest tick's number; the number of the tick after Start */
static float ext_period;           /* samples per MIDI tick (24 per quarter) */
static uint8_t ext_locked;
static volatile uint8_t ext_phase_pending, ext_first_step, ext_align;   /* ext_phase_pending: master 1/16s to take */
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

/* one master tick at sample time `at`: its number, the history, the tempo and, at each of the master's
 * 1/16s, where that boundary was.
 *
 * Ticks are numbered, not just counted. On a clean link (TRS, USB, timestamped Bluetooth: ticks land
 * within a fraction of a tick of the fitted line) a gap of two or more tick lengths means ticks were lost
 * on the way, and the new one takes the number it really has. Counting them (as this did) put every 1/16
 * a tick late for good after each lost tick (19 ms at 134 BPM), and the fit, which took them as evenly
 * spaced, bent the tempo for two beats: the grid wandered by tens of ms and never came back. On a noisy
 * link (untimestamped Bluetooth, which bunches ticks) a gap says nothing, so there each tick is the next.
 * Two long gaps in a row are not two losses but the master slowing down at once (to half time, say): the
 * first is numbered back and the fit starts again from these two ticks at the new tempo. */
static int8_t ext_run;             /* ticks in a row far off the line, + late, - early */
static uint32_t ext_extra_prev;    /* numbers the newest tick skipped as lost */
static int32_t ext_bound_extra_prev;             /* and the master 1/16s it added for them */
static void ext_add_tick(uint32_t at)
{
    uint32_t step_n = 1u;
    float gap = ext_count ? (float)(int32_t)(at - ext_times[(ext_count - 1u) % EXT_HISTORY]) : 0.0f;
    int long_gap = ext_count && ext_locked && gap > ext_period * 1.5f + 4.0f * ext_jitter;
    if (long_gap && !ext_extra_prev && ext_jitter < ext_period * 0.25f) {
        /* lost ticks leave a gap of a whole number of ticks; anything between is a change of tempo */
        float r = gap / ext_period;
        uint32_t k = r > 24.0f ? 24u : (uint32_t)(r + 0.5f);   /* (longer gaps reset the follower anyway) */
        float miss = r - (float)k;
        if (k >= 2u && miss < 0.2f && miss > -0.2f) step_n = k;
    }
    if (ext_extra_prev && ext_count && gap > ext_period * 1.25f) {   /* a second long gap: a slower tempo, nothing was lost */
        uint32_t last = ext_times[(ext_count - 1u) % EXT_HISTORY];
        ext_n_last -= ext_extra_prev;
        ext_steps -= ext_bound_extra_prev;
        ext_times[0] = last;                     /* the history: that tick alone, the fit learns the tempo again */
        ext_n[0] = ext_n_last;
        ext_count = 1u;
        ext_period = (float)(int32_t)(at - last);    /* followed at once; the fit takes over from 7 ticks */
        ext_jitter = ext_period;                     /* and no gap is read as a loss until the line is clean */
        step_n = 1u;
    }
    ext_extra_prev = step_n - 1u;
    ext_bound_extra_prev = 0;
    uint32_t n = ext_count ? ext_n_last + step_n : ext_n_start;
    uint32_t prev = ext_count ? ext_n_last : n - 1u;
    ext_times[ext_count % EXT_HISTORY] = at;
    ext_n[ext_count % EXT_HISTORY] = n;
    ext_count++;
    ext_n_last = n;
    float fitted = (float)(int32_t)(at - now);            /* the tick's time on the fitted line, from now */
    float slope = ext_period, mx = 0.0f, my = 0.0f;
    uint32_t base = at, n0 = n;
    if (ext_count >= 7u) {                  /* a 1/16 of history at least */
        /* a straight line through the recent ticks against their numbers (least squares): its slope is
           the tick length, and ticks that arrive bunched (Bluetooth sends several per connection event)
           average out */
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
            if (!ext_locked) ext_jitter = measured;           /* a new lock: trust no gap until the link proves clean */
            ext_period = ext_locked ? ext_period + (measured - ext_period) * 0.15f : measured;
            ext_locked = 1;
        }
        slope = measured;
        mx = sx / fn;
        my = sy / fn;
        fitted = (float)(int32_t)(base - now) + my + slope * ((float)(n - n0) - mx);
        float off = (float)(int32_t)(at - now) - fitted;
        /* how far ticks land from the line: settles fast after a lock (a tick lost early must be seen), then
           slowly */
        float rate = ext_count < 57u ? 1.0f / (float)(ext_count - 6u) : 0.02f;
        ext_jitter += ((off < 0.0f ? -off : off) - ext_jitter) * rate;
        /* four ticks in a row off the line on the same side: the master changed tempo. The two beats of
           history would bend the fit for seconds; keep only these four and learn the new tempo from them */
        float far = (float)DV_FS / 1000.0f + 4.0f * ext_jitter;
        ext_run = off > far ? (ext_run > 0 ? ext_run + 1 : 1) : off < -far ? (ext_run < 0 ? ext_run - 1 : -1) : 0;
        if (ext_run >= 4 || ext_run <= -4) {
            uint32_t t[4], k[4];
            for (uint32_t i = 0; i < 4u; i++) {
                t[i] = ext_times[(ext_count - 4u + i) % EXT_HISTORY];
                k[i] = ext_n[(ext_count - 4u + i) % EXT_HISTORY];
            }
            for (uint32_t i = 0; i < 4u; i++) { ext_times[i] = t[i]; ext_n[i] = k[i]; }
            ext_count = 4u;
            ext_period = (float)(int32_t)(t[3] - t[0]) / (float)(k[3] - k[0]);
            ext_jitter = ext_period;             /* no gap is a loss until the new line is clean */
            ext_run = 0;
        }
    }
    /* the master's 1/16 boundaries this tick reached (its own, or ones whose tick was lost): where the
       newest of them sits on the line */
    uint32_t pos = n - ext_n_start, before = prev - ext_n_start;
    uint32_t crossed = pos / 6u - (before + 6u * 4096u) / 6u + 4096u;   /* (prev may be one under the start) */
    if (crossed) {
        uint32_t b = n - pos % 6u;                            /* the newest boundary's tick number */
        float when = ext_count >= 7u ? (float)(int32_t)(base - now) + my + slope * ((float)(b - n0) - mx)
                                     : fitted - (float)(n - b) * ext_period;
        ext_phase_pending = (uint8_t)(ext_phase_pending + (crossed > 4u ? 4u : crossed));
        if (step_n > 1u) {                      /* the boundaries only the skipped numbers reached */
            uint32_t one = (pos - step_n + 1u) / 6u - (before + 6u * 4096u) / 6u + 4096u;
            ext_bound_extra_prev = (int32_t)(crossed - one);
        }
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
    if (ext_phase_pending) {                    /* a 1/16 boundary of the master is now (or more, ticks lost) */
        ext_steps += ext_phase_pending;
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
