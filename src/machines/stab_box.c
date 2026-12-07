/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Stab Box: dub techno chord stabs. Four band-limited saws play a chord, a resonant low-pass
 * pings open on each stab and closes with the amp envelope. The stabs follow a rhythm figure
 * (or SEQ), and the root can walk a short progression, one chord per bar. Send it to the
 * master delay for the full dub sound.
 *
 * The keyboard is the step editor on every page, as on Breaks: the sixteen white keys (F3 .. G5)
 * switch a stab on each step; the first black key CLEARs them. The keys light the stab steps, the step
 * playing blinks through. RHYTHM writes its figure again when it is turned; ROOT moves the chord. The
 * steps are parameters, so presets keep them.
 *
 * Ported from the Drelvarom program of the same name. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { CHORD, RHYTHM, PROG, ROOT, CUTOFF, ENV, DECAY, RES, DETUNE,
       GEN,                              /* the RHYTHM the steps were written from */
       S_STEP, NPARAM = S_STEP + 16 };
#define NCHORD 7
#define NRHYTHM 6
#define NPROG 5
#define NBAR 4

/* semitones above the root for the four saws */
static const int8_t CHORDS[NCHORD][4] = {
    {0, 3, 7, 12},   /* Min */
    {0, 3, 7, 10},   /* Min7 */
    {0, 3, 10, 14},  /* Min9 (no fifth) */
    {0, 7, 10, 15},  /* Dub: the classic open minor seventh voicing */
    {0, 5, 7, 12},   /* Sus4 */
    {0, 7, 12, 19},  /* Fifths */
    {0, 3, 10, 17},  /* Min11 */
};
static const char *const CHORD_NAMES[NCHORD] = {"MIN", "MIN7", "MIN9", "DUB", "SUS4", "5TH", "MIN11"};
/* bit n = a stab on step n */
static const uint16_t RHYTHMS[NRHYTHM] = {
    0x4444,  /* Off: every off-beat */
    0x2404,  /* Dub: off-beat, then a late answer */
    0x4848,  /* Push: on the "a" of 2 and 4 */
    0x2492,  /* 3/16: every third step */
    0x0004,  /* One: a single stab per bar */
    0x0000,  /* Man: only SEQ */
};
static const char *const RHYTHM_NAMES[NRHYTHM] = {"OFF", "DUB", "PUSH", "3/16", "ONE", "MAN"};
/* root offset in semitones for each of four bars */
static const int8_t PROGS[NPROG][NBAR] = {
    {0, 0, 0, 0}, {0, 0, -4, -4}, {0, 0, 5, 5}, {0, -2, 0, -2}, {0, 0, -2, -5}};
static const char *const PROG_NAMES[NPROG] = {"STAY", "I-VI", "I-IV", "I-VII", "FALL"};

static const dv_param_t PARAMS[NPARAM] = {
    {"CHORD", 0, NCHORD - 1, 3, CHORD_NAMES}, {"RHYTHM", 0, NRHYTHM - 1, 1, RHYTHM_NAMES},
    {"PROG", 0, NPROG - 1, 0, PROG_NAMES},    {"ROOT", -12, 12, -5, 0},
    {"CUTOFF", 0, 100, 30, 0}, {"ENV", 0, 100, 55, 0}, {"DECAY", 0, 100, 35, 0}, {"RESO", 0, 100, 50, 0},
    {"DETUNE", 0, 100, 40, 0},
    {"GEN", -1, 32767, -1, 0},
#define S4 {"STEP", 0, 1, 0, 0}, {"STEP", 0, 1, 0, 0}, {"STEP", 0, 1, 0, 0}, {"STEP", 0, 1, 0, 0}
    S4, S4, S4, S4,
#undef S4
};
static const int8_t LAYOUT[3][4] = {{CHORD, RHYTHM, PROG, ROOT}, {CUTOFF, ENV, DECAY, RES}, {DETUNE, -1, -1, -1}};
static const char *const PAGES[3] = {"CHORD", "FILTER", "VOICE"};

static int16_t values[NPARAM];
static volatile uint8_t bar, stab_now;
static volatile uint16_t flash;                 /* samples the picture stays lit after a stab */
static volatile int8_t transpose, live_semi;    /* live_semi: KEYS, the chord's root from the keys */
static volatile uint8_t step_now = 255;
static struct { float cutoff_units, env_units, res, amp_decay, filt_decay, detune_units; } k;
static struct {
    float phase[4], env, env_target, fenv, fenv_target;
    dv_svf2_t filter;
} v = {{0.0f, 0.25f, 0.5625f, 0.8125f}, 0.0f, 0.0f, 0.0f, 0.0f, {0.0f, 0.0f, 0.0f, 0.0f}};   /* spread: no flam at the start */

static void update(void)
{
    if (values[GEN] != values[RHYTHM]) {          /* RHYTHM turned: its figure into the steps */
        values[GEN] = values[RHYTHM];
        for (int i = 0; i < 16; i++) values[S_STEP + i] = (int16_t)((RHYTHMS[values[RHYTHM]] >> i) & 1u);
    }
    /* 60 ms .. 1.5 s, exponential */
    float decay = 60.0f * dv_exp2((float)values[DECAY] * 0.01f * 4.6439f);
    k.cutoff_units = 6000.0f + (float)values[CUTOFF] * 70.0f;   /* about 120 Hz .. 1.6 kHz before the envelope */
    k.env_units = (float)values[ENV] * 60.0f;                   /* up to about 4 octaves of ping */
    k.res = (float)values[RES] * 1.2f;
    k.amp_decay = dv_settle_ms(decay);
    k.filt_decay = dv_settle_ms(decay * 0.5f);
    k.detune_units = (float)values[DETUNE] * 0.12f;             /* up to about 10 cents per voice */
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    bar = 0;
    transpose = 0;
    update();
}

static void reset(void) { bar = 0; }
static void action(void) { stab_now = 1; }
static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static void key(int note)
{
    if (note < 0) return;
    for (int i = 0; i < 16; i++)
        if (WHITE[i] == note) values[S_STEP + i] = (int16_t)!values[S_STEP + i];
    if (note == 1)
        for (int i = 0; i < 16; i++) values[S_STEP + i] = 0;
}
static uint32_t leds(void)
{
    uint32_t on = 0;
    int now = dv_is_playing() ? step_now : -1;
    for (int i = 0; i < 16; i++)
        if ((values[S_STEP + i] != 0) != (now == i)) on |= 1u << WHITE[i];
    return on;
}

static void step(unsigned s16, float step_len)
{
    (void)step_len;
    bar = (uint8_t)((dv_song_step() / 16u) % NBAR);   /* from the song position (dv_song_step), never counted here: always on the bar */
    step_now = (uint8_t)(s16 & 15u);
    if (values[S_STEP + (s16 & 15u)] && !dv_keys_on(&DV_STAB_BOX)) stab_now = 1;   /* KEYS: the keys play it */
}

/* KEYS: a stab of the chord on the key played */
static void play(int semi, int on)
{
    if (!on) return;
    live_semi = (int8_t)semi;
    stab_now = 1;
}

static void render(float *out, unsigned n)
{
    float inv_fs = 1.0f / (float)DV_FS, inc[4];
    int shift = dv_keys_on(&DV_STAB_BOX) ? live_semi : transpose + PROGS[values[PROG]][bar];
    float root = 4.0f * 1536.0f + (float)(values[ROOT] + shift) * 128.0f;   /* C3; ROOT -5: G2 */
    if (stab_now) {
        stab_now = 0;
        v.env_target = v.fenv_target = 1.0f;
        flash = 5000;
    }
    for (int o = 0; o < 4; o++) {
        float units = root + (float)CHORDS[values[CHORD]][o] * 128.0f + (float)(o - 1) * k.detune_units;
        inc[o] = dv_pitch_hz(dv_clampf(units, 0.0f, 14000.0f)) * inv_fs;
    }
    for (unsigned i = 0; i < n; i++) {
        float sum = 0.0f;
        for (int o = 0; o < 4; o++) {
            v.phase[o] += inc[o];
            if (v.phase[o] >= 1.0f) v.phase[o] -= 1.0f;
            sum += dv_saw_blep(v.phase[o], inc[o]);
        }
        v.env += (v.env_target - v.env) * 0.045f;
        v.env_target *= k.amp_decay;
        v.fenv += (v.fenv_target - v.fenv) * 0.045f;
        v.fenv_target *= k.filt_decay;
        if ((i & 7u) == 0u) dv_svf2_set(&v.filter, dv_pitch_hz(k.cutoff_units + v.fenv * k.env_units), k.res);
        float x = dv_svf2_lp(&v.filter, sum * 0.25f) * v.env;
        out[i] = dv_softclip(x * 1.5f);
    }
    v.env = dv_ftz(v.env);
    v.env_target = dv_ftz(v.env_target);
    v.fenv = dv_ftz(v.fenv);
    v.fenv_target = dv_ftz(v.fenv_target);
    flash = (uint16_t)(flash > n ? flash - n : 0u);
}

/* the picture: the chord as four beams of light standing where its notes are (the root left, the rest by
   their interval), burning white on each stab and fading; the progression's bars across the top, the
   sixteen steps along the bottom with the one playing lit */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float lit = (float)flash * (1.0f / 5000.0f), cy = (float)y + (float)h * 0.45f;
    int last_x = -1, last_y = 0;
    for (int o = 0; o < 4; o++) {
        int tone = CHORDS[values[CHORD]][o], bx = x + 22 + tone * (w - 44) / 19;
        float bh = (float)h * (0.25f + 0.5f * lit) + (float)(3 - o) * 3.0f;
        dv_fill_glow(fb, bx - 6, (int)(cy - bh * 0.5f), 12, (int)bh, o == 0 ? DV_C_LIME : DV_C_K2, 0.08f + lit * 0.35f);
        dv_line(fb, (float)bx, cy - bh * 0.5f, (float)bx, cy + bh * 0.5f, 2.0f, dv_mix565(o == 0 ? DV_C_LIME : DV_C_K2, DV_C_TEXT, lit));
        dv_glow(fb, (float)bx, cy, 14.0f + lit * 14.0f, o == 0 ? DV_C_LIME : DV_C_K2, 0.3f + lit);
        int ny = (int)cy - tone * 2;
        if (last_x >= 0) dv_line_glow(fb, (float)last_x, (float)last_y, (float)bx, (float)ny, 1.0f, DV_C_DIM, 0.5f);
        last_x = bx; last_y = ny;
    }
    for (int b = 0; b < NBAR; b++)
        dv_fill(fb, x + w - 4 - (NBAR - b) * 18, y + 2, 14, 3, b == bar && s16 < 16u ? DV_C_LIME : DV_C_LINE);
    for (int i = 0; i < 16; i++) {
        float px = (float)x + 14.0f + (float)i * (float)(w - 28) / 15.0f, py = (float)(y + h - 8);
        int on = values[S_STEP + i] != 0, now = i == (int)s16;
        if (now && on) dv_glow(fb, px, py, 10.0f, DV_C_LIME, 0.9f);
        dv_disc(fb, px, py, on ? 2.6f : 1.2f, now ? DV_C_TEXT : on ? DV_C_LIME : DV_C_LINE);
    }
}

const dv_machine_t DV_STAB_BOX = {
    "STAB BOX", "STAB", 4, NPARAM, 3, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render, action, key, visual, leds, play,
};
