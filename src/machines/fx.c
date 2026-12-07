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
    float rise, rise_target, rise_inc, zap_env, zap_target, zap_att, zap_hz, zap_ph, wind_lp;
    dv_svf2_t band;
    dv_svf_t wind;
} v;
static volatile float shown_rise;

static void update(void)
{
    k.wind = (float)values[WIND] * 0.006f;
    k.tone = (float)values[TONE] * 0.01f;
    float l = (float)values[LEVEL] * 0.01f;
    k.level = l * l;
}
static void init(void) { for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def; v.zap_hz = 3000.0f; update(); }
static void reset(void) { steps = 0; fire = 0; v.rise = 0.0f; v.rise_inc = 0.0f; v.zap_env = 0.0f; v.zap_target = 0.0f; v.zap_att = 0.0f; }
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
        v.zap_target = 0.8f;
        v.zap_att = 66.0f;
        v.zap_hz = 3000.0f + (float)(dv_rng_u32(&rng) % 3000u);
    }
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    int playing = dv_is_playing();
    float wind_target = playing ? k.wind : 0.0f;
    float rise_inc = v.rise_inc;
    if (!playing) {
        rise_inc = v.rise > 0.0f ? -1.0f / (0.05f * (float)DV_FS) : 0.0f;
        v.rise_inc = rise_inc;
    }
    dv_svf2_set(&v.band, dv_clampf(300.0f * dv_exp2(v.rise * (4.0f + 2.0f * k.tone)), 80.0f, 12000.0f), 85.0f);
    dv_svf_set(&v.wind, 180.0f + 400.0f * k.tone, 0.3f);
    for (unsigned i = 0; i < n; i++) {
        v.rise += rise_inc;
        if (v.rise > 1.0f) { v.rise = 1.0f; v.rise_inc = 0.0f; rise_inc = 0.0f; }
        if (v.rise < 0.0f) { v.rise = 0.0f; v.rise_inc = 0.0f; rise_inc = 0.0f; }
        v.wind_lp += 0.002f * (wind_target - v.wind_lp);
        v.wind_lp = dv_ftz(v.wind_lp);
        float noise = dv_rng_bipolar(&rng);
        float riser = dv_svf2_bp(&v.band, noise) * v.rise * v.rise * 1.8f;
        dv_svf_lp(&v.wind, noise);
        float wind = v.wind.band * v.wind_lp * 2.0f;
        if (v.zap_att > 0.0f) { v.zap_env += (v.zap_target - v.zap_env) / v.zap_att; v.zap_att -= 1.0f; }
        else v.zap_env = dv_ftz(v.zap_env * 0.9994f);
        v.zap_hz *= 0.9996f;                                       /* the laser falls */
        v.zap_ph += v.zap_hz * inv; if (v.zap_ph >= 1.0f) v.zap_ph -= 1.0f;
        float zap = dv_sin(v.zap_ph) * v.zap_env * 0.5f;
        out[i] = dv_softclip((riser + wind + zap) * k.level * 1.5f);
    }
    shown_rise = v.rise;
}

/* the picture: the riser as sparks climbing, more and faster as it builds, piling into a glow at the top
   that drops away on the one; the wind as streaks drifting across; a zap flashes the screen's edge */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    float t = dv_ui_time(), rise = dv_clampf(shown_rise, 0.0f, 1.0f), zap = dv_clampf(v.zap_env, 0.0f, 1.0f);
    int sparks = 10 + (int)(rise * 40.0f);
    for (int i = 0; i < sparks; i++) {
        float speed = 0.15f + 0.5f * rise + 0.2f * dv_hash((uint32_t)i, 3u), u = t * speed + dv_hash((uint32_t)i, 5u);
        u -= (float)(int)u;
        float px = (float)x + dv_hash((uint32_t)i, 9u) * (float)w, py = (float)(y + h) - u * (float)h;
        dv_glow(fb, px, py, 4.0f + rise * 4.0f, i & 1 ? DV_C_LIME : DV_C_K4, (0.55f + 0.6f * rise) * (1.0f - u * 0.5f));
        dv_disc(fb, px, py, 0.9f, DV_C_TEXT);
    }
    dv_fill_glow(fb, x, y, w, 6, DV_C_K4, rise * 0.6f);
    for (int s = 0; s < 6; s++) {                            /* the wind */
        float u = t * (0.05f + 0.02f * (float)s) * (0.3f + k.wind * 3.0f) + dv_hash((uint32_t)s, 11u);
        u -= (float)(int)u;
        float py = (float)y + (0.2f + 0.12f * (float)s) * (float)h, px = (float)x + u * (float)w;
        dv_line_glow(fb, px - 30.0f, py, px, py, 1.5f, DV_C_K2, 0.35f + k.wind * 0.8f);
    }
    if (zap > 0.05f) { dv_fill_glow(fb, x, y, 3, h, DV_C_TEXT, zap); dv_fill_glow(fb, x + w - 3, y, 3, h, DV_C_TEXT, zap); }
}

const dv_machine_t DV_FX = {
    "FX", "FX", 18, NPARAM, 2, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, 0, visual, 0, 0,
};
