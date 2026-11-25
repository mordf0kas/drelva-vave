/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* FX: the sound design between the breaks. A noise riser sweeps up through a band over the last RISE
 * bars of every phrase and drops away on the one; a dark wind (WIND) of filtered noise drifts under it;
 * ZAPS fires laser drops (a sine falling from high) on random off-beats. SEQ fires a riser now. Every
 * sound fades in from where it is: no jumps. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { RISE, PHRASE, WIND, ZAPS, TONE, LEVEL, NPARAM };
static const char *const PHRASES[3] = {"4 BAR", "8 BAR", "16 BAR"};
static const dv_param_t PARAMS[NPARAM] = {
    {"RISE", 1, 4, 2, 0}, {"PHRASE", 0, 2, 1, PHRASES}, {"WIND", 0, 100, 35, 0}, {"ZAPS", 0, 100, 25, 0},
    {"TONE", 0, 100, 50, 0}, {"LEVEL", 0, 100, 55, 0},
};
static const int8_t LAYOUT[2][4] = {{RISE, PHRASE, WIND, ZAPS}, {TONE, LEVEL, -1, -1}};
static const char *const PAGES[2] = {"FX", "LEVEL"};

static int16_t values[NPARAM];
static volatile uint8_t fire;
static uint16_t steps;
static dv_rng_t rng = {0xF00DFEEDu};
static struct { float wind, tone, level; } k;
static struct {
    float rise, rise_target, rise_inc, zap_env, zap_hz, zap_ph, wind_lp;
    dv_svf_t band, wind;
} v;
static volatile float shown_rise;

static void update(void)
{
    k.wind = (float)values[WIND] * 0.006f;
    k.tone = (float)values[TONE] * 0.01f;
    float l = (float)values[LEVEL] * 0.01f;
    k.level = l * l;
}
static void init(void) { for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def; update(); }
static void reset(void) { steps = 0; v.rise = 0.0f; v.rise_inc = 0.0f; }
static void action(void) { fire = 1; }

static void step(unsigned s16, float step_len)
{
    (void)s16;
    static const uint16_t phrase_bars[3] = {4, 8, 16};
    uint16_t phrase = (uint16_t)(phrase_bars[values[PHRASE]] * 16u), rise = (uint16_t)(values[RISE] * 16);
    if (rise > phrase) rise = phrase;
    steps = dv_song_step();                         /* from the song position (dv_song_step), never counted here: always on the bar */
    uint16_t pos = (uint16_t)(steps % phrase);
    if (fire || pos == (uint16_t)(phrase - rise)) {             /* the riser starts */
        fire = 0;
        v.rise_inc = 1.0f / ((float)rise * step_len);
    }
    if (pos == 0u && steps) v.rise_inc = -1.0f / (0.05f * (float)DV_FS);   /* drops on the one, in 50 ms */
    if ((s16 & 1u) && (float)(dv_rng_u32(&rng) >> 8) * (1.0f / 16777216.0f) < (float)values[ZAPS] * 0.004f) {
        v.zap_env = 0.8f;
        v.zap_hz = 3000.0f + (float)(dv_rng_u32(&rng) % 3000u);
    }
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    dv_svf_set(&v.band, 300.0f * dv_exp2(v.rise * (4.0f + 2.0f * k.tone)), 0.25f);
    dv_svf_set(&v.wind, 180.0f + 400.0f * k.tone, 0.3f);
    for (unsigned i = 0; i < n; i++) {
        v.rise += v.rise_inc;
        if (v.rise > 1.0f) { v.rise = 1.0f; v.rise_inc = 0.0f; }
        if (v.rise < 0.0f) { v.rise = 0.0f; v.rise_inc = 0.0f; }
        float noise = dv_rng_bipolar(&rng);
        dv_svf_lp(&v.band, noise);
        float riser = v.band.band * v.rise * v.rise * 1.8f;
        dv_svf_lp(&v.wind, noise);
        float wind = v.wind.band * k.wind * 2.0f;
        v.zap_env *= 0.9994f;
        v.zap_hz *= 0.9996f;                                       /* the laser falls */
        v.zap_ph += v.zap_hz * inv; if (v.zap_ph >= 1.0f) v.zap_ph -= 1.0f;
        float zap = dv_sin(v.zap_ph) * v.zap_env * 0.5f;
        out[i] = dv_softclip((riser + wind + zap) * k.level * 1.5f);
    }
    shown_rise = v.rise;
}

static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    int hh = (int)(shown_rise * (float)(h - 4));
    dv_rrect(fb, x, y, w, h, 4, DV_C_BASE);
    if (hh > 2) dv_rrect(fb, x + 4, y + h - hh, w - 8, hh, 3, dv_mix565(DV_C_DEEP, DV_C_TEXT, shown_rise));
    dv_fill(fb, x + 4, y + h - 3, (int)(k.wind * 160.0f), 2, DV_C_DIM);
}

const dv_machine_t DV_FX = {
    "FX", "FX", 18, NPARAM, 2, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, 0, visual, 0, 0,
};
