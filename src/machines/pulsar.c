/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Pulsar: a dark machine voice that talks in loops. It took Fabrica's place (2026-11-26, Diogo:
 * "something cooler than Fabrica"): instead of bits redrawn at random, two fixed lanes of other
 * lengths than the bar turn against the sixteen steps, so the line never quite repeats within a
 * bar yet always comes back (a 5 against a 7 against 16: a cycle of 560 steps). Hypnotic, not random.
 *
 * The voice: a saw hard-synced to the note (SYNC: how far above it the synced saw runs), whose ratio
 * leaps up on every hit and falls back (ZAP), through two formant band-passes (VOWEL: a dark "oo" to
 * an open "ae"), so it sounds like a machine speaking; NOISE adds a grain of air to each hit, DECAY
 * is its length. Lane A (LEN A steps long) moves the sync, lane B (LEN B) the vowel, DEPTH how far.
 * No drone, no drive: it stays below its clip.
 *
 * The line: sixteen sixteenths from SEED; DENSITY of them hit, SPREAD sends notes from the root to its
 * neighbours, accents from SEED and ACCENT. SEQ rolls the next seed (lanes included). Places come from
 * the song position (dv_song_step); it follows the swarm's chord (dv_chord_shift). The keys transpose;
 * in KEYS (EDIT) they play it. Home: G2. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
#define NLANE 16
enum { SYNC, ZAP, VOWEL, DECAY, LEN_A, LEN_B, DEPTH, NOISE, SEED, SPREAD, DENSITY, ACCENT, NPARAM };
enum { PAGE_VOICE, PAGE_LANES, PAGE_LINE, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"SYNC", 0, 100, 35, 0},  {"ZAP", 0, 100, 45, 0},    {"VOWEL", 0, 100, 30, 0},   {"DECAY", 0, 100, 40, 0},
    {"LEN A", 2, 15, 5, 0},   {"LEN B", 2, 15, 7, 0},    {"DEPTH", 0, 100, 55, 0},   {"NOISE", 0, 100, 30, 0},
    {"SEED", 0, 127, 3, 0},   {"SPREAD", 0, 100, 20, 0}, {"DENSITY", 4, 16, 10, 0}, {"ACCENT", 0, 100, 60, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {SYNC, ZAP, VOWEL, DECAY},
    {LEN_A, LEN_B, DEPTH, NOISE},
    {SEED, SPREAD, DENSITY, ACCENT},
};
static const char *const PAGES[NPAGE] = {"PULSAR", "LANES", "LINE"};
static const int8_t AWAY[8] = {1, 1, 2, -1, -2, 2, 12, -1};

static int16_t values[NPARAM];
static volatile int8_t transpose;               /* the keys, outside KEYS: semitones from the middle G */
static volatile uint8_t step_now = 0xFFu, held, lane_a_now, lane_b_now;
static volatile uint8_t slot_on[NSLOT], slot_acc[NSLOT], lane_a[NLANE], lane_b[NLANE];
static volatile int8_t slot_note[NSLOT];
static volatile float shown_open;               /* the last hit as it sounds, 0..1, for the picture */

static struct {
    float sync, zap, vowel, decay, zdecay, depth, noise;
} k;
static struct {
    float pm, ps, pitch, shift, amp, amp_target, zenv, z_target, la, lb, ta, tb, hp, atk;
    dv_rng_t rng;
    dv_svf_t f1, f2;
} v;

static void generate(void)
{
    dv_rng_t rng = {0x3C6EF372u ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t on[NSLOT], acc[NSLOT];
    int8_t note[NSLOT];
    for (int i = 0; i < NSLOT; i++) { on[i] = 1; note[i] = 0; acc[i] = (uint8_t)(dv_rng_u32(&rng) % 150u); }
    for (int n = NSLOT - values[DENSITY], tries = 0; n > 0 && tries < 64; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSLOT - 1u));
        if (on[at]) { on[at] = 0; n--; }
    }
    uint32_t spread = (uint32_t)values[SPREAD] * 655u;
    for (int at = 1; at < NSLOT; at++) {
        uint32_t r = dv_rng_u32(&rng);
        if (!on[at]) continue;
        if (note[at - 1] == 0 && (r & 0xFFFFu) < spread) note[at] = AWAY[(r >> 16) % 8u];
    }
    acc[0] = 255;
    for (int n = 0; n < 3; n++) acc[1 + dv_rng_u32(&rng) % (NSLOT - 1u)] = (uint8_t)(200u + dv_rng_u32(&rng) % 56u);
    for (int i = 0; i < NSLOT; i++) { slot_on[i] = on[i]; slot_note[i] = note[i]; slot_acc[i] = acc[i]; }
    for (int i = 0; i < NLANE; i++) {                                     /* the lanes: first step at rest */
        lane_a[i] = i ? (uint8_t)(dv_rng_u32(&rng) % 256u) : 0u;
        lane_b[i] = i ? (uint8_t)(dv_rng_u32(&rng) % 256u) : 0u;
    }
}

static void update(void)
{
    k.sync = (float)values[SYNC] * 0.04f;                                 /* the synced saw 0 .. 4 above the note */
    k.zap = (float)values[ZAP] * 0.06f;                                   /* up to 6 more on a hit */
    k.vowel = (float)values[VOWEL] * 0.01f;
    float ms = 50.0f * dv_exp2((float)values[DECAY] * 0.04f);            /* 50 .. 800 ms */
    k.decay = dv_settle_ms(ms);
    k.zdecay = dv_settle_ms(ms * 0.3f);
    k.depth = (float)values[DEPTH] * 0.01f;
    k.noise = (float)values[NOISE] * 0.01f;
    generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    held = 0;
    v.rng.s = 0xA54FF53Au;
    v.pm = v.ps = v.amp = v.amp_target = v.zenv = v.z_target = v.la = v.lb = v.ta = v.tb = v.hp = 0.0f;
    v.atk = dv_settle_ms(1.5f);
    update();
}

static void reset(void) { step_now = 0xFFu; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); generate(); }
static void key(int note)
{
    if (note >= 0) transpose = (int8_t)dv_clampf((float)(note - 14), -12.0f, 12.0f);
}
static uint32_t leds(void) { return 1u << (14 + transpose); }

static void hit(float semi, float acc)
{
    v.pitch = semi;
    float a = 1.0f - 0.8f * (1.0f - acc) * ((float)values[ACCENT] * 0.01f);   /* 0.2 .. 1 */
    v.amp_target = a;
    v.z_target = a;
}

static void lanes(void)
{
    uint32_t s = dv_song_step();
    unsigned a = s % (unsigned)values[LEN_A], b = s % (unsigned)values[LEN_B];
    lane_a_now = (uint8_t)a;
    lane_b_now = (uint8_t)b;
    v.ta = (float)lane_a[a] * (1.0f / 255.0f);
    v.tb = (float)lane_b[b] * (1.0f / 255.0f);
}

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    lanes();                                      /* the lanes turn in KEYS too */
    if (dv_keys_on(&DV_PULSAR)) return;           /* KEYS: the keys play it */
    unsigned slot = dv_song_step() % NSLOT;       /* from the song position: always on the bar */
    step_now = (uint8_t)slot;
    if (slot_on[slot]) hit((float)(slot_note[slot] + transpose), (float)slot_acc[slot] * (1.0f / 255.0f));
}

static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) hit((float)semi, 1.0f);
}

static void render(float *out, unsigned n)
{
    float sh_c = 1.0f - dv_exp2((float)n * (-0.0045f));
    v.shift += ((float)dv_chord_shift() - v.shift) * sh_c;
    float hz = 98.0f * dv_exp2((v.pitch + v.shift) * (1.0f / 12.0f));  /* G2 */
    float inc = hz * (1.0f / (float)DV_FS);
    float open = 0.0f;
    for (unsigned i = 0; i < n; i++) {
        if ((i & 15u) == 0u) {                                           /* lanes glide, formants follow */
            v.la += (v.ta - v.la) * 0.05f;
            v.lb += (v.tb - v.lb) * 0.05f;
            float vw = dv_clampf(k.vowel + (v.lb - 0.5f) * k.depth, 0.0f, 1.0f);
            float open_f = 0.6f + 0.4f * v.amp;                          /* darker as it fades */
            dv_svf_set(&v.f1, 260.0f * dv_exp2(vw * 1.7f) * open_f, 0.22f);
            dv_svf_set(&v.f2, 850.0f * dv_exp2(vw * 1.6f) * open_f, 0.28f);
        }
        v.amp += (v.amp_target - v.amp) * (1.0f - v.atk);
        if (!held) v.amp_target *= k.decay;
        else v.amp_target *= 0.99992f;
        v.zenv += (v.z_target - v.zenv) * (1.0f - v.atk);
        v.z_target *= k.zdecay;
        float ratio = 1.0f + k.sync + v.la * k.depth * 3.0f + v.zenv * k.zap;
        v.pm += inc;
        if (v.pm >= 1.0f) { v.pm -= 1.0f; v.ps = v.pm * ratio; }        /* hard sync: the slave restarts */
        else v.ps += inc * ratio;
        if (v.ps >= 1.0f) v.ps -= (float)(int)v.ps;
        float saw = 2.0f * v.ps - 1.0f;
        float nz = dv_rng_bipolar(&v.rng);
        v.hp += (nz - v.hp) * 0.3f;
        float x = saw + (nz - v.hp) * k.noise * 1.5f * v.zenv;
        dv_svf_lp(&v.f1, x);
        dv_svf_lp(&v.f2, x);
        float y = (v.f1.band * 0.29f + v.f2.band * 0.2f + v.f1.low * 0.09f) * v.amp;
        out[i] = dv_softclip(y);
        open = v.amp;
    }
    v.amp = dv_ftz(v.amp);
    v.amp_target = dv_ftz(v.amp_target);
    v.zenv = dv_ftz(v.zenv);
    v.z_target = dv_ftz(v.z_target);
    shown_open = open;
}

/* the picture: a pulsar. A bright core flares with each hit; two beams sweep round it, one per
   lane, at the lane's step and stretched by its value; each lane is a ring of LEN dots (the step
   playing lit); the line sits on the outer ring, a tick per hit sized by its accent. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float open = dv_clampf(shown_open * 1.3f, 0.0f, 1.0f);
    int la = values[LEN_A], lb = values[LEN_B];
    dv_glow(fb, cx, cy, 16.0f + open * 22.0f, DV_C_K4, 0.3f + open * 0.9f);
    for (int r = 0; r < 2; r++) {
        int len = r ? lb : la, now = r ? lane_b_now : lane_a_now;
        float rad = r ? 44.0f : 30.0f, val = (float)(r ? lane_b[now % NLANE] : lane_a[now % NLANE]) * (1.0f / 255.0f);
        uint16_t c = r ? DV_C_K3 : DV_C_K2;
        dv_arc(fb, cx, cy, rad, 1.0f, 0.0f, 1.0f, DV_C_DEEP);
        for (int i = 0; i < len; i++) {
            float a = (float)i / (float)len, sa = dv_sin(a), ca = dv_sin(a + 0.25f);
            float vv = (float)(r ? lane_b[i] : lane_a[i]) * (1.0f / 255.0f);
            dv_disc(fb, cx + rad * sa, cy - rad * ca, i == now ? 2.6f : 1.0f + vv * 1.2f, i == now ? DV_C_TEXT : c);
        }
        float a = (float)now / (float)len + 0.01f * dv_sin(t * 0.7f + (float)r * 0.5f);
        float sa = dv_sin(a), ca = dv_sin(a + 0.25f), len2 = 14.0f + val * 40.0f;
        dv_line_glow(fb, cx + 8.0f * sa, cy - 8.0f * ca, cx + (rad + len2 * 0.5f) * sa, cy - (rad + len2 * 0.5f) * ca, 1.2f, c, 0.4f + open * 0.6f);
    }
    dv_disc(fb, cx, cy, 4.0f + open * 3.0f, DV_C_TEXT);
    dv_arc(fb, cx, cy, 62.0f, 1.0f, 0.0f, 1.0f, DV_C_DEEP);
    for (int i = 0; i < NSLOT; i++) {
        int now = s16 < 16u && i == step_now;
        float a0 = (float)i / (float)NSLOT, sa = dv_sin(a0), ca = dv_sin(a0 + 0.25f);
        if (!slot_on[i]) { dv_disc(fb, cx + 62.0f * sa, cy - 62.0f * ca, 0.8f, DV_C_LINE); continue; }
        float len = 3.0f + (float)slot_acc[i] * (6.0f / 255.0f), r0 = 59.0f + (float)slot_note[i] * 0.6f;
        dv_line(fb, cx + r0 * sa, cy - r0 * ca, cx + (r0 + len) * sa, cy - (r0 + len) * ca, now ? 2.0f : 1.2f,
                now ? DV_C_TEXT : (slot_note[i] ? DV_C_K3 : DV_C_K4));
        if (now) dv_glow(fb, cx + r0 * sa, cy - r0 * ca, 10.0f, DV_C_K4, 1.0f);
    }
}

const dv_machine_t DV_PULSAR = {
    "PULSAR", "PULSAR", 22, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
