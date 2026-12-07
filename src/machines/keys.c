/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Keys: a dark electric piano for the downtempo side. Four FM voices (a body, and a tine that rings
 * briefly at a high ratio: TINE) play a minor seventh or ninth chord (CHORD), comping on the off-beats
 * from SEED (HITS in two bars); TREMOLO sways the level. The chord follows a slow minor progression.
 * SEQ rolls new comping; the keys move the root. With EDIT (KEYS) the comping rests and a key plays the chord
 * on its note. Voices rise from where they are: no clicks. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTEP 32
enum { TONE, TINE, DECAY, TREMOLO, CHORD, SEED, HITS, OCTAVE, LEVEL, NPARAM };
static const char *const CHORDS[4] = {"MIN 7", "MIN 9", "MIN 11", "SUS 4"};
static const dv_param_t PARAMS[NPARAM] = {
    {"TONE", 0, 100, 40, 0},   {"TINE", 0, 100, 45, 0},  {"DECAY", 0, 100, 60, 0}, {"TREMOLO", 0, 100, 30, 0},
    {"CHORD", 0, 3, 1, CHORDS}, {"SEED", 0, 127, 2, 0},  {"HITS", 1, 8, 5, 0},     {"OCTAVE", -1, 1, 0, 0},
    {"LEVEL", 0, 100, 65, 0},
};
static const int8_t LAYOUT[3][4] = {{TONE, TINE, DECAY, TREMOLO}, {CHORD, SEED, HITS, OCTAVE}, {LEVEL, -1, -1, -1}};
static const char *const PAGES[3] = {"PIANO", "COMP", "LEVEL"};
static const int8_t SHAPES[4][4] = {{0, 3, 7, 10}, {3, 7, 10, 14}, {3, 7, 10, 17}, {0, 5, 7, 10}};
static const int8_t PROGRESSION[4] = {0, -4, -2, -7};

static int16_t values[NPARAM];
static uint8_t comp[NSTEP];
static volatile uint8_t at, regen = 1, chord_at, lit;
static int16_t seen_seed = -1, seen_hits = -1;
static volatile int8_t root = 4;
static uint16_t steps;
static struct { float index, tine, decay, trem, level; } k;
static struct { float car[4], mod[4], tine_ph[4], hz[4], env, peak, att, tine_env, trem; } v;

static void generate(void)
{
    dv_rng_t r = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    for (int i = 0; i < NSTEP; i++) comp[i] = 0;
    for (int i = 0; i < values[HITS]; i++) {
        uint32_t x = dv_rng_u32(&r);
        comp[(x % (NSTEP / 2u)) * 2u + ((x >> 8) & 1u)] = 1;      /* often off the beat */
    }
}
static void update(void)
{
    k.index = 0.1f + (float)values[TONE] * 0.012f;
    k.tine = (float)values[TINE] * 0.008f;
    k.decay = dv_decay_ms(300.0f * dv_exp2((float)values[DECAY] * 0.04f));
    k.trem = (float)values[TREMOLO] * 0.004f;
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
static void reset(void) { at = 0; steps = 0; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); regen = 1; }
static void key(int note) { if (note >= 0) root = (int8_t)((note + 5) % 12); }
static void strike(int semis)                    /* the chord on semis over A (root 0 = A, as the comping) */
{
    for (int i = 0; i < 4; i++)
        v.hz[i] = 220.0f * dv_exp2((float)(semis - 9 + SHAPES[values[CHORD]][i] + 12 * values[OCTAVE]) * (1.0f / 12.0f));
    v.peak = 0.6f; v.att = 88.0f; v.tine_env = 1.0f; lit = 3;
}
/* KEYS: the chord on the key's note, over the root (the middle G plays the root's chord); a piano: it rings on */
static void play(int semi, int on) { if (on) strike(root + semi); }

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    if (regen) { regen = 0; generate(); }
    if (lit) lit--;
    steps = dv_song_step();                         /* from the song position (dv_song_step), never counted here: always on the bar */
    chord_at = (uint8_t)((steps / 64u) & 3u);
    at = (uint8_t)(steps % NSTEP);
    if (comp[at] && !dv_keys_on(&DV_KEYS)) strike(root + PROGRESSION[chord_at]);
    at = (uint8_t)((at + 1u) % NSTEP);
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    v.trem += 5.0f * (float)n * inv; if (v.trem >= 1.0f) v.trem -= 1.0f;
    float trem = 1.0f - k.trem * (0.5f + 0.5f * dv_sin(v.trem));
    for (unsigned i = 0; i < n; i++) {
        if (v.att > 0.0f) { v.env += (v.peak - v.env) / v.att; v.att -= 1.0f; } else v.env *= k.decay;
        v.tine_env *= 0.9992f;
        float sum = 0.0f;
        for (int o = 0; o < 4; o++) {
            float inc = v.hz[o] * inv;
            float tine_inc = inc * 14.0f;
            if (tine_inc > 0.42f) tine_inc = 0.42f;
            v.mod[o] += inc; if (v.mod[o] >= 1.0f) v.mod[o] -= 1.0f;
            v.car[o] += inc; if (v.car[o] >= 1.0f) v.car[o] -= 1.0f;
            v.tine_ph[o] += tine_inc; if (v.tine_ph[o] >= 1.0f) v.tine_ph[o] -= 1.0f;
            sum += dv_sin(v.car[o] + dv_sin(v.mod[o]) * k.index * v.env)
                 + dv_sin(v.tine_ph[o]) * k.tine * v.tine_env * 0.3f;
        }
        out[i] = dv_softclip(sum * 0.25f * v.env * trem * k.level * 4.5f);
    }
}

/* the picture: four tines, one per note of the chord, ringing: each sways as it sounds and settles as it
   dies; the comping pattern runs along the bottom, the chord of the progression at the top */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    float t = dv_ui_time(), ring = dv_clampf(v.tine_env * 1.5f, 0.0f, 1.0f), e = dv_clampf(v.env, 0.0f, 1.0f);
    for (int i = 0; i < 4; i++) {
        float bx = (float)x + (float)w * (0.2f + 0.2f * (float)i), top = (float)y + 16.0f + (float)i * 6.0f, bot = (float)(y + h - 22);
        float sway = ring * 10.0f * dv_sin(t * (1.7f + 0.3f * (float)i)), lx = bx, ly = top;
        for (int k2 = 1; k2 <= 12; k2++) {
            float u = (float)k2 / 12.0f, px = bx + sway * u * u, py = top + u * (bot - top);
            dv_line_glow(fb, lx, ly, px, py, 2.0f, i ? DV_C_K2 : DV_C_LIME, 0.3f + 0.6f * e);
            lx = px; ly = py;
        }
        dv_glow(fb, lx, ly, 8.0f + ring * 8.0f, DV_C_TEXT, 0.2f + ring * 0.8f);
    }
    float cell = (float)w / (float)NSTEP;
    for (int i = 0; i < NSTEP; i++) {
        float px = (float)x + ((float)i + 0.5f) * cell;
        int now = comp[i] && lit && (i + 1) % NSTEP == at;
        dv_disc(fb, px, (float)(y + h - 8), comp[i] ? 2.2f : 0.8f, now ? DV_C_TEXT : comp[i] ? DV_C_LIME : DV_C_LINE);
    }
    for (int c = 0; c < 4; c++)
        dv_disc(fb, (float)x + (float)w * (0.35f + 0.1f * (float)c), (float)y + 6.0f, c == chord_at ? 3.0f : 1.5f, c == chord_at ? DV_C_TEXT : DV_C_LINE);
}

const dv_machine_t DV_KEYS = {
    "KEYS", "KEYS", 17, NPARAM, 3, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, play,
};
