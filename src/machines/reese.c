/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Reese: the drum and bass bass. Two oscillators a few cents apart (DETUNE) beat slowly against each other
 * so the tone turns over and over. They are square waves (odd harmonics only) on a low root whose
 * fundamental is filtered out, so the bass is heard by its third and fifth, as in dark drum and bass wubs;
 * DRIVE roughens them before the filter, so it stays dark. A 24 dB low-pass (CUTOFF, RESO) wobbles with a synced LFO (MOVE, RATE: 1/8
 * to 4 bars, a wub on the beat by default) and opens with each note (ENV). It plays its own half-time
 * line, mostly the root, long notes that slide into each other (NOTES in two bars, SLIDE how often they
 * glide); notes hold at SUSTAIN until the next one and fade when the transport stops. SEQ rolls a new
 * line; the keys move the root. With EDIT (KEYS) the line rests and the keys play it: held, the note sustains;
 * a key pressed while another is held glides there (legato). Notes rise over a few milliseconds and the
 * saws are never restarted: no clicks. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTEP 32
enum { DETUNE, CUTOFF, RESO, DRIVE, ENV, MOVE, RATE, DECAY /* SUSTAIN */, SEED, NOTES, SLIDE, SCALE, OCTAVE, LEVEL, NPARAM };
static const char *const SCALES[3] = {"MINOR", "PHRYG", "ROOT+5"};
static const char *const RATES[6] = {"1/8", "1/4", "1/2", "1 BAR", "2 BAR", "4 BAR"};
static const dv_param_t PARAMS[NPARAM] = {
    {"DETUNE", 0, 100, 40, 0}, {"CUTOFF", 0, 100, 32, 0}, {"RESO", 0, 100, 25, 0}, {"DRIVE", 0, 100, 40, 0},
    {"ENV", 0, 100, 45, 0},    {"MOVE", 0, 100, 65, 0},   {"RATE", 0, 5, 1, RATES}, {"SUSTAIN", 0, 100, 90, 0},
    {"SEED", 0, 127, 9, 0},    {"NOTES", 1, 8, 3, 0},     {"SLIDE", 0, 100, 40, 0}, {"SCALE", 0, 2, 1, SCALES},
    {"OCTAVE", -1, 1, 0, 0},   {"LEVEL", 0, 100, 80, 0},
};
static const int8_t LAYOUT[4][4] = {{DETUNE, CUTOFF, RESO, DRIVE}, {ENV, MOVE, RATE, DECAY},
                                    {SEED, NOTES, SLIDE, SCALE}, {OCTAVE, LEVEL, -1, -1}};
static const char *const PAGES[4] = {"REESE", "MOVE", "LINE", "VOICE"};

static int16_t values[NPARAM];
static int8_t line_note[NSTEP];                  /* semitones, or -128: holds what was playing */
static uint8_t line_slide[NSTEP];
static volatile uint8_t at, regen = 1;
static int16_t seen_seed = -1, seen_notes = -1, seen_slide = -1, seen_scale = -1;
static volatile int8_t root;
static volatile uint8_t held;                    /* KEYS: a key is down */
static struct { float detune, cutoff_oct, res, drive, env_amt, move, sustain, level; } k;
static struct {
    float ph[3], hp, hz, target, glide, amp, peak, att, fenv, lfo, lfo_inc;
    dv_svf2_t filter, filter2;
    dv_svf_t hp2;
} v;

static void generate(void)
{
    static const int8_t scales[3][5] = {{0, 0, 3, 7, -2}, {0, 0, 1, 3, 7}, {0, 0, 7, -5, 12}};   /* mostly the root */
    dv_rng_t r = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    for (int i = 0; i < NSTEP; i++) { line_note[i] = -128; line_slide[i] = 0; }
    int n = values[NOTES];
    for (int i = 0; i < n; i++) {
        int pos = i == 0 ? 0 : (int)(dv_rng_u32(&r) % (NSTEP / 2u)) * 2;   /* on the eighths */
        uint32_t x = dv_rng_u32(&r);
        line_note[pos] = (int8_t)(i == 0 ? 0 : scales[values[SCALE]][x % 5u]);
        line_slide[pos] = (uint8_t)((int)((x >> 8) % 100u) < values[SLIDE] && i);
    }
}

static void update(void)
{
    k.detune = (float)values[DETUNE] * 0.00006f;                 /* up to 0.6 % apart, about 10 cents */
    k.cutoff_oct = (float)values[CUTOFF] * 0.06f;
    k.res = (float)values[RESO] * 0.7f;
    k.drive = 1.0f + (float)values[DRIVE] * 0.04f;
    k.env_amt = (float)values[ENV] * 0.04f;
    k.move = (float)values[MOVE] * 0.025f;
    k.sustain = (float)values[DECAY] * 0.01f;
    float l = (float)values[LEVEL] * 0.01f;
    k.level = l * l;
    if (seen_seed >= 0 && (values[SEED] != seen_seed || values[NOTES] != seen_notes ||
                           values[SLIDE] != seen_slide || values[SCALE] != seen_scale)) {
        generate();
        regen = 0;
    }
    seen_seed = values[SEED]; seen_notes = values[NOTES];
    seen_slide = values[SLIDE]; seen_scale = values[SCALE];
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    seen_seed = values[SEED]; seen_notes = values[NOTES];
    seen_slide = values[SLIDE]; seen_scale = values[SCALE];
    generate();
    regen = 0;
    update();
}
static void reset(void) { at = 0; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); regen = 1; }
static void key(int note) { if (note >= 0) root = (int8_t)((note + 1) % 12); }
/* KEYS: semi over the root, in the line's register (E1 for root 0) */
static void play(int semi, int on)
{
    if (!on) { held = 0; return; }
    v.target = 41.2f * dv_exp2((float)(root + semi + 12 * values[OCTAVE]) * (1.0f / 12.0f));
    if (held) v.glide = 0.0004f;                 /* legato: slide, no new attack */
    else { v.glide = 0.02f; v.peak = 0.8f; v.att = 132.0f; v.fenv = 1.0f; }
    held = 1;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    static const float sixteenths[6] = {2, 4, 8, 16, 32, 64};
    if (regen) { regen = 0; generate(); }
    v.lfo_inc = 1.0f / (sixteenths[values[RATE]] * step_len);
    /* half-time: the 32 steps of the line take four bars */
    uint32_t song = dv_song_step();                 /* half-time: a note on every other 1/16, from the song position (dv_song_step), never counted here: always on the bar */
    if (song & 1u) return;
    at = (uint8_t)((song / 2u) % NSTEP);
    int8_t n = line_note[at];
    if (n != -128 && !dv_keys_on(&DV_REESE)) {
        int semis = n + root + 12 * values[OCTAVE];
        v.target = 41.2f * dv_exp2((float)semis * (1.0f / 12.0f));        /* E1: heard by its 3rd, 5th, 7th */
        v.glide = line_slide[at] ? 0.0004f : 0.02f;
        if (!line_slide[at]) { v.peak = 0.8f; v.att = 132.0f; v.fenv = 1.0f; }
    }
    at = (uint8_t)((at + 1u) % NSTEP);
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    {
        static const uint8_t sixteenths[6] = {2, 4, 8, 16, 32, 64};
        v.lfo = dv_song_cycle(sixteenths[values[RATE]]);   /* the wub on the beat: from the song position */
    }
    float oct = k.cutoff_oct + k.move * dv_sin(v.lfo) + k.env_amt * v.fenv;
    dv_svf2_set(&v.filter, 50.0f * dv_exp2(dv_clampf(oct, 0.0f, 7.0f)), k.res);
    v.filter2.f = v.filter.f; v.filter2.q = 1.2f;
    dv_svf_set(&v.hp2, 90.0f, 1.4f);                    /* the second pole pair, no resonance */
    v.fenv = dv_ftz(v.fenv * dv_exp2(-15.0f * (float)n * inv));
    /* after the rise the note settles to SUSTAIN and holds; stopped, it fades in about 80 ms */
    int keys = dv_keys_on(&DV_REESE), sound = keys ? held : dv_is_playing();   /* KEYS: while a key is down */
    float hold = sound ? v.peak * k.sustain : 0.0f, settle = sound ? 0.9998f : 0.9994f;
    float wub = 1.0f - k.move * 0.2f * (0.5f - 0.5f * dv_sin(v.lfo));      /* the level dips with the filter */
    for (unsigned i = 0; i < n; i++) {
        if (v.att > 0.0f) { v.amp += (v.peak - v.amp) / v.att; v.att -= 1.0f; } else v.amp = hold + (v.amp - hold) * settle;
        if (v.hz <= 0.0f) v.hz = v.target;
        v.hz += (v.target - v.hz) * v.glide;
        /* two square waves (a saw less the same saw half a turn on: odd harmonics only, as the dark
           wubs Diogo plays have), a few cents apart */
        float sum = 0.0f;
        for (int o = 0; o < 2; o++) {
            float inc = v.hz * (1.0f + (o ? k.detune : -k.detune)) * inv;
            v.ph[o] += inc; if (v.ph[o] >= 1.0f) v.ph[o] -= 1.0f;
            float half = v.ph[o] + 0.5f; if (half >= 1.0f) half -= 1.0f;
            sum += dv_saw_blep(v.ph[o], inc) - dv_saw_blep(half, inc);
        }
        float x = dv_svf2_lp(&v.filter2, dv_svf2_lp(&v.filter, dv_softclip(sum * 0.35f * k.drive)));
        /* the fundamental out, under ~90 Hz, 18 dB an octave: that is the kick's place */
        float lowpart = dv_svf_lp(&v.hp2, x);
        x = x - lowpart - v.hp2.q * v.hp2.band;
        v.hp += 0.012f * (x - v.hp);
        x -= v.hp;
        out[i] = dv_softclip(x * v.amp * wub * k.level * 4.5f);
    }
}

/* the picture: the Reese itself, two waves a hair apart drawn over each other, so their interference
   rolls across the screen as they beat; the wub (RATE, MOVE) swells and squeezes them. Its half-time line
   glows along the bottom as a path of notes, the one playing white, a slide a ramp. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    float t = dv_ui_time(), wub = 0.5f + 0.5f * dv_sin(v.lfo), cy = (float)y + (float)h * 0.38f;
    float amp = 8.0f + wub * 26.0f;
    for (int wv = 0; wv < 2; wv++) {
        float f = wv ? 3.0f : 3.18f, ph = t * (wv ? 0.11f : 0.13f), lx = 0.0f, ly = 0.0f;
        for (int i = 0; i <= 60; i++) {
            float u = (float)i / 60.0f, px = (float)x + u * (float)w;
            float py = cy + amp * dv_sin(u * f + ph) * (0.6f + 0.4f * dv_sin(u * 0.5f));
            if (i) dv_line_glow(fb, lx, ly, px, py, 1.5f, wv ? DV_C_K2 : DV_C_LIME, 0.55f);
            lx = px; ly = py;
        }
    }
    float cell = (float)w / (float)NSTEP, base = (float)(y + h - 8), lx = -1.0f, ly = 0.0f;
    int8_t last = 0;
    for (int i = 0; i < NSTEP; i++) {
        int8_t n = line_note[i];
        if (n != -128) last = n;
        float px = (float)x + ((float)i + 0.5f) * cell, py = base - (float)(last + 6) * 1.6f;
        int now = i == at - 1 || (at == 0 && i == NSTEP - 1);
        if (lx >= 0.0f) dv_line(fb, lx, ly, px, py, 1.2f, n != -128 && line_slide[i] ? DV_C_TEXT : DV_C_DEEP);
        if (n != -128) dv_disc(fb, px, py, now ? 3.0f : 1.8f, now ? DV_C_TEXT : DV_C_LIME);
        if (now) dv_glow(fb, px, py, 10.0f, DV_C_LIME, 0.9f);
        lx = px; ly = py;
    }
}

const dv_machine_t DV_REESE = {
    "REESE", "REESE", 14, NPARAM, 4, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, play,
};
