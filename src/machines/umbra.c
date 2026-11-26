/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Umbra: a dark, slow synth line for hypnotic techno, never a stab (Diogo 2026-11-26: "falta máquina de
 * synths mais a minha onda, dark e não tão stab").
 *
 * The voice: two saws, the second DETUNEd against the first, driven (GRIT) into a 24 dB low-pass (two
 * resonant stages). Nothing starts hard: a new note glides from the last (GLIDE) and the filter blooms
 * open over SWELL, from 15 ms to well over a second, then sinks back; the level only rises over SWELL
 * too, so the line breathes instead of hitting. TAIL is how long it takes to fade when the line rests.
 * The oscillators are never restarted. The low-pass also sweeps slowly over four bars (MOVE) and a
 * resonant band, the SHADOW, wanders between 250 Hz and 1.4 kHz over three bars, a ghost vowel that
 * falls across the bar line so the loop never quite repeats.
 *
 * The line: sixteen slots at RATE (1/16, 1/8 or 1/4: one, two or four bars), made from SEED. The first
 * slot is the root; NOTES more slots start a note, leaving the root for the dark side of G minor (the
 * minor second, the minor third, the fourth, the fifth, the seventh below) and coming back to it; every
 * other slot ties the note on, and a busy line rests once in a while to breathe. SEQ rolls the next seed. Every place
 * comes from the song position (dv_song_step), so it is always on the bar. The keys transpose the line
 * (the G in the middle: as written); in KEYS (EDIT) they play the voice, legato. It follows the swarm's
 * chord like the other voices (dv_chord_shift). Home: G2. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
enum { CUTOFF, RESO, MOVE, SHADOW, DETUNE, GRIT, SWELL, TAIL, SEED, NOTES, RATE, GLIDE, NPARAM };
enum { PAGE_TONE, PAGE_VOICE, PAGE_LINE, NPAGE };
enum { TIE = 0, NEW = 1, REST = 2 };

static const char *const RATES[3] = {"1/16", "1/8", "1/4"};
static const dv_param_t PARAMS[NPARAM] = {
    {"CUTOFF", 0, 100, 38, 0}, {"RESO", 0, 100, 42, 0}, {"MOVE", 0, 100, 45, 0}, {"SHADOW", 0, 100, 40, 0},
    {"DETUNE", 0, 100, 35, 0}, {"GRIT", 0, 100, 30, 0}, {"SWELL", 0, 100, 40, 0}, {"TAIL", 0, 100, 55, 0},
    {"SEED", 0, 127, 5, 0},    {"NOTES", 1, 8, 4, 0},   {"RATE", 0, 2, 1, RATES}, {"GLIDE", 0, 100, 45, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {CUTOFF, RESO, MOVE, SHADOW},
    {DETUNE, GRIT, SWELL, TAIL},
    {SEED, NOTES, RATE, GLIDE},
};
static const char *const PAGES[NPAGE] = {"UMBRA", "VOICE", "LINE"};

static int16_t values[NPARAM];
static volatile int8_t transpose;               /* the keys, outside KEYS: semitones from the middle G */
static volatile uint8_t step_now = 0xFFu, held;
/* the line: what each slot does and its note (semitones over G2); made in the UI context, read in audio */
static volatile uint8_t slot_kind[NSLOT];
static volatile int8_t slot_note[NSLOT];

static struct {
    float cutoff_oct, res, move, shadow, detune, grit, swell, tail, glide;
} k;
static struct {
    float pa, pb, pitch, target, hz, env, fenv, shift;
    uint8_t gate, rising, frise;
    dv_svf2_t lp1, lp2;
    dv_svf_t ghost;
} v;
static volatile float shown_open;               /* the filter as it is, 0..1, for the picture */

/* away from the root, the dark side of G minor: the minor second, the minor third (twice), the fourth,
   the fifth (twice), the seventh below, the fifth below */
static const int8_t AWAY[8] = {1, 3, 3, 5, 7, 7, -2, -5};

static void generate(void)
{
    dv_rng_t rng = {0x2545F491u ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t kind[NSLOT] = {NEW};
    int8_t note[NSLOT] = {0};
    int notes = values[NOTES];
    for (int n = 0, tries = 0; n < notes - 1 && tries < 64; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSLOT - 1u));
        if (at == 8 && notes < 3) continue;            /* a short line leaves the middle tied: long notes */
        if (kind[at] != TIE) continue;
        kind[at] = NEW;
        n++;
    }
    /* the notes in order: the line leaves the root and comes back to it (root, away, root, away...), so
       G is what it circles, whatever the seed; now and then two away in a row, or the octave */
    int away = 0;
    for (int at = 1; at < NSLOT; at++) {
        if (kind[at] != NEW) continue;
        uint32_t r = dv_rng_u32(&rng);
        int leave = !away || (r & 7u) == 0u;
        if (leave) {
            int8_t d = AWAY[(r >> 8) % 8u];
            if (d == 7 && ((r >> 16) & 3u) == 0u) d = 12;
            note[at] = d;
            away = 1;
        } else {
            note[at] = 0;
            away = 0;
        }
    }
    /* a busy line breathes: one rest before a note, held till that note */
    if (notes >= 5 && (dv_rng_u32(&rng) % 3u) != 0u)
        for (int at = NSLOT - 1; at > 2; at--)
            if (kind[at] == NEW && kind[at - 1] == TIE) { kind[at - 1] = REST; break; }
    for (int i = 0; i < NSLOT; i++) { slot_kind[i] = kind[i]; slot_note[i] = note[i]; }
}

static void update(void)
{
    k.cutoff_oct = (float)values[CUTOFF] * 0.055f;                       /* 55 Hz .. 2.5 kHz */
    k.res = (float)values[RESO] * 1.1f;                                   /* the first stage: 0..110 of 127 */
    k.move = (float)values[MOVE] * 0.016f;                                /* up to 1.6 octaves each way */
    k.shadow = (float)values[SHADOW] * 0.01f;
    k.detune = dv_exp2((float)values[DETUNE] * 0.0003f);                 /* up to 36 cents */
    k.grit = (float)values[GRIT] * 0.05f;                                 /* drive 1 .. 6 */
    float swell_ms = 15.0f * dv_exp2((float)values[SWELL] * 0.068f);     /* 15 ms .. 1.6 s */
    k.swell = 1.0f - dv_decay_ms(swell_ms * 0.35f);
    k.tail = dv_settle_ms(120.0f * dv_exp2((float)values[TAIL] * 0.05f)); /* 120 ms .. 3.8 s */
    k.glide = 1.0f - dv_decay_ms(4.0f + (float)values[GLIDE] * (float)values[GLIDE] * 0.035f);   /* 4 .. 354 ms */
    generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    held = 0;
    v.pitch = v.target = 0.0f;
    update();
}

static void reset(void) { step_now = 0xFFu; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); generate(); }
static void key(int note)
{
    if (note >= 0) transpose = (int8_t)dv_clampf((float)(note - 14), -12.0f, 12.0f);
}
static uint32_t leds(void) { return 1u << (14 + transpose); }

static void note_on(float semi)
{
    v.target = semi;
    if (!v.gate) v.pitch = semi;                  /* from silence: no glide up from the last note */
    v.gate = 1;
    v.rising = 1;
    v.frise = 1;
}

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    if (dv_keys_on(&DV_UMBRA)) return;            /* KEYS: the keys play it */
    static const uint8_t div_of[3] = {1, 2, 4};
    uint32_t song = dv_song_step(), div = div_of[values[RATE]];
    if (song % div) return;
    unsigned slot = (song / div) % NSLOT;         /* from the song position: always on the bar */
    step_now = (uint8_t)slot;
    if (slot_kind[slot] == NEW) note_on((float)(slot_note[slot] + transpose));
    else if (slot_kind[slot] == REST) v.gate = 0;
}

/* KEYS: a note from the keys or the lane, legato over the one held */
static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) note_on((float)semi);
    else v.gate = 0;
}

static void render(float *out, unsigned n)
{
    const float inv = 1.0f / (float)DV_FS;
    if (!dv_is_playing() && !held) v.gate = 0;
    v.shift += ((float)dv_chord_shift() - v.shift) * 0.02f;   /* glides to the swarm's chord */
    /* the slow motion, from the song position: the sweep over four bars, the shadow over three */
    float sweep = dv_sin(dv_song_cycle(64u)) * k.move;
    float wander = 0.5f + 0.5f * dv_sin(dv_song_cycle(48u) + 0.25f);
    dv_svf_set(&v.ghost, 250.0f * dv_exp2(wander * 2.5f), 0.12f);
    float open = 0.0f;
    for (unsigned i = 0; i < n; i++) {
        v.pitch += (v.target - v.pitch) * k.glide;
        /* the level: rises over SWELL from wherever it is, holds, fades over TAIL */
        if (v.gate) {
            if (v.rising) { v.env += (1.02f - v.env) * k.swell; if (v.env >= 1.0f) { v.env = 1.0f; v.rising = 0; } }
        } else {
            v.env *= k.tail;
        }
        /* the bloom: opens over SWELL, sinks back slowly */
        if (v.frise) { v.fenv += (1.02f - v.fenv) * k.swell; if (v.fenv >= 1.0f) { v.fenv = 1.0f; v.frise = 0; } }
        else v.fenv *= 0.99996f;
        if ((i & 7u) == 0u) {
            v.hz = 98.0f * dv_exp2((v.pitch + v.shift) * (1.0f / 12.0f));   /* G2 */
            float oct = k.cutoff_oct + sweep + v.fenv * 1.8f + (v.pitch + v.shift) * (0.4f / 12.0f);
            open = dv_clampf(oct * (1.0f / 7.0f), 0.0f, 1.0f);
            float hz = 55.0f * dv_exp2(dv_clampf(oct, 0.0f, 7.5f));
            dv_svf2_set(&v.lp1, hz, k.res);
            dv_svf2_set(&v.lp2, hz * 1.3f, 20.0f);
        }
        float ia = v.hz * inv, ib = ia * k.detune;
        v.pa += ia; if (v.pa >= 1.0f) v.pa -= 1.0f;
        v.pb += ib; if (v.pb >= 1.0f) v.pb -= 1.0f;
        float x = 0.5f * (dv_saw_blep(v.pa, ia) + dv_saw_blep(v.pb, ib));
        x = dv_softclip(x * (1.0f + k.grit));                   /* GRIT */
        float y = dv_svf2_lp(&v.lp2, dv_svf2_lp(&v.lp1, x));
        (void)dv_svf_lp(&v.ghost, x);
        y += v.ghost.band * k.shadow * 0.3f;                    /* the shadow: a resonant band, wandering */
        out[i] = dv_softclip(y * v.env * 0.5f);
    }
    shown_open = open;
}

/* the picture: an eclipse. A dark disc hides a lime corona that flares as the filter opens (rays flicker
   round its rim); the SHADOW is a second dark body crossing it as the band wanders. The line orbits
   outside: sixteen slots on a ring, a note as a point lifted by its pitch, a tied run as an arc, the slot
   playing white. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float open = dv_clampf(shown_open * 1.6f, 0.0f, 1.0f), wander = 0.5f + 0.5f * dv_sin(dv_song_cycle(48u) + 0.25f);
    dv_glow(fb, cx, cy, 44.0f + open * 16.0f, DV_C_LIME, 0.35f + open * 0.8f);
    for (int r = 0; r < 28; r++) {                           /* the corona's rays */
        float a = (float)r / 28.0f + t * 0.003f, len = 6.0f + (8.0f + open * 16.0f) * dv_hash((uint32_t)r, (uint32_t)(t * 8.0f));
        float sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        dv_line_glow(fb, cx + 30.0f * sa, cy - 30.0f * ca, cx + (30.0f + len) * sa, cy - (30.0f + len) * ca, 1.0f, DV_C_LIME, 0.25f + open * 0.4f);
    }
    dv_disc(fb, cx, cy, 30.0f, DV_C_BASE);
    dv_arc(fb, cx, cy, 30.0f, 1.0f, 0.0f, 1.0f, dv_mix565(DV_C_DEEP, DV_C_TEXT, open));
    float sx = cx + (wander - 0.5f) * 44.0f, sy = cy + 10.0f * dv_sin(dv_song_cycle(48u));
    dv_disc(fb, sx, sy, 16.0f + (float)values[SHADOW] * 0.08f, DV_C_BASE);   /* the shadow body */
    dv_arc(fb, sx, sy, 16.0f + (float)values[SHADOW] * 0.08f, 1.0f, 0.0f, 1.0f, DV_C_K3);
    int8_t note = 0;
    int sounding = 0;
    for (int i = 0; i < NSLOT; i++) {
        int kind = slot_kind[i], now = s16 < 16u && i == step_now;
        if (kind == NEW) { note = slot_note[i]; sounding = 1; }
        if (kind == REST) sounding = 0;
        float a0 = (float)i / (float)NSLOT, r = 58.0f + (float)note * 0.8f;
        if (sounding) dv_arc(fb, cx, cy, r, now ? 3.0f : 2.0f, a0, a0 + 1.0f / (float)NSLOT, now ? DV_C_TEXT : DV_C_DEEP);
        else dv_disc(fb, cx + 58.0f * dv_sin(a0), cy - 58.0f * dv_sin(a0 + 0.25f), 0.8f, DV_C_LINE);
        if (kind == NEW) {
            float px = cx + r * dv_sin(a0), py = cy - r * dv_sin(a0 + 0.25f);
            if (now) dv_glow(fb, px, py, 12.0f, DV_C_LIME, 1.0f);
            dv_disc(fb, px, py, now ? 3.5f : 2.5f, now ? DV_C_TEXT : DV_C_LIME);
        }
    }
}

const dv_machine_t DV_UMBRA = {
    "UMBRA", "UMBRA", 19, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
