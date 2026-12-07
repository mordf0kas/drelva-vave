/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Atmos: the dark pad under the breaks. Four detuned saws hold a chord (CHORD) on a minor progression
 * that moves every CHANGE bars; a breath of noise (AIR) rides with it; a low-pass kept low (DARK) swings
 * slowly (MOVE). Long fades in and out (ATTACK, RELEASE): it swells, it never starts with a jump. The
 * keys move the root (E by default, with Reese). SEQ moves to the next chord on the next bar. With EDIT
 * (KEYS) the progression rests: a key held swells the chord on its note, let go it fades (RELEASE). */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { DARK, MOVE, AIR, DETUNE, CHORD, CHANGE, ATTACK, RELEASE, LEVEL, NPARAM };
static const char *const CHORDS[4] = {"MINOR", "MIN 9", "SUS", "FIFTHS"};
static const char *const CHANGES[4] = {"2 BAR", "4 BAR", "8 BAR", "NEVER"};
static const dv_param_t PARAMS[NPARAM] = {
    {"DARK", 0, 100, 35, 0}, {"MOVE", 0, 100, 45, 0}, {"AIR", 0, 100, 30, 0}, {"DETUNE", 0, 100, 40, 0},
    {"CHORD", 0, 3, 1, CHORDS}, {"CHANGE", 0, 3, 1, CHANGES}, {"ATTACK", 0, 100, 60, 0}, {"RELEASE", 0, 100, 60, 0},
    {"LEVEL", 0, 100, 75, 0},
};
static const int8_t LAYOUT[3][4] = {{DARK, MOVE, AIR, DETUNE}, {CHORD, CHANGE, ATTACK, RELEASE}, {LEVEL, -1, -1, -1}};
static const char *const PAGES[3] = {"PAD", "CHORDS", "LEVEL"};
static const int8_t PROGRESSION[4] = {0, -4, -7, -2};          /* i, bVI, iv... down in the dark */
static const int8_t SHAPES[4][4] = {{0, 7, 12, 15}, {0, 7, 14, 15}, {0, 7, 12, 17}, {0, 7, 12, 19}};

static int16_t values[NPARAM];
static volatile uint8_t chord_at, chord_off, next_now;
static volatile int8_t root = 4, last_semis = 4; /* E */
static volatile uint8_t held;                    /* KEYS: a key is down */
static struct { float cutoff, move, air, detune, attack, release, level; } k;
static struct { float ph[4][2], hz[4], env, lfo, lfo_inc; dv_svf2_t f; dv_rng_t noise; } v = {.noise = {0xA7A05u}};

static void voice(int semis)                     /* the chord on semis (E2 for root 4) */
{
    last_semis = (int8_t)semis;
    for (int i = 0; i < 4; i++)
        v.hz[i] = 82.41f * dv_exp2((float)(semis + SHAPES[values[CHORD]][i] - 4) * (1.0f / 12.0f));
}
static void update(void)
{
    k.cutoff = 120.0f * dv_exp2((float)values[DARK] * 0.04f);
    k.move = (float)values[MOVE] * 0.02f;
    k.air = (float)values[AIR] * 0.004f;
    k.detune = (float)values[DETUNE] * 0.0002f;
    k.attack = 1.0f - dv_decay_ms(100.0f + (float)values[ATTACK] * 30.0f);
    k.release = dv_decay_ms(200.0f + (float)values[RELEASE] * 40.0f);
    float l = (float)values[LEVEL] * 0.01f;
    k.level = l * l;
    voice(dv_keys_on(&DV_ATMOS) ? last_semis : root + PROGRESSION[chord_at]);
}
static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    chord_at = 0; chord_off = 0; next_now = 0;
    update();
    voice(root + PROGRESSION[0]);
}
static void reset(void) { chord_at = 0; chord_off = 0; next_now = 0; }
static void action(void) { next_now = 1; }
static void key(int note)
{
    if (note >= 0) {
        root = (int8_t)((note + 5) % 12);
        if (!dv_keys_on(&DV_ATMOS)) voice(root + PROGRESSION[chord_at]);
    }
}
/* KEYS: the chord on the key's note over the root, held while the key is down */
static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) voice(root + semi);
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    static const uint16_t bars[4] = {2, 4, 8, 0};
    v.lfo_inc = 1.0f / (64.0f * step_len);
    uint16_t every = (uint16_t)(bars[values[CHANGE]] * 16u);
    uint32_t song = dv_song_step();                 /* from the song position (dv_song_step), never counted here: always on the bar */
    /* SEQ: the next chord on the next bar (on the bar, like everything else) */
    if (next_now && song % 16u == 0u) { next_now = 0; chord_off = (uint8_t)((chord_off + 1u) & 3u); }
    uint32_t base = every ? (song / every) : 0u;
    chord_at = (uint8_t)((base + chord_off) & 3u);
    if (!dv_keys_on(&DV_ATMOS)) voice(root + PROGRESSION[chord_at]);
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS, playing = (dv_keys_on(&DV_ATMOS) ? held : dv_is_playing()) ? 1.0f : 0.0f;
    v.lfo = dv_song_cycle(64u);                      /* four bars, from the song position */
    dv_svf2_set(&v.f, k.cutoff * dv_exp2(k.move * dv_sin(v.lfo)), 30.0f);
    for (unsigned i = 0; i < n; i++) {
        v.env = playing > 0.0f ? v.env + (0.9f - v.env) * k.attack : v.env * k.release;
        float sum = 0.0f;
        for (int o = 0; o < 4; o++)
            for (int d = 0; d < 2; d++) {
                float inc = v.hz[o] * (1.0f + (d ? k.detune : -k.detune)) * inv;
                v.ph[o][d] += inc; if (v.ph[o][d] >= 1.0f) v.ph[o][d] -= 1.0f;
                sum += dv_saw_blep(v.ph[o][d], inc);
            }
        sum = sum * 0.12f + dv_rng_bipolar(&v.noise) * k.air;
        out[i] = dv_softclip(dv_svf2_lp(&v.f, sum) * v.env * k.level * 1.6f);
    }
}

/* the picture: an aurora. The four notes of the chord are four curtains of light, each at the height of
   its interval, rippling slowly; they brighten as the filter swings open (MOVE) and with the pad's
   level. The chord of the progression playing is marked at the top. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    const uint16_t col[4] = {DV_C_LIME, DV_C_K2, DV_C_K3, DV_C_K2};
    float open = 0.5f + 0.5f * dv_sin(v.lfo), t = dv_ui_time(), e = dv_clampf(v.env, 0.0f, 1.0f);
    for (int i = 0; i < 4; i++) {
        float base = (float)(y + h - 14) - (float)SHAPES[values[CHORD]][i] * (float)(h - 34) / 20.0f, lx = 0.0f, ly = 0.0f;
        for (int k2 = 0; k2 <= 40; k2++) {
            float u = (float)k2 / 40.0f, px = (float)x + u * (float)w;
            float py = base + 6.0f * dv_sin(u * 1.5f + t * (0.05f + 0.01f * (float)i) + (float)i * 0.2f);
            if (k2) {
                dv_line_glow(fb, lx, ly, px, py, 2.0f, col[i], (0.2f + 0.6f * open) * (0.3f + 0.7f * e));
                dv_line_glow(fb, lx, ly - 5.0f, px, py - 5.0f, 4.0f, col[i], (0.05f + 0.12f * open) * (0.3f + 0.7f * e));
            }
            lx = px; ly = py;
        }
    }
    for (int c = 0; c < 4; c++)
        dv_disc(fb, (float)x + (float)w * (0.35f + 0.1f * (float)c), (float)y + 6.0f, c == chord_at ? 3.0f : 1.5f, c == chord_at ? DV_C_TEXT : DV_C_LINE);
}

const dv_machine_t DV_ATMOS = {
    "ATMOS", "ATMOS", 15, NPARAM, 3, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, play,
};
