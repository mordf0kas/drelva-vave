/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Textura: the haze around the groove, in key. Noise is played through four resonators tuned to a
 * chord (CHORD) on the root (the keys move it; G by default), so the air itself sings the harmony,
 * as in dub techno: TONE goes from a breath of coloured noise to singing, almost pure tones; OCTAVE
 * sets the register. Each of the four voices swells and fades on its own, slowly (DRIFT: how far,
 * changing every bar or so), so the chord keeps turning without a note ever starting. The whole
 * haze follows Swarm Engine's chord when one is on a track, gliding to it. The whole
 * haze breathes with the kick: PUMP pushes it down on every beat and RELEASE lets it rise back. AIR
 * adds hiss above it and CRACKLE dust. SEQ rolls a new drift. It sounds while the transport runs,
 * fading in and out: nothing starts with a jump. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NVOICE 4
enum { CHORD, TONE, OCTAVE, DRIFT, PUMP, RELEASE, AIR, CRACKLE, NPARAM };
static const char *const CHORDS[5] = {"MINOR", "MIN 7", "MIN 9", "SUS", "FIFTHS"};
static const dv_param_t PARAMS[NPARAM] = {
    {"CHORD", 0, 4, 1, CHORDS}, {"TONE", 0, 100, 60, 0}, {"OCTAVE", 0, 3, 2, 0},      {"DRIFT", 0, 100, 55, 0},
    {"PUMP", 0, 100, 70, 0},    {"RELEASE", 0, 100, 45, 0}, {"AIR", 0, 100, 20, 0}, {"CRACKLE", 0, 100, 15, 0},
};
static const int8_t LAYOUT[2][4] = {{CHORD, TONE, OCTAVE, DRIFT}, {PUMP, RELEASE, AIR, CRACKLE}};
static const char *const PAGES[2] = {"TEXTURE", "MOTION"};
/* the chord's four voices, in semitones over the root */
static const int8_t SHAPES[5][NVOICE] = {{0, 7, 12, 15}, {0, 7, 10, 15}, {0, 7, 14, 15}, {0, 7, 12, 17}, {0, 7, 12, 19}};

static int16_t values[NPARAM];
static volatile int8_t root = 7;                 /* G: in key with the kick and the swarm */
static volatile uint8_t reroll;
static struct { float damping, gain, register_hz, drift, pump, release, air, crackle; } k;
static struct {
    dv_svf2_t res[NVOICE];
    dv_svf_t ring, hiss;
    float amp[NVOICE], from[NVOICE], to[NVOICE], phase, start, phase_inc, gain, duck, duck_target, pink, shift;
    dv_rng_t noise;
} v;
static volatile float shown_amp[NVOICE], shown_duck;

static void update(void)
{
    float t = (float)values[TONE] * 0.01f;
    k.damping = 127.0f * (0.68f + 0.31f * t);                         /* 2x SVF resonance: 86 .. 126 */
    k.gain = 2.6f * dv_exp2(-1.4f * t);                               /* even out resonant Q gain */
    k.register_hz = 110.0f * (float)(1 << values[OCTAVE]);            /* A2 .. A5, always in key */
    k.drift = (float)values[DRIFT] * 0.01f;
    k.pump = (float)values[PUMP] * 0.01f;
    k.release = dv_settle_ms(80.0f + (float)values[RELEASE] * 5.0f);
    k.air = (float)values[AIR] * 0.004f;
    k.crackle = (float)values[CRACKLE] * (float)values[CRACKLE] * 0.004f / (float)DV_FS;   /* up to 40 per second */
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    v.noise.s = 0x3C6EF372u;
    for (int i = 0; i < NVOICE; i++) v.amp[i] = v.from[i] = v.to[i] = 0.7f;
    dv_svf_set(&v.hiss, 6000.0f, 0.7f);
    dv_svf_set(&v.ring, 3200.0f, 0.12f);
    update();
}

static void action(void) { reroll = 1; }
static void key(int note) { if (note >= 0) root = (int8_t)((note + 5) % 12); }

static void step(unsigned s16, float step_len)
{
    if ((s16 & 3u) == 0u) v.duck_target = 1.0f;   /* every beat pushes the haze down smoothly */
    v.phase_inc = 1.0f / (24.0f * step_len);      /* a new drift every bar and a half */
}

static void render(float *out, unsigned n)
{
    float target = dv_is_playing() ? 1.0f : 0.0f;
    /* each voice eases from where it is to a new level, all at once, every bar and a half */
    /* the cycle from the song position (never off the bar); SEQ starts a new drift from here to the
       end of this cycle */
    float now = dv_song_cycle(24u);
    if (now < v.phase || reroll) {
        v.start = reroll ? now : 0.0f;
        reroll = 0;
        for (int i = 0; i < NVOICE; i++) {
            v.from[i] = v.amp[i];
            float r = 0.5f + 0.5f * dv_rng_bipolar(&v.noise);
            v.to[i] = 1.0f - k.drift * r;                     /* DRIFT 0: all steady */
        }
    }
    v.phase = now;
    float e = v.start < 0.999f ? dv_clampf((now - v.start) / (1.0f - v.start), 0.0f, 1.0f) : 1.0f;
    float ease = e * e * (3.0f - 2.0f * e);
    float sh_c = 1.0f - dv_exp2((float)n * (-0.0014f));
    v.shift += ((float)dv_chord_shift() - v.shift) * sh_c;     /* glides to the swarm's chord, about 1 s */
    for (int i = 0; i < NVOICE; i++) {
        v.amp[i] = v.from[i] + (v.to[i] - v.from[i]) * ease;
        float hz = k.register_hz * dv_exp2(((float)(root - 9 + SHAPES[values[CHORD]][i]) + v.shift) * (1.0f / 12.0f));
        if (hz > 10000.0f) hz = 10000.0f;
        dv_svf2_set(&v.res[i], hz, k.damping);
        shown_amp[i] = v.amp[i];
    }
    for (unsigned i = 0; i < n; i++) {
        float white = dv_rng_bipolar(&v.noise);
        v.pink = dv_ftz(v.pink + (white - v.pink) * 0.25f);      /* a softer noise into the resonators */
        float haze = 0.0f;
        for (int o = 0; o < NVOICE; o++) {
            float bp = dv_svf2_bp(&v.res[o], v.pink);
            haze += bp * v.amp[o];
        }
        haze *= k.gain;
        float lowpart = dv_svf_lp(&v.hiss, white);
        float hiss = (white - lowpart - v.hiss.q * v.hiss.band) * k.air;
        float impulse = 0.0f;
        if ((float)(dv_rng_u32(&v.noise) >> 8) * (1.0f / 16777216.0f) < k.crackle) impulse = dv_rng_bipolar(&v.noise) * 2.0f;
        dv_svf_lp(&v.ring, impulse);
        v.duck += (v.duck_target - v.duck) * 0.015f;
        v.duck_target = dv_ftz(v.duck_target * k.release);
        v.gain = dv_ftz(v.gain + (target - v.gain) * 0.0002f);    /* fades in and out over about 120 ms */
        out[i] = dv_softclip((haze * (1.0f - v.duck * k.pump) + hiss + v.ring.band * 0.5f) * v.gain * 0.6f);   /* headroom: it used to sit in its clip (Diogo: drones too distorted) */
    }
    v.duck = dv_ftz(v.duck);
    shown_duck = v.duck * k.pump;
}

/* the picture: the haze as four clouds of light drifting slowly on their own paths, each as large and
   bright as its voice is loud (the root lime, the others cyan, violet, white), all pushed down and dimmed
   on each beat; dust glints over it with CRACKLE */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    const uint16_t col[NVOICE] = {DV_C_LIME, DV_C_K2, DV_C_K3, DV_C_TEXT};
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float duck = s16 < 16u ? dv_clampf(shown_duck, 0.0f, 1.0f) : 0.0f;
    for (int i = 0; i < NVOICE; i++) {
        float a = dv_clampf(shown_amp[i], 0.0f, 1.2f);
        float px = cx + (float)w * 0.32f * dv_sin(t * (0.021f + 0.007f * (float)i) + (float)i * 0.31f);
        float py = cy + (float)h * 0.22f * dv_sin(t * (0.017f + 0.005f * (float)i) + (float)i * 0.17f + 0.25f) + duck * 12.0f;
        dv_glow(fb, px, py, 24.0f + a * 30.0f, col[i], (0.15f + a * 0.45f) * (1.0f - duck * 0.5f));
        dv_disc(fb, px, py, 1.5f + a * 2.0f, col[i]);
    }
    int dust = 6 + values[CRACKLE] / 3;
    for (int d = 0; d < dust; d++) {                       /* glints: each lives a moment, then moves */
        uint32_t epoch = (uint32_t)(t * 3.0f + dv_hash((uint32_t)d, 7u) * 3.0f);
        float px = (float)x + dv_hash((uint32_t)d, epoch) * (float)w, py = (float)y + dv_hash((uint32_t)d + 99u, epoch) * (float)h;
        float life = t * 3.0f + dv_hash((uint32_t)d, 7u) * 3.0f - (float)epoch;
        dv_glow(fb, px, py, 3.0f, DV_C_TEXT, (1.0f - life) * 0.7f);
    }
}

const dv_machine_t DV_TEXTURA = {
    "TEXTURA", "TEXTUR", 7, NPARAM, 2, PARAMS, PAGES, LAYOUT, values, init, update, 0, step, render, action, key, visual, 0, 0,
};
