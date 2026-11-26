/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Liga ("alloy"): struck metal, dark and futuristic, after Diogo's own synth bounces (grainy,
 * inharmonic, full up to 8 kHz, haze between the hits). Unlike Umbra it has no drone and no
 * distortion (Diogo, 2026-11-26: "the drones have too much distortion").
 *
 * Five tuned resonators are struck by a short click and a burst of NOISE. STRUCT bends their
 * ratios from a tuned, stretched series (0) through a free bar (50, a marimba of steel) to a plate
 * whose modes crowd together and beat (100). DECAY is how long they ring, the higher modes always
 * shorter; BRIGHT tilts the strike and the modes towards the top. DIVE drops every mode from up to
 * two octaves above onto its note in a few tens of ms (the zap), SWEEP slides STRUCT over eight bars
 * (the diagonal lines in his spectra), ROLL turns some steps into ratchets of 2 to 4 strikes, and
 * HAZE keeps the resonators singing softly from noise between the hits, so the gaps are never dry.
 *
 * The line: sixteen sixteenths from SEED; DENSITY of them strike, SPREAD sends notes from the root
 * to its neighbours, accents from SEED and ACCENT. SEQ rolls the next seed. Places come from the
 * song position (dv_song_step); it follows the swarm's chord (dv_chord_shift). The keys transpose;
 * in KEYS (EDIT) they strike it. Home: G3. A track is mono: the width comes from the master. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
#define NMODE 5
enum { STRUCT, DECAY, BRIGHT, NOISE, DIVE, SWEEP, ROLL, HAZE, SEED, SPREAD, DENSITY, ACCENT, NPARAM };
enum { PAGE_METAL, PAGE_MOTION, PAGE_LINE, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"STRUCT", 0, 100, 62, 0}, {"DECAY", 0, 100, 55, 0}, {"BRIGHT", 0, 100, 55, 0},   {"NOISE", 0, 100, 60, 0},
    {"DIVE", 0, 100, 30, 0},   {"SWEEP", 0, 100, 35, 0}, {"ROLL", 0, 100, 25, 0},     {"HAZE", 0, 100, 35, 0},
    {"SEED", 0, 127, 9, 0},    {"SPREAD", 0, 100, 25, 0}, {"DENSITY", 4, 16, 9, 0},  {"ACCENT", 0, 100, 55, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {STRUCT, DECAY, BRIGHT, NOISE},
    {DIVE, SWEEP, ROLL, HAZE},
    {SEED, SPREAD, DENSITY, ACCENT},
};
static const char *const PAGES[NPAGE] = {"LIGA", "MOTION", "LINE"};

/* mode ratios: a stretched harmonic series, a free bar, a plate */
static const float SHAPES[3][NMODE] = {
    {1.0f, 2.01f, 3.03f, 4.2f, 5.43f},
    {1.0f, 2.756f, 5.404f, 8.933f, 13.34f},
    {1.0f, 1.594f, 2.136f, 2.296f, 2.653f},
};
static const int8_t AWAY[8] = {1, 1, 2, -1, -2, 2, 12, -1};

static int16_t values[NPARAM];
static volatile int8_t transpose;               /* the keys, outside KEYS: semitones from the middle G */
static volatile uint8_t step_now = 0xFFu, held;
static volatile uint8_t slot_on[NSLOT], slot_acc[NSLOT], slot_roll[NSLOT];
static volatile int8_t slot_note[NSLOT];
static volatile float shown_mode[NMODE];        /* each mode's ring, 0..1, for the picture */

static struct {
    float decay[NMODE], gain[NMODE], hazein[NMODE], ndecay, bright, noise, dive, sweep, haze, structure;
} k;
static struct {
    float y1[NMODE], y2[NMODE], b1[NMODE], b2[NMODE], gn[NMODE], amp[NMODE];
    float pitch, shift, nenv, dive, level, lp, haze, click;
    float roll_len, roll_left, roll_acc;
    unsigned roll_n;
    dv_rng_t rng;
} v;

static void generate(void)
{
    dv_rng_t rng = {0x7F4A7C15u ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t on[NSLOT], acc[NSLOT], roll[NSLOT];
    int8_t note[NSLOT];
    for (int i = 0; i < NSLOT; i++) { on[i] = 1; note[i] = 0; roll[i] = 1; acc[i] = (uint8_t)(dv_rng_u32(&rng) % 150u); }
    for (int n = NSLOT - values[DENSITY], tries = 0; n > 0 && tries < 64; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSLOT - 1u));
        if (on[at]) { on[at] = 0; n--; }
    }
    uint32_t spread = (uint32_t)values[SPREAD] * 655u, rolls = (uint32_t)values[ROLL] * 400u;
    for (int at = 1; at < NSLOT; at++) {
        uint32_t r = dv_rng_u32(&rng), q = dv_rng_u32(&rng);
        if (!on[at]) continue;
        if (note[at - 1] == 0 && (r & 0xFFFFu) < spread) note[at] = AWAY[(r >> 16) % 8u];
        if ((q & 0xFFFFu) < rolls) roll[at] = (uint8_t)(2u + (q >> 16) % 3u);
    }
    acc[0] = 255;
    for (int n = 0; n < 3; n++) acc[1 + dv_rng_u32(&rng) % (NSLOT - 1u)] = (uint8_t)(200u + dv_rng_u32(&rng) % 56u);
    for (int i = 0; i < NSLOT; i++) { slot_on[i] = on[i]; slot_note[i] = note[i]; slot_acc[i] = acc[i]; slot_roll[i] = roll[i]; }
}

static void update(void)
{
    float ms = 60.0f * dv_exp2((float)values[DECAY] * 0.05f);            /* 60 ms .. about 2 s */
    float tilt = (float)values[BRIGHT] * 0.01f;
    for (int m = 0; m < NMODE; m++) {
        k.decay[m] = dv_settle_ms(ms / (1.0f + 0.55f * (float)m));
        k.gain[m] = dv_exp2(-(float)m * (1.2f - tilt));                   /* BRIGHT lifts the top modes */
        k.hazein[m] = dv_sqrt(1.0f - k.decay[m]) * 0.5f;                  /* a long ring needs little noise */
    }
    k.bright = 0.04f + tilt * 0.6f;                                       /* the strike's low-pass */
    k.noise = (float)values[NOISE] * 0.012f;
    k.ndecay = dv_settle_ms(2.0f + (float)values[NOISE] * 0.3f);          /* 2 .. 32 ms of noise */
    k.dive = (float)values[DIVE] * 0.24f;                                 /* semitones, up to two octaves */
    k.sweep = (float)values[SWEEP] * 0.005f;
    k.haze = (float)values[HAZE] * 0.01f;
    k.structure = (float)values[STRUCT] * 0.02f;                          /* 0 .. 2 across SHAPES */
    generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    held = 0;
    v.rng.s = 0x51ED270Bu;
    for (int m = 0; m < NMODE; m++) v.y1[m] = v.y2[m] = v.amp[m] = 0.0f;
    v.level = v.nenv = v.dive = v.haze = v.click = v.lp = 0.0f;
    v.roll_n = 0;
    update();
}

static void reset(void) { step_now = 0xFFu; v.roll_n = 0; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); generate(); }
static void key(int note)
{
    if (note >= 0) transpose = (int8_t)dv_clampf((float)(note - 14), -12.0f, 12.0f);
}
static uint32_t leds(void) { return 1u << (14 + transpose); }

static void strike(float acc)
{
    float a = 1.0f - 0.8f * (1.0f - acc) * ((float)values[ACCENT] * 0.01f);   /* 0.2 .. 1 */
    v.level = a;
    v.nenv = a;
    v.click = a;
    v.dive = 1.0f;
}

static void hit(float semi, float acc, unsigned rolls, float step_len)
{
    v.pitch = semi;
    strike(acc);
    v.roll_n = rolls > 1u && step_len > 0.0f ? rolls - 1u : 0u;
    v.roll_len = step_len / (float)(rolls ? rolls : 1u);
    v.roll_left = v.roll_len;
    v.roll_acc = acc * 0.7f;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    if (dv_keys_on(&DV_LIGA)) return;             /* KEYS: the keys strike it */
    unsigned slot = dv_song_step() % NSLOT;       /* from the song position: always on the bar */
    step_now = (uint8_t)slot;
    if (slot_on[slot])
        hit((float)(slot_note[slot] + transpose), (float)slot_acc[slot] * (1.0f / 255.0f), slot_roll[slot], step_len);
}

static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) hit((float)semi, 1.0f, 1u, 0.0f);
}

/* sin(a) for 0 <= a <= 1.42 rad, to about 1e-4: a resonator's pitch hangs on its cosine near 1, where
   dv_sin's parabola is a few per cent off */
static inline float sin_small(float a)
{
    float a2 = a * a;
    return a * (1.0f - a2 * (1.0f / 6.0f) * (1.0f - a2 * (1.0f / 20.0f) * (1.0f - a2 * (1.0f / 42.0f))));
}

/* the modes' frequencies and coefficients, for the current pitch, dive and structure */
static void tune(float ratio_base)
{
    float s = dv_clampf(k.structure + dv_sin(dv_song_cycle(128u)) * k.sweep * 2.0f, 0.0f, 2.0f);
    int lo = s >= 1.0f ? 1 : 0;
    float fr = s - (float)lo;
    float semis = v.pitch + v.shift + k.dive * v.dive * v.dive;
    float base = 196.0f * dv_exp2(semis * (1.0f / 12.0f)) * ratio_base;       /* G3 */
    for (int m = 0; m < NMODE; m++) {
        float ratio = SHAPES[lo][m] + (SHAPES[lo + 1][m] - SHAPES[lo][m]) * fr;
        float w = base * ratio * (1.0f / (float)DV_FS);                         /* cycles per sample */
        if (w > 0.45f) { v.b1[m] = v.b2[m] = v.gn[m] = 0.0f; continue; }      /* above Nyquist: silent */
        float r = k.decay[m];
        float sh = sin_small(3.14159265f * w);                                  /* cos = 1 - 2 sin^2(w/2), exact for low notes */
        v.b1[m] = 2.0f * r * (1.0f - 2.0f * sh * sh);
        v.b2[m] = r * r;
        v.gn[m] = dv_sin(w) * k.gain[m];                                       /* an even strike at any pitch */
    }
}

static void render(float *out, unsigned n)
{
    int playing = dv_is_playing() || held;
    v.shift += ((float)dv_chord_shift() - v.shift) * 0.02f;
    float dive_fall = dv_settle_ms(45.0f);
    float haze_target = playing ? k.haze : 0.0f;
    float peak[NMODE] = {0};
    for (unsigned i = 0; i < n; i++) {
        if ((i & 15u) == 0u) tune(1.0f);
        if (v.roll_n && (v.roll_left -= 1.0f) <= 0.0f) {                 /* the ratchet's next strike */
            strike(v.roll_acc);
            v.roll_acc *= 0.75f;
            v.roll_left += v.roll_len;
            v.roll_n--;
        }
        v.dive *= dive_fall;
        v.nenv *= k.ndecay;
        v.haze += (haze_target - v.haze) * 0.0003f;
        float nz = dv_rng_bipolar(&v.rng);
        v.lp += (nz - v.lp) * k.bright;
        float exc = v.click * 2.0f + v.lp * v.nenv * k.noise * 4.0f;
        v.click = 0.0f;
        float sum = 0.0f;
        for (int m = 0; m < NMODE; m++) {
            float x = exc * v.gn[m] + v.lp * v.haze * k.hazein[m] * k.gain[m];
            float y = v.b1[m] * v.y1[m] - v.b2[m] * v.y2[m] + x;
            y = dv_clampf(y, -4.0f, 4.0f);
            v.y2[m] = v.y1[m];
            v.y1[m] = y;
            sum += y;
            float a = y < 0.0f ? -y : y;
            if (a > peak[m]) peak[m] = a;
        }
        float air = (nz - v.lp) * (v.nenv * 2.5f + v.haze * 1.2f) * k.noise * (0.3f + k.bright);   /* grain above the modes */
        out[i] = dv_softclip((sum * 0.55f + air) * 0.8f);
    }
    for (int m = 0; m < NMODE; m++) shown_mode[m] = dv_clampf(peak[m] * 2.0f, 0.0f, 1.0f);
}

/* the picture: a lattice. Five polygons, one per mode (three to seven sides), turn at their own
   rates and flare as their mode rings; the struct pulls them apart (tuned) or crowds them (plate).
   The line sits on an outer ring of ticks: a strike as a bar sized by its accent, a ratchet as
   stacked bars, the step playing white. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float crowd = (float)values[STRUCT] * 0.01f;
    const uint16_t cols[NMODE] = {DV_C_K2, DV_C_K3, DV_C_LIME, DV_C_K2, DV_C_K4};
    dv_glow(fb, cx, cy, 20.0f + shown_mode[0] * 20.0f, DV_C_K2, 0.2f + shown_mode[0] * 0.6f);
    for (int m = 0; m < NMODE; m++) {
        int sides = 3 + m;
        float r = 14.0f + (float)m * (11.0f - crowd * 6.0f) + shown_mode[m] * 4.0f;
        float rot = t * (0.02f + 0.013f * (float)m) * (m & 1 ? -1.0f : 1.0f);
        float k2 = 0.15f + shown_mode[m] * 0.85f;
        for (int s = 0; s < sides; s++) {
            float a0 = rot + (float)s / (float)sides, a1 = rot + (float)(s + 1) / (float)sides;
            dv_line_glow(fb, cx + r * dv_sin(a0), cy - r * dv_sin(a0 + 0.25f), cx + r * dv_sin(a1), cy - r * dv_sin(a1 + 0.25f),
                         1.0f, cols[m], k2);
        }
    }
    dv_arc(fb, cx, cy, 64.0f, 1.0f, 0.0f, 1.0f, DV_C_DEEP);
    for (int i = 0; i < NSLOT; i++) {
        int now = s16 < 16u && i == step_now;
        float a0 = (float)i / (float)NSLOT, sa = dv_sin(a0), ca = dv_sin(a0 + 0.25f);
        if (!slot_on[i]) { dv_disc(fb, cx + 64.0f * sa, cy - 64.0f * ca, 0.8f, DV_C_LINE); continue; }
        float len = 3.0f + (float)slot_acc[i] * (5.0f / 255.0f), r0 = 61.0f + (float)slot_note[i] * 0.6f;
        uint16_t c = now ? DV_C_TEXT : (slot_note[i] ? DV_C_K3 : DV_C_K2);
        for (unsigned b = 0; b < slot_roll[i]; b++) {
            float r1 = r0 + (float)b * (len + 1.5f);
            dv_line(fb, cx + r1 * sa, cy - r1 * ca, cx + (r1 + len) * sa, cy - (r1 + len) * ca, now ? 2.0f : 1.2f, c);
        }
        if (now) dv_glow(fb, cx + r0 * sa, cy - r0 * ca, 10.0f, DV_C_K2, 1.0f);
    }
}

const dv_machine_t DV_LIGA = {
    "LIGA", "LIGA", 21, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
