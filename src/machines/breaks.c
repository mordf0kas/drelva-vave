/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Breaks: a synthesized breakbeat, chopped. The kit (kick, snare, ghost snare, closed and open hat,
 * ride) is drawn live, no samples; a two-bar pattern of 32 slices comes from STYLE and SEED (BREAK, a
 * syncopated funk break; 2-STEP, drum and bass; JUNGLE, busier with rolls; HALF, half-time with the
 * snare on 3). Each slice that comes round may be swapped for another slice of the pattern (CHOP), may
 * stutter into two or three hits (STUTTER), and the last bar of every four chops more (FILL): the
 * break is cut up and re-sequenced as it plays, the way jungle and drum and bass edit theirs.
 * SPEED x2 plays the slices twice as fast: a drum and bass break over a half-time 86 BPM.
 * The keyboard is the step editor, on every page, no menu: the sixteen white keys (F3 .. G5) are the
 * sixteen steps of a bar and switch the chosen drum there; the black keys choose: the first seven the
 * drum (KICK, SNARE, GHOST, HAT, OPEN, RIDE, ACCENT for the loud steps), the next two BAR 1 or 2, then
 * CLEAR (the drum off in the bar) and COPY (the bar onto the other one). The keys light the steps the
 * drum is on, the step playing blinks through, and the chosen drum and bar are lit. INST and BAR are
 * also on the EDIT page. The steps are parameters, so presets keep them; SEQ rolls a new pattern (from
 * STYLE and SEED) over them; TUNE retunes the kit. Every hit rises over a fraction of a millisecond. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLICE 32
enum { STYLE, SEED, SPEED, SWING, CHOP, STUTTER, FILL, HUMAN, L_KICK, L_SNARE, L_HATS, L_RIDE,
       TUNE, DECAY, CRUNCH, BRIGHT, INST, EBAR, S_STEP, NPARAM = S_STEP + NSLICE };
enum { PAGE_EDIT = 4 };
enum { KICK = 1, SNARE = 2, GHOST = 4, HAT = 8, OPEN = 16, RIDE = 32, ACCENT = 64 };
static const char *const INSTS[7] = {"KICK", "SNARE", "GHOST", "HAT", "OPEN", "RIDE", "ACCENT"};
static const char *const BARS[2] = {"1", "2"};
static const char *const STYLES[4] = {"BREAK", "2-STEP", "JUNGLE", "HALF"};
static const char *const SPEEDS[2] = {"X1", "X2"};
static const dv_param_t PARAMS[NPARAM] = {
    {"STYLE", 0, 3, 1, STYLES}, {"SEED", 0, 127, 5, 0}, {"SPEED", 0, 1, 1, SPEEDS}, {"SWING", 0, 100, 20, 0},
    {"CHOP", 0, 100, 25, 0},    {"STUTTER", 0, 100, 15, 0}, {"FILL", 0, 100, 50, 0}, {"HUMAN", 0, 100, 30, 0},
    {"KICK", 0, 100, 75, 0},    {"SNARE", 0, 100, 80, 0}, {"HATS", 0, 100, 50, 0},  {"RIDE", 0, 100, 20, 0},
    {"TUNE", -12, 12, 0, 0},    {"DECAY", 0, 100, 55, 0}, {"CRUNCH", 0, 100, 40, 0}, {"BRIGHT", 0, 100, 60, 0},
    {"INST", 0, 6, 0, INSTS},   {"BAR", 0, 1, 0, BARS},
#define S8 {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}, {"STEP", 0, 127, 0, 0}
    S8, S8, S8, S8,
#undef S8
};
static const int8_t LAYOUT[5][4] = {{STYLE, SEED, SPEED, SWING}, {CHOP, STUTTER, FILL, HUMAN},
                                    {L_KICK, L_SNARE, L_HATS, L_RIDE}, {TUNE, DECAY, CRUNCH, BRIGHT},
                                    {INST, EBAR, -1, -1}};
static const char *const PAGES[5] = {"GROOVE", "CHOP", "KIT", "TONE", "EDIT"};

static int16_t values[NPARAM];
#define PAT(i) ((uint8_t)values[S_STEP + (i)])            /* drum bits, ACCENT for a loud one */
static volatile uint8_t playing_slice, played_from, chopped, regen;
static int16_t seen_style = -1, seen_seed = -1;
static uint32_t seen_pat_hash;
static uint8_t slice_at, bar;
static dv_rng_t rng = {0xB4EA45u};
static struct { float tune, decay, crunch, bright, level[4], swing, k_decay, s_decay, r_decay; } k;
static struct {
    float pending, ratchet_left, ratchet_every, slice_len;   /* samples to the second slice / next ratchet */
    uint8_t pending_slice, ratchets, ratchet_mask;
    float k_env, k_att, k_phase, k_pitch;
    float s_env, s_att, s_phase, h_env, h_att, h_decay, r_env, r_att, r_phase, r_mod;
    float vel_k, vel_s, vel_h, vel_r, crush_hold, crush_n;
    dv_svf_t s_band;
    dv_svf2_t h_high;
} v;

static uint32_t pat_hash(void)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < NSLICE; i++) h = (h ^ (uint8_t)values[S_STEP + i]) * 16777619u;
    return h;
}

/* a two-bar pattern from STYLE and SEED: a fixed skeleton per style, with ghosts, hats and the odd
   extra kick drawn from the seed */
static void generate(void)
{
    static const uint32_t KICKS[4] = {0x00410041u ^ 0x00000400u, 0x04010401u ^ 0x00000000u, 0x24010421u, 0x00010001u};
    static const uint32_t SNARES[4] = {0x10101010u, 0x10101010u, 0x10109010u, 0x01000100u};
    dv_rng_t r = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    int style = values[STYLE];
    for (int i = 0; i < NSLICE; i++) {
        uint8_t s = 0;
        if (KICKS[style] >> i & 1u) s |= KICK;
        if (SNARES[style] >> i & 1u) s |= SNARE;
        uint32_t x = dv_rng_u32(&r);
        if (!(s & SNARE) && (x & 0xFFu) < (style == 2 ? 90u : 55u)) s |= GHOST;
        if (!(s & KICK) && ((x >> 8) & 0xFFu) < (style == 3 ? 20u : 38u) && (i & 1)) s |= KICK;
        if (style != 3 || (i & 1) == 0) s |= ((x >> 16) & 7u) == 0u ? OPEN : HAT;
        if (((x >> 20) & 0xFFu) < 40u && (i & 3) == 2) s |= RIDE;
        if (((x >> 28) & 3u) == 0u || (s & (KICK | SNARE))) s |= ACCENT;
        values[S_STEP + i] = s;
    }
}

static void update(void)
{
    k.tune = dv_exp2((float)values[TUNE] * (1.0f / 12.0f));
    k.decay = 0.5f + (float)values[DECAY] * 0.015f;
    k.crunch = (float)values[CRUNCH] * 0.01f;
    k.bright = (float)values[BRIGHT] * 0.01f;
    for (int i = 0; i < 4; i++) { float l = (float)values[L_KICK + i] * 0.01f; k.level[i] = l * l; }
    k.swing = (float)values[SWING] * 0.003f;          /* up to 30 % of a slice, on the off ones */
    k.k_decay = dv_decay_ms(100.0f * k.decay);
    k.s_decay = dv_decay_ms(150.0f * k.decay);
    k.r_decay = dv_decay_ms(400.0f * k.decay);
    dv_svf_set(&v.s_band, 1100.0f + 1500.0f * k.bright, 1.3f);         /* a wide band, 1-6 kHz */
    dv_svf2_set(&v.h_high, 3800.0f + 4500.0f * k.bright, 50.0f);
    uint32_t h = pat_hash();
    if (h != seen_pat_hash) {
        /* a preset load replaced S_STEP[] alongside STYLE/SEED: keep the loaded steps */
        seen_pat_hash = h;
        seen_style = values[STYLE];
        seen_seed = values[SEED];
    } else if (seen_style >= 0 && (values[STYLE] != seen_style || values[SEED] != seen_seed)) {
        seen_style = values[STYLE];
        seen_seed = values[SEED];
        generate();
        seen_pat_hash = pat_hash();
    }
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    seen_style = values[STYLE];
    seen_seed = values[SEED];
    generate();
    seen_pat_hash = pat_hash();
    update();
}
static void reset(void) { slice_at = 0; bar = 0; v.pending = 0.0f; v.ratchets = 0; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); seen_seed = values[SEED]; regen = 1; }
static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t BLACK[11] = {1, 3, 5, 8, 10, 13, 15, 17, 20, 22, 25};

/* the keyboard edits the steps on every page (see the top) */
static void key(int note)
{
    if (note < 0) return;
    int bar0 = S_STEP + values[EBAR] * 16, other = S_STEP + (1 - values[EBAR]) * 16, bit = 1 << values[INST];
    for (int i = 0; i < 16; i++)
        if (WHITE[i] == note) values[bar0 + i] = (int16_t)(values[bar0 + i] ^ bit);
    for (int i = 0; i < 11; i++) {
        if (BLACK[i] != note) continue;
        if (i < 7) values[INST] = (int16_t)i;
        else if (i < 9) values[EBAR] = (int16_t)(i - 7);
        else if (i == 9) for (int st = 0; st < 16; st++) values[bar0 + st] = (int16_t)(values[bar0 + st] & ~bit);
        else for (int st = 0; st < 16; st++) values[other + st] = values[bar0 + st];
    }
}

/* lit keys: the steps of the chosen bar the chosen drum is on, the step playing blinking through them,
   and the black keys of the drum and the bar */
static uint32_t leds(void)
{
    uint32_t on = 1u << BLACK[values[INST]] | 1u << BLACK[7 + values[EBAR]];
    int bar0 = values[EBAR] * 16, now = dv_is_playing() ? playing_slice : -1;
    for (int i = 0; i < 16; i++)
        if ((((values[S_STEP + bar0 + i] >> values[INST]) & 1) != 0) != (now == bar0 + i)) on |= 1u << WHITE[i];
    return on;
}

static float chance(void) { return (float)(dv_rng_u32(&rng) >> 8) * (1.0f / 16777216.0f); }

/* the slice that plays at position `at`: itself, or (CHOP, more in a fill bar) another one */
static void play_slice(int at, float slice_len)
{
    int src = at;
    float chop = (float)values[CHOP] * 0.01f;
    if ((bar & 3u) == 3u) chop += (1.0f - chop) * (float)values[FILL] * 0.008f;
    if (chance() < chop) src = (int)(dv_rng_u32(&rng) % NSLICE) & ~((dv_rng_u32(&rng) & 1u) ? 0 : 1);
    played_from = (uint8_t)src;
    playing_slice = (uint8_t)at;
    chopped = (uint8_t)(src != at);
    uint8_t s = PAT(src);
    float human = (float)values[HUMAN] * 0.004f, vel = (s & ACCENT ? 1.0f : 0.7f) * (1.0f - human * chance());
    if (s & KICK) { v.vel_k = vel; v.k_att = 8.0f; v.k_pitch = 1.0f; }
    if (s & (SNARE | GHOST)) { v.vel_s = s & SNARE ? vel : vel * 0.35f; v.s_att = 10.0f; }
    if (s & (HAT | OPEN)) { v.vel_h = vel * 0.8f; v.h_att = 4.0f; v.h_decay = s & OPEN ? 0.9996f : 0.9975f; }
    if (s & RIDE) { v.vel_r = vel * 0.6f; v.r_att = 6.0f; }
    /* STUTTER: two or three quick hits of the snare or hats inside the slice */
    v.ratchets = 0;
    v.ratchet_mask = (uint8_t)(s & (SNARE | GHOST | HAT));
    if (v.ratchet_mask && chance() < (float)values[STUTTER] * 0.01f) {
        v.ratchets = (uint8_t)(1u + (dv_rng_u32(&rng) & 1u));
        v.ratchet_every = slice_len / (float)(v.ratchets + 1u);
        v.ratchet_left = v.ratchet_every;
    }
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    if (regen) { regen = 0; generate(); seen_pat_hash = pat_hash(); }
    int x2 = values[SPEED] == 1;
    float slice_len = x2 ? step_len * 0.5f : step_len;
    uint32_t sl = dv_song_step() * (x2 ? 2u : 1u);    /* the slice from the song position (dv_song_step), never counted here: always on the bar */
    slice_at = (uint8_t)(sl % NSLICE);
    bar = (uint8_t)(sl / 16u);
    play_slice(slice_at, slice_len);
    slice_at = (uint8_t)((slice_at + 1u) % NSLICE);
    if (x2) {                                       /* the second slice of this 1/16, swung */
        v.pending = slice_len * (1.0f + k.swing);
        v.slice_len = slice_len;
        v.pending_slice = slice_at;
        slice_at = (uint8_t)((slice_at + 1u) % NSLICE);
    }
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS, tune = k.tune;
    float k_decay = k.k_decay, s_decay = k.s_decay, r_decay = k.r_decay;
    for (unsigned i = 0; i < n; i++) {
        if (v.pending > 0.0f && (v.pending -= 1.0f) <= 0.0f) play_slice(v.pending_slice, v.slice_len);
        if (v.ratchets && (v.ratchet_left -= 1.0f) <= 0.0f) {
            v.ratchets--; v.ratchet_left = v.ratchet_every;
            if (v.ratchet_mask & (SNARE | GHOST)) { v.vel_s *= 0.8f; v.s_att = 10.0f; }
            if (v.ratchet_mask & HAT) { v.vel_h *= 0.8f; v.h_att = 4.0f; }
        }
        /* each voice: rises over a few samples to its velocity, then decays */
        if (v.k_att > 0.0f) { v.k_env += (v.vel_k - v.k_env) / v.k_att; v.k_att -= 1.0f; } else v.k_env *= k_decay;
        if (v.s_att > 0.0f) { v.s_env += (v.vel_s - v.s_env) / v.s_att; v.s_att -= 1.0f; } else v.s_env *= s_decay;
        if (v.h_att > 0.0f) { v.h_env += (v.vel_h - v.h_env) / v.h_att; v.h_att -= 1.0f; } else v.h_env *= v.h_decay;
        if (v.r_att > 0.0f) { v.r_env += (v.vel_r - v.r_env) / v.r_att; v.r_att -= 1.0f; } else v.r_env *= r_decay;
        /* kick, matched to Diogo's reference one-shots: a 360 Hz click that falls under 100 Hz within
           10 ms, then a long sub tail at about 45 Hz; lightly driven */
        v.k_pitch *= 0.9975f;
        v.k_phase += (48.0f + 312.0f * v.k_pitch) * tune * inv; if (v.k_phase >= 1.0f) v.k_phase -= 1.0f;
        float kick = dv_softclip(dv_sin(v.k_phase) * 1.25f) * v.k_env;
        /* snare: a body at ~190 Hz and noise through a band */
        float noise = dv_rng_bipolar(&rng);
        /* snare, matched to the references: no low body, bright noise from 1 to 6 kHz with some air
           above (BRIGHT), and a metallic ring at about 1.4 kHz */
        v.s_phase += 1420.0f * tune * inv; if (v.s_phase >= 1.0f) v.s_phase -= 1.0f;
        float s_low = dv_svf_lp(&v.s_band, noise), s_high = noise - s_low - v.s_band.q * v.s_band.band;
        float snare = (v.s_band.band * 1.1f + s_high * 0.12f * k.bright + dv_sin(v.s_phase) * 0.12f) * v.s_env;
        /* hats: noise, high-passed */
        float hats = dv_svf2_hp(&v.h_high, noise) * v.h_env * 0.6f;
        /* ride: an inharmonic FM ping */
        v.r_mod += 1170.0f * tune * inv; if (v.r_mod >= 1.0f) v.r_mod -= 1.0f;
        v.r_phase += 520.0f * tune * inv; if (v.r_phase >= 1.0f) v.r_phase -= 1.0f;
        float ride = dv_sin(v.r_phase + dv_sin(v.r_mod) * 0.6f) * v.r_env * 0.5f;
        float x = kick * k.level[0] + snare * k.level[1] + hats * k.level[2] + ride * k.level[3];
        /* CRUNCH: drive and a lower sample rate, the sampler grit of old jungle */
        if (k.crunch > 0.0f) {
            x = dv_softclip(x * (1.0f + 3.0f * k.crunch));
            v.crush_n += 1.0f;
            if (v.crush_n >= 1.0f + k.crunch * 5.0f) { v.crush_n = 0.0f; v.crush_hold = x; }
            x = x + (v.crush_hold - x) * k.crunch;
        }
        out[i] = dv_softclip(x * 1.3f);
    }
}

/* the picture: the two-bar break as two rows of slices, each a column of lights, one per drum (KICK at
   the bottom in lime, SNARE cyan, the hats and ride violet, ACCENT a white cap). A scan line runs over
   the slice playing; a chopped slice draws an arc back to where it was taken from. The drum and bar the
   keys edit stay lit (amber). */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    const uint16_t col[6] = {DV_C_LIME, DV_C_K2, DV_C_DEEP, DV_C_K3, DV_C_K3, DV_C_K3};
    float cell = (float)w / 16.0f, half = (float)h / 2.0f;
    for (int i = 0; i < NSLICE; i++) {
        float cx = (float)x + ((float)(i % 16) + 0.5f) * cell, base = (float)y + (float)(i / 16) * half + half - 10.0f;
        uint8_t s = PAT(i);
        int now = i == playing_slice && dv_is_playing(), bar = i / 16 == values[EBAR];
        if (now) { dv_fill_glow(fb, (int)(cx - cell * 0.5f), (int)(base - half + 12.0f), (int)cell, (int)half - 4, DV_C_LIME, 0.18f);
                   dv_glow(fb, cx, base, 14.0f, DV_C_LIME, 0.8f); }
        for (int d = 0; d < 6; d++) {
            float py = base - (float)d * 7.0f;
            int lit = bar && d == values[INST];
            if (s & (1 << d)) {
                if (now) dv_glow(fb, cx, py, 6.0f, col[d], 0.9f);
                dv_disc(fb, cx, py, d < 2 ? 2.8f : 2.0f, now ? DV_C_TEXT : lit ? DV_C_K4 : col[d]);
            } else {
                dv_disc(fb, cx, py, 0.7f, lit ? DV_C_K4 : DV_C_PANEL);
            }
        }
        if (s & ACCENT) dv_fill(fb, (int)(cx - 3.0f), (int)(base - 46.0f), 6, 2, values[INST] == 6 && bar ? DV_C_K4 : DV_C_TEXT);
    }
    dv_fill(fb, x, (int)((float)y + (float)values[EBAR] * half + half - 3.0f), w, 1, DV_C_K4);   /* the bar the keys edit */
    if (chopped && dv_is_playing()) {
        float fx = (float)x + ((float)(played_from % 16) + 0.5f) * cell, fy = (float)y + (float)(played_from / 16) * half + 4.0f;
        float tx = (float)x + ((float)(playing_slice % 16) + 0.5f) * cell, ty = (float)y + (float)(playing_slice / 16) * half + 4.0f;
        dv_line_glow(fb, fx, fy, (fx + tx) * 0.5f, fy - 8.0f, 1.5f, DV_C_TEXT, 0.9f);
        dv_line_glow(fb, (fx + tx) * 0.5f, fy - 8.0f, tx, ty, 1.5f, DV_C_TEXT, 0.9f);
    }
}

const dv_machine_t DV_BREAKS = {
    "BREAKS", "BREAKS", 13, NPARAM, 5, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, 0,
};
