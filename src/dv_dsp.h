/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Small DSP helpers shared by the machines. Single precision only, no libm, no allocation. */
#ifndef DV_DSP_H
#define DV_DSP_H
#include <stdint.h>
#include "dv.h"

static inline float dv_clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

/* 2^x for x in about -30..30; relative error below 1e-4 */
static inline float dv_exp2(float x)
{
    int i = (int)x;
    if (x < (float)i) i--;
    float f = x - (float)i;
    float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    union { uint32_t u; float v; } s;
    i = i < -120 ? -120 : i > 120 ? 120 : i;
    s.u = (uint32_t)(i + 127) << 23;
    return p * s.v;
}

/* log2(x) for x > 0; absolute error below 1e-4; anything under 2^-40 reads as -40 */
static inline float dv_log2(float x)
{
    if (!(x > 9.094947e-13f)) return -40.0f;
    union { float v; uint32_t u; } s;
    s.v = x;
    float e = (float)(int)((s.u >> 23) & 255u) - 127.0f;
    s.u = (s.u & 0x007FFFFFu) | 0x3F800000u;
    float m = s.v;
    return e - 1.7417939f + (2.8212026f + (-1.4699568f + (0.44717955f - 0.056570851f * m) * m) * m) * m;
}

/* flush IEEE-754 subnormals to zero so silent decays never stall the FPU */
static inline float dv_ftz(float x) { return (x > -1e-18f && x < 1e-18f) ? 0.0f : x; }

/* 1st-order DC blocker (~10 Hz at 44.1 kHz) for waveguides and feedback loops */
typedef struct { float x1, y1; } dv_dcblock_t;
static inline float dv_dcblock(dv_dcblock_t *d, float x)
{
    float y = x - d->x1 + 0.995f * d->y1;
    d->x1 = x;
    d->y1 = dv_ftz(y);
    return y;
}

/* per-sample multiplier of an exponential decay with time constant ms */
static inline float dv_decay_ms(float ms)
{
    if (ms < 0.05f) ms = 0.05f;
    return dv_exp2(-1.442695f * 1000.0f / (ms * (float)DV_FS));
}

/* the same for a time given as "settles to about -40 dB in ms", as the Drelvarom programs do */
static inline float dv_settle_ms(float ms) { return dv_decay_ms(ms / 4.6f); }

/* sine of a phase in turns (0..1) */
static inline float dv_sin(float turns)
{
    float x = turns - (float)(int)turns;
    if (x < 0.0f) x += 1.0f;
    x = x < 0.5f ? x : x - 1.0f;                       /* -0.5..0.5 */
    float y = x * (8.0f - 16.0f * (x < 0.0f ? -x : x));  /* parabola through the peaks */
    return y * (0.775f + 0.225f * (y < 0.0f ? -y : y)); /* one correction step */
}

static inline float dv_sqrt(float x)
{
    if (x <= 0.0f) return 0.0f;
    union { float f; uint32_t u; } s = {x};
    s.u = 0x1FBD1DF5u + (s.u >> 1);                    /* first guess */
    s.f = 0.5f * (s.f + x / s.f);
    return 0.5f * (s.f + x / s.f);
}

/* angle of (x, y) in turns, 0..1, clockwise from the negative y axis (12 o'clock on a screen) */
static inline float dv_angle(float x, float y)
{
    float ax = x < 0.0f ? -x : x, ay = y < 0.0f ? -y : y;
    float lo = ax < ay ? ax : ay, hi = ax < ay ? ay : ax;
    if (hi == 0.0f) return 0.0f;
    float t = lo / hi;
    float a = t * (0.15931422f - t * t * (0.04677460f - t * t * 0.01280558f));   /* atan(t) / 2 pi */
    if (ax < ay) a = (y < 0.0f) ? a : 0.5f - a;        /* measured from the vertical */
    else a = (y < 0.0f) ? 0.25f - a : 0.25f + a;
    return x < 0.0f ? 1.0f - a : a;
}

/* smooth saturation: unity gain near zero, flat at +-1 */
static inline float dv_softclip(float x)
{
    if (x > 1.5f) return 1.0f;
    if (x < -1.5f) return -1.0f;
    return x - x * x * x * (4.0f / 27.0f);
}

typedef struct { uint32_t s; } dv_rng_t;
static inline uint32_t dv_rng_u32(dv_rng_t *r)
{
    uint32_t x = r->s ? r->s : 0x2545F491u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return r->s = x;
}
static inline float dv_rng_bipolar(dv_rng_t *r) { return (float)(int32_t)dv_rng_u32(r) * (1.0f / 2147483648.0f); }

/* state variable low-pass (Chamberlin); keep the cutoff under about fs / 8 */
typedef struct { float low, band, f, q; } dv_svf_t;
static inline void dv_svf_set(dv_svf_t *s, float hz, float damping)
{
    s->f = dv_clampf(6.2831853f * hz / (float)DV_FS, 0.001f, 0.75f);
    s->q = damping;
}
static inline float dv_svf_lp(dv_svf_t *s, float x)
{
    s->low += s->f * s->band;
    s->band += s->f * (x - s->low - s->q * s->band);
    return s->low;
}

/* Drelvarom pitch units (1536 per octave, 0 = C-1) to Hz */
static inline float dv_pitch_hz(float units) { return 8.1758f * dv_exp2(units * (1.0f / 1536.0f)); }

/* rising saw -1..1 at phase p (0..1) with a polyBLEP correction around the wrap */
static inline float dv_saw_blep(float p, float inc)
{
    float s = 2.0f * p - 1.0f;
    if (p < inc) { float t = p / inc; s -= t + t - t * t - 1.0f; }
    else if (p > 1.0f - inc) { float t = (p - 1.0f) / inc; s -= t * t + t + t + 1.0f; }
    return s;
}

/* band-limited pulse -1..1 with pulse width pw in (0.05..0.95) and DC offset removed */
static inline float dv_pulse_blep(float p, float inc, float pw)
{
    float s = p < pw ? 1.0f : -1.0f;
    if (inc > 0.0f) {
        if (p < inc) { float t = p / inc; s += t + t - t * t - 1.0f; }
        else if (p > 1.0f - inc) { float t = (p - 1.0f) / inc; s += t * t + t + t + 1.0f; }
        float q = p - pw;
        if (q < 0.0f) q += 1.0f;
        if (q < inc) { float t = q / inc; s -= t + t - t * t - 1.0f; }
        else if (q > 1.0f - inc) { float t = (q - 1.0f) / inc; s -= t * t + t + t + 1.0f; }
    }
    return s - (2.0f * pw - 1.0f);
}

/* the Drelvarom filter: a Chamberlin low-pass run twice per sample, resonance 0..127 */
typedef struct { float low, band, f, q; } dv_svf2_t;
static inline void dv_svf2_set(dv_svf2_t *s, float hz, float res)
{
    s->f = dv_clampf(3.14159265f * hz / (float)DV_FS, 0.0005f, 0.85f);
    s->q = 1.2f - dv_clampf(res, 0.0f, 127.0f) * (1.17f / 127.0f);
}
static inline float dv_svf2_step(dv_svf2_t *s, float x, float *hp_out, float *bp_out)
{
    float high = 0.0f;
    for (int i = 0; i < 2; i++) {
        s->low = dv_clampf(s->low + s->f * s->band, -2.5f, 2.5f);
        high = x - s->low - s->q * s->band;
        s->band = dv_clampf(s->band + s->f * high, -2.5f, 2.5f);
    }
    s->low = dv_ftz(s->low);
    s->band = dv_ftz(s->band);
    if (hp_out) *hp_out = high;
    if (bp_out) *bp_out = s->band;
    return s->low;
}
static inline float dv_svf2_lp(dv_svf2_t *s, float x) { return dv_svf2_step(s, x, 0, 0); }
static inline float dv_svf2_hp(dv_svf2_t *s, float x) { float hp = 0.0f; dv_svf2_step(s, x, &hp, 0); return hp; }
static inline float dv_svf2_bp(dv_svf2_t *s, float x) { float bp = 0.0f; dv_svf2_step(s, x, 0, &bp); return bp; }
#endif
