/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Umbra: a dark rolling synth in the style of Diogo's own STNDRD tracks (rebuilt 2026-11-26; the first
 * Umbra, legato blooms, was "uma merda"). Measured on his masters (AM02, AM05, AM17): sixteenths at a
 * half gate, one note droning with its neighbours a semitone or a tone away (G-G#-A, F#-G), the energy
 * at 150-250 Hz with a bright edge, nearly mono, uneven accents and a filter that cycles once a bar.
 *
 * The voice: a saw and a square a few cents apart, driven (DRIVE) into a 24 dB low-pass (two resonant
 * stages). Each note opens the filter by ENV and lets it fall over DECAY; accented notes open further and
 * play louder (ACCENT). GATE is how much of the sixteenth a note holds. Notes start over 2 ms and the
 * oscillators are never restarted, so nothing clicks; a note can slide from the last one (GLIDE). MOVE
 * sweeps the cutoff once a bar.
 *
 * The line: sixteen sixteenths made from SEED. DENSITY of them play; SPREAD is how often a note leaves
 * the root for a neighbour (the minor second, the tone, the semitone and the tone below, now and then the
 * octave), always coming back to it. SEQ rolls the next seed. Every place comes from the song position
 * (dv_song_step), so it is always on the bar. The keys transpose the line (the G in the middle: as
 * written); in KEYS (EDIT) they play the voice. It follows the swarm's chord (dv_chord_shift). Home: G2. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
enum { CUTOFF, RESO, ENV, DECAY, GATE, ACCENT, DRIVE, MOVE, SEED, SPREAD, DENSITY, GLIDE, NPARAM };
enum { PAGE_TONE, PAGE_VOICE, PAGE_LINE, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"CUTOFF", 0, 100, 46, 0}, {"RESO", 0, 100, 48, 0}, {"ENV", 0, 100, 60, 0},     {"DECAY", 0, 100, 45, 0},
    {"GATE", 0, 100, 45, 0},   {"ACCENT", 0, 100, 60, 0}, {"DRIVE", 0, 100, 40, 0}, {"MOVE", 0, 100, 35, 0},
    {"SEED", 0, 127, 5, 0},    {"SPREAD", 0, 100, 35, 0}, {"DENSITY", 4, 16, 14, 0}, {"GLIDE", 0, 100, 10, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {CUTOFF, RESO, ENV, DECAY},
    {GATE, ACCENT, DRIVE, MOVE},
    {SEED, SPREAD, DENSITY, GLIDE},
};
static const char *const PAGES[NPAGE] = {"UMBRA", "VOICE", "LINE"};

static int16_t values[NPARAM];
static volatile int8_t transpose;               /* the keys, outside KEYS: semitones from the middle G */
static volatile uint8_t step_now = 0xFFu, held;
/* the line, made in the UI context, read in audio: on/off, note (semitones over G2), accent 0..255 */
static volatile uint8_t slot_on[NSLOT], slot_acc[NSLOT];
static volatile int8_t slot_note[NSLOT];

static struct {
    float cutoff_oct, res, env, decay, gate, accent, drive, move, glide;
} k;
static struct {
    float pa, pb, pitch, target, hz, amp, level, fenv, peak, shift;
    uint32_t left;                                /* samples the gate still holds */
    dv_svf2_t lp1, lp2;
} v;
static volatile float shown_open;               /* the filter as it is, 0..1, for the picture */

/* away from the root: the neighbours his lines use, the octave rarely */
static const int8_t AWAY[8] = {1, 1, 2, -1, -1, -2, 2, 12};

static void generate(void)
{
    dv_rng_t rng = {0x2545F491u ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t on[NSLOT], acc[NSLOT];
    int8_t note[NSLOT];
    for (int i = 0; i < NSLOT; i++) { on[i] = 1; note[i] = 0; acc[i] = (uint8_t)(dv_rng_u32(&rng) % 140u); }
    /* the rests: never the downbeat */
    for (int n = NSLOT - values[DENSITY], tries = 0; n > 0 && tries < 64; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSLOT - 1u));
        if (on[at]) { on[at] = 0; n--; }
    }
    /* the notes: the root, leaving it for a neighbour and coming straight back */
    uint32_t spread = (uint32_t)values[SPREAD] * 655u;     /* of 65536 */
    for (int at = 1; at < NSLOT; at++) {
        if (!on[at]) continue;
        uint32_t r = dv_rng_u32(&rng);
        if (note[at - 1] == 0 && (r & 0xFFFFu) < spread) note[at] = AWAY[(r >> 16) % 8u];
    }
    /* the accents: the downbeat and two or three others, the rest uneven but lower */
    acc[0] = 255;
    for (int n = 0; n < 3; n++) acc[1 + dv_rng_u32(&rng) % (NSLOT - 1u)] = (uint8_t)(200u + dv_rng_u32(&rng) % 56u);
    for (int i = 0; i < NSLOT; i++) { slot_on[i] = on[i]; slot_note[i] = note[i]; slot_acc[i] = acc[i]; }
}

static void update(void)
{
    k.cutoff_oct = (float)values[CUTOFF] * 0.05f;                         /* 55 Hz .. 1.75 kHz at rest */
    k.res = (float)values[RESO] * 1.15f;
    k.env = (float)values[ENV] * 0.045f;                                  /* up to 4.5 octaves */
    k.decay = dv_decay_ms(20.0f * dv_exp2((float)values[DECAY] * 0.045f)); /* 20 ms .. 450 ms */
    k.gate = 0.15f + (float)values[GATE] * 0.008f;                        /* 15 .. 95 % of the step */
    k.accent = (float)values[ACCENT] * 0.01f;
    k.drive = (float)values[DRIVE] * 0.06f;                               /* drive 1 .. 7 */
    k.move = (float)values[MOVE] * 0.02f;                                 /* up to 2 octaves each way */
    k.glide = values[GLIDE] ? 1.0f - dv_decay_ms((float)values[GLIDE] * 0.6f) : 1.0f;   /* 0 .. 60 ms */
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

static void note_on(float semi, float acc, uint32_t len)
{
    v.target = semi;
    if (v.amp < 0.01f || k.glide >= 1.0f) v.pitch = semi;
    float a = 1.0f - k.accent + k.accent * acc;   /* 0..1 */
    v.level = 0.55f + 0.45f * a;
    v.peak = k.env * (0.45f + 0.75f * a);
    v.fenv = 1.0f;
    v.left = len;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    if (dv_keys_on(&DV_UMBRA)) return;            /* KEYS: the keys play it */
    if (step_len <= 0.0f) step_len = (float)DV_FS * 60.0f / (136.0f * 4.0f);
    unsigned slot = dv_song_step() % NSLOT;       /* from the song position: always on the bar */
    step_now = (uint8_t)slot;
    if (slot_on[slot])
        note_on((float)(slot_note[slot] + transpose), (float)slot_acc[slot] * (1.0f / 255.0f), (uint32_t)(step_len * k.gate));
}

/* KEYS: a note from the keys or the lane, held while the key is */
static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) note_on((float)semi, 1.0f, 0xFFFFFFFFu);
    else v.left = 0;
}

static void render(float *out, unsigned n)
{
    const float inv = 1.0f / (float)DV_FS;
    const float att = 1.0f - dv_decay_ms(0.7f), rel = dv_decay_ms(12.0f);
    if (!dv_is_playing() && !held) v.left = 0;
    v.shift += ((float)dv_chord_shift() - v.shift) * 0.02f;   /* glides to the swarm's chord */
    float sweep = dv_sin(dv_song_cycle(16u)) * k.move;        /* once a bar */
    float open = 0.0f;
    for (unsigned i = 0; i < n; i++) {
        v.pitch += (v.target - v.pitch) * k.glide;
        if (v.left) { v.left--; v.amp += (v.level - v.amp) * att; }   /* 2 ms in */
        else v.amp *= rel;
        v.fenv *= k.decay;
        if ((i & 7u) == 0u) {
            v.hz = 98.0f * dv_exp2((v.pitch + v.shift) * (1.0f / 12.0f));   /* G2 */
            float oct = k.cutoff_oct + sweep + v.fenv * v.peak + (v.pitch + v.shift) * (0.5f / 12.0f);
            open = dv_clampf(oct * (1.0f / 7.0f), 0.0f, 1.0f);
            float hz = 55.0f * dv_exp2(dv_clampf(oct, 0.0f, 7.8f));
            dv_svf2_set(&v.lp1, hz, k.res);
            dv_svf2_set(&v.lp2, hz * 1.4f, 15.0f);
        }
        float ia = v.hz * inv, ib = ia * 1.0035f;
        v.pa += ia; if (v.pa >= 1.0f) v.pa -= 1.0f;
        v.pb += ib; if (v.pb >= 1.0f) v.pb -= 1.0f;
        float ph = v.pb + 0.5f; if (ph >= 1.0f) ph -= 1.0f;
        float sq = dv_saw_blep(v.pb, ib) - dv_saw_blep(ph, ib);
        float x = 0.55f * dv_saw_blep(v.pa, ia) + 0.35f * sq;
        x = dv_softclip(x * (1.0f + k.drive));                   /* DRIVE */
        float y = dv_svf2_lp(&v.lp2, dv_svf2_lp(&v.lp1, x));
        out[i] = dv_softclip(y * v.amp * 1.0f);
    }
    shown_open = open;
}

/* the picture: an eclipse. A dark disc hides a lime corona that flares as the filter opens (rays flicker
   round its rim). The line orbits outside: sixteen slots on a ring, a note as a point lifted by its pitch
   and sized by its accent, a rest as a dot, the slot playing white. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float open = dv_clampf(shown_open * 1.6f, 0.0f, 1.0f);
    dv_glow(fb, cx, cy, 44.0f + open * 16.0f, DV_C_LIME, 0.35f + open * 0.8f);
    for (int r = 0; r < 28; r++) {                           /* the corona's rays */
        float a = (float)r / 28.0f + t * 0.003f, len = 6.0f + (8.0f + open * 16.0f) * dv_hash((uint32_t)r, (uint32_t)(t * 8.0f));
        float sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        dv_line_glow(fb, cx + 30.0f * sa, cy - 30.0f * ca, cx + (30.0f + len) * sa, cy - (30.0f + len) * ca, 1.0f, DV_C_LIME, 0.25f + open * 0.4f);
    }
    dv_disc(fb, cx, cy, 30.0f, DV_C_BASE);
    dv_arc(fb, cx, cy, 30.0f, 1.0f, 0.0f, 1.0f, dv_mix565(DV_C_DEEP, DV_C_TEXT, open));
    dv_arc(fb, cx, cy, 58.0f, 1.0f, 0.0f, 1.0f, DV_C_DEEP);
    for (int i = 0; i < NSLOT; i++) {
        int now = s16 < 16u && i == step_now;
        float a0 = (float)i / (float)NSLOT, note = (float)slot_note[i];
        if (note > 6.0f) note = 6.0f;
        float r = 58.0f + note * 3.0f, px = cx + r * dv_sin(a0), py = cy - r * dv_sin(a0 + 0.25f);
        if (!slot_on[i]) { dv_disc(fb, px, py, 0.8f, DV_C_LINE); continue; }
        float size = 1.5f + (float)slot_acc[i] * (2.0f / 255.0f);
        if (now) dv_glow(fb, px, py, 12.0f, DV_C_LIME, 1.0f);
        dv_disc(fb, px, py, now ? size + 1.0f : size, now ? DV_C_TEXT : (slot_note[i] ? DV_C_K3 : DV_C_LIME));
    }
}

const dv_machine_t DV_UMBRA = {
    "UMBRA", "UMBRA", 19, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
