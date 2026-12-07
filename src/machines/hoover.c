/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Hoover: the dark rave stab of jungle and hardcore. Four detuned saws whose width moves (pulse-like)
 * swoop down onto each note from BEND semitones above, through a low-pass and a drive. It plays sparse
 * stabs in half-time from SEED (HITS in two bars), on a dark minor riff. SEQ rolls a new riff; the keys
 * move the root. With EDIT (KEYS) the riff rests and each key fires a stab on its note, swooping from BEND.
 * Each stab rises over a few milliseconds from where the last one is. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTEP 32
enum { BEND, DETUNE, CUTOFF, DRIVE, SEED, HITS, DECAY, OCTAVE, LEVEL, NPARAM };
static const dv_param_t PARAMS[NPARAM] = {
    {"BEND", 0, 24, 12, 0}, {"DETUNE", 0, 100, 60, 0}, {"CUTOFF", 0, 100, 45, 0}, {"DRIVE", 0, 100, 50, 0},
    {"SEED", 0, 127, 3, 0}, {"HITS", 1, 8, 3, 0},      {"DECAY", 0, 100, 40, 0},  {"OCTAVE", -1, 1, 0, 0},
    {"LEVEL", 0, 100, 60, 0},
};
static const int8_t LAYOUT[3][4] = {{BEND, DETUNE, CUTOFF, DRIVE}, {SEED, HITS, DECAY, OCTAVE}, {LEVEL, -1, -1, -1}};
static const char *const PAGES[3] = {"HOOVER", "RIFF", "LEVEL"};

static int16_t values[NPARAM];
static int8_t riff[NSTEP];
static volatile uint8_t at, regen = 1, lit;
static int16_t seen_seed = -1, seen_hits = -1;
static volatile int8_t root = 4;
static struct { float detune, cutoff, drive, decay, level; } k;
static struct { float ph[4], hz, bend, env, peak, att, pw; dv_svf2_t f; } v;

static void generate(void)
{
    static const int8_t notes[5] = {0, 3, 7, 10, -2};
    dv_rng_t r = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    for (int i = 0; i < NSTEP; i++) riff[i] = -128;
    for (int i = 0; i < values[HITS]; i++) {
        uint32_t x = dv_rng_u32(&r);
        riff[i == 0 ? 0 : (int)(x % NSTEP)] = notes[(x >> 8) % 5u];
    }
}
static void update(void)
{
    k.detune = (float)values[DETUNE] * 0.0003f;
    k.cutoff = 200.0f * dv_exp2((float)values[CUTOFF] * 0.05f);
    k.drive = 1.0f + (float)values[DRIVE] * 0.05f;
    k.decay = dv_decay_ms(80.0f * dv_exp2((float)values[DECAY] * 0.045f));
    float l = (float)values[LEVEL] * 0.01f;
    k.level = l * l;
    if (seen_seed >= 0 && (values[SEED] != seen_seed || values[HITS] != seen_hits)) {
        generate();
        regen = 0;
    }
    seen_seed = values[SEED]; seen_hits = values[HITS];
}
static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    seen_seed = values[SEED]; seen_hits = values[HITS];
    generate();
    regen = 0;
    update();
}
static void reset(void) { at = 0; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); regen = 1; }
static void key(int note) { if (note >= 0) root = (int8_t)((note + 5) % 12); }
static void stab(int semis)                      /* semis over E (root 4 = E3, as the riff) */
{
    v.hz = 164.8f * dv_exp2((float)(semis - 4 + 12 * values[OCTAVE]) * (1.0f / 12.0f));
    v.bend = (float)values[BEND];
    v.peak = 0.85f; v.att = 66.0f; lit = 4;
}
/* KEYS: a stab on the key's note over the root; it dies away by itself (DECAY) */
static void play(int semi, int on) { if (on) stab(root + semi); }

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    if (regen) { regen = 0; generate(); }
    if (lit) lit--;
    uint32_t song = dv_song_step();                 /* half-time: a note on every other 1/16, from the song position (dv_song_step), never counted here: always on the bar */
    if (song & 1u) return;
    at = (uint8_t)((song / 2u) % NSTEP);               /* half-time */
    int8_t n = riff[at];
    if (n != -128 && !dv_keys_on(&DV_HOOVER)) stab(n + root);
    at = (uint8_t)((at + 1u) % NSTEP);
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    dv_svf2_set(&v.f, k.cutoff * (0.6f + v.env), 40.0f);
    static const float spread[4] = {-1.5f, -0.5f, 0.5f, 1.5f};
    /* the swoop: the bend at the ends of the block, the pitch moved in a straight line between them */
    float bend_end = v.bend * dv_exp2(-0.0010103f * (float)n);      /* 0.9993 per sample */
    float hz = v.hz * dv_exp2(v.bend * (1.0f / 12.0f)), hz_step = (v.hz * dv_exp2(bend_end * (1.0f / 12.0f)) - hz) / (float)n;
    v.bend = bend_end;
    for (unsigned i = 0; i < n; i++) {
        if (v.att > 0.0f) { v.env += (v.peak - v.env) / v.att; v.att -= 1.0f; } else v.env *= k.decay;
        hz += hz_step;
        v.pw += 0.3f * inv; if (v.pw >= 1.0f) v.pw -= 1.0f;
        float pw_off = 0.35f + 0.25f * dv_sin(v.pw);
        float sum = 0.0f;
        for (int o = 0; o < 4; o++) {
            float inc = hz * (1.0f + spread[o] * k.detune) * inv;
            v.ph[o] += inc; if (v.ph[o] >= 1.0f) v.ph[o] -= 1.0f;
            float p2 = v.ph[o] + pw_off; if (p2 >= 1.0f) p2 -= 1.0f;
            sum += dv_saw_blep(v.ph[o], inc) - dv_saw_blep(p2, inc) * 0.7f;
        }
        float x = dv_svf2_lp(&v.f, sum * 0.2f);
        out[i] = dv_softclip(dv_softclip(x * k.drive) * v.env * k.level * 3.5f);
    }
}

/* the picture: a vortex, three arms of light turning round the middle, flung out and brightened by each
   stab and bent by BEND; the riff rings it, a point per step of its two bars, the stab playing white */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float hit = dv_clampf(v.env * 1.4f, 0.0f, 1.0f), bend = (float)values[BEND] * 0.004f;
    for (int arm = 0; arm < 3; arm++)
        for (int p = 0; p < 16; p++) {
            float f = (float)p / 16.0f, a = (float)arm / 3.0f + f * (0.6f + bend) - t * 0.08f, r = 6.0f + f * (40.0f + hit * 16.0f);
            float px = cx + r * dv_sin(a), py = cy - r * dv_sin(a + 0.25f);
            dv_glow(fb, px, py, 5.0f + f * 5.0f, arm ? DV_C_K3 : DV_C_LIME, (0.55f + hit * 0.7f) * (1.0f - f * 0.5f));
            if (!(p & 3)) dv_disc(fb, px, py, 1.2f, DV_C_TEXT);
        }
    for (int i = 0; i < NSTEP; i++) {
        float a = (float)i / (float)NSTEP, px = cx + 64.0f * dv_sin(a), py = cy - 64.0f * dv_sin(a + 0.25f);
        int on = riff[i] != -128, now = on && lit && (i + 1) % NSTEP == at;
        if (now) dv_glow(fb, px, py, 12.0f, DV_C_LIME, 1.0f);
        dv_disc(fb, px, py, on ? 2.5f : 0.8f, now ? DV_C_TEXT : on ? DV_C_LIME : DV_C_LINE);
    }
    dv_glow(fb, cx, cy, 10.0f + hit * 10.0f, DV_C_TEXT, 0.3f + hit * 0.6f);
}

const dv_machine_t DV_HOOVER = {
    "HOOVER", "HOOVER", 16, NPARAM, 3, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, play,
};
