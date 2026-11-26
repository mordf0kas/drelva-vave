/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Pum: a fart machine, for fun (Diogo 2026-11-26: "instalar a fart machine para gozar com a minha miúda").
 *
 * The voice is a lip buzz: a saw at SIZE (40 to 170 Hz, the bigger the lower), driven hard into a clipper
 * so it rasps, through a 12 dB low-pass for the body. Its pitch wobbles at random (FLAP, a fresh target
 * every few milliseconds) and bends over the note (BEND: down for a sad one, up for a squeaky ending).
 * The level flutters as the cheeks flap: an amplitude wobble whose rate and depth come from FLAP, with
 * dropouts (sputters) as it runs out. WET mixes in a band of noise gated by the same flutter. Every note
 * lasts LENGTH (80 ms to 2.5 s), with a short random variation, and fades out sputtering.
 *
 * The sequence: two bars of 1/16 slots made from SEED, with AMOUNT farts in them, each its own pitch and
 * length. SEQ rolls a new seed. Every place comes from the song position (dv_song_step).
 * Outside KEYS every key fires a fart at once (its pitch from the key), so the prank works stopped too;
 * in KEYS (EDIT) the keys and the lane play it. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 32
enum { SIZE, WET, FLAP, LENGTH, SEED, AMOUNT, BEND, SQUEAK, NPARAM };
enum { PAGE_PUM, PAGE_SEQ, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"SIZE", 0, 100, 55, 0}, {"WET", 0, 100, 30, 0},  {"FLAP", 0, 100, 50, 0},  {"LENGTH", 0, 100, 45, 0},
    {"SEED", 0, 127, 7, 0},  {"AMOUNT", 0, 8, 3, 0},  {"BEND", -50, 50, -15, 0}, {"SQUEAK", 0, 100, 25, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {SIZE, WET, FLAP, LENGTH},
    {SEED, AMOUNT, BEND, SQUEAK},
};
static const char *const PAGES[NPAGE] = {"PUM", "SEQ"};

static int16_t values[NPARAM];
static volatile uint8_t step_now = 0xFFu;
/* the sequence: a fart starts in a slot (its pitch in semitones and its length scale), made in the UI context */
static volatile int8_t slot_note[NSLOT];
static volatile uint8_t slot_on[NSLOT], slot_len[NSLOT];
/* a fart asked from the UI context (a key): its pitch, picked up by the next block */
static volatile int8_t key_semi;
static volatile uint8_t key_fire;

static struct {
    float base_hz, wet, flap_hz, flap_depth, len_s, bend, squeak;
} k;
static struct {
    float phase, hz, wobble, wobble_to, flap, env, age, len, semi, sputter;
    uint32_t wobble_left, sputter_left;
    dv_rng_t rng;
    dv_svf2_t body;
    dv_svf_t air;
} v = {.age = 1.0f, .len = 0.1f, .rng = {0x9E3779B9u}};
static volatile float shown_level;              /* how loud it is now, 0..1, for the picture */
static volatile uint32_t shown_count;           /* farts so far, for the picture's puffs */

static void generate(void)
{
    dv_rng_t rng = {0x51ED270Bu ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t on[NSLOT] = {0};
    for (int n = 0, tries = 0; n < values[AMOUNT] && tries < 128; tries++) {
        uint32_t r = dv_rng_u32(&rng);
        int at = (int)(r % NSLOT);
        if (at & 1 && (r >> 8) % 3u) continue;          /* mostly on the eighths */
        if (on[at] || (at && on[at - 1])) continue;     /* never two in a row */
        on[at] = 1;
        n++;
    }
    for (int i = 0; i < NSLOT; i++) {
        uint32_t r = dv_rng_u32(&rng);
        slot_on[i] = on[i];
        slot_note[i] = (int8_t)((int)(r % 13u) - 6);    /* within half an octave of SIZE */
        slot_len[i] = (uint8_t)(50u + (r >> 8) % 100u); /* 0.5 .. 1.5 of LENGTH */
    }
}

static void update(void)
{
    k.base_hz = 170.0f * dv_exp2(-(float)values[SIZE] * 0.021f);         /* 170 .. 40 Hz */
    k.wet = (float)values[WET] * 0.01f;
    k.flap_hz = 9.0f + (float)values[FLAP] * 0.35f;                      /* 9 .. 44 flaps a second */
    k.flap_depth = 0.25f + (float)values[FLAP] * 0.0065f;
    k.len_s = 0.08f * dv_exp2((float)values[LENGTH] * 0.05f);            /* 80 ms .. 2.5 s */
    k.bend = (float)values[BEND] * 0.24f;                                /* semitones over the note, -12 .. +12 */
    k.squeak = (float)values[SQUEAK] * 0.01f;
    generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    key_fire = 0;
    update();
}

static void reset(void) { step_now = 0xFFu; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); generate(); }

static void fart(float semi, float len_scale)
{
    v.semi = semi;
    v.age = 0.0f;
    v.len = k.len_s * len_scale * (0.85f + 0.3f * (float)(dv_rng_u32(&v.rng) & 255u) / 255.0f);
    v.wobble = v.wobble_to = 0.0f;
    v.sputter = 1.0f;
    v.sputter_left = 0;
    shown_count = shown_count + 1u;
}

/* outside KEYS: any key, a fart now (G in the middle as written) */
static void key(int note)
{
    if (note < 0 || dv_keys_on(&DV_PUM)) return;
    key_semi = (int8_t)dv_clampf((float)(note - 14), -12.0f, 12.0f);
    key_fire = 1;
}

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    if (dv_keys_on(&DV_PUM)) return;
    unsigned slot = dv_song_step() % NSLOT;
    step_now = (uint8_t)slot;
    if (slot_on[slot]) fart((float)slot_note[slot], (float)slot_len[slot] * 0.01f);
}

static void play(int semi, int on)
{
    if (on) fart((float)semi, 1.0f);
}

static void render(float *out, unsigned n)
{
    const float inv = 1.0f / (float)DV_FS;
    if (key_fire) { key_fire = 0; fart((float)key_semi, 1.0f); }
    float level = 0.0f;
    for (unsigned i = 0; i < n; i++) {
        if (v.age >= v.len + 0.15f) { out[i] = 0.0f; continue; }
        float u = v.age / v.len;                                 /* 0..1 over the note */
        v.age += inv;
        /* the wobble: a new random target every 6..30 ms, glided to */
        if (v.wobble_left == 0u) {
            v.wobble_to = dv_rng_bipolar(&v.rng) * (0.4f + (float)values[FLAP] * 0.03f);
            v.wobble_left = (uint32_t)(DV_FS / 160) + dv_rng_u32(&v.rng) % (uint32_t)(DV_FS / 40);
        }
        v.wobble_left--;
        v.wobble += (v.wobble_to - v.wobble) * 0.004f;
        /* the pitch: the note, bent over its length, a squeak at the end rising an octave */
        float end = u > 0.7f ? (u - 0.7f) * 3.3f : 0.0f;
        float semi = v.semi + v.wobble + k.bend * u + k.squeak * end * end * 14.0f;
        v.hz = k.base_hz * dv_exp2(semi * (1.0f / 12.0f));
        /* the flutter: the cheeks flapping; faster as it squeaks */
        v.flap += k.flap_hz * (1.0f + end * k.squeak * 2.0f) * inv * (0.9f + 0.2f * v.wobble_to);
        if (v.flap >= 1.0f) v.flap -= 1.0f;
        float flutter = 1.0f - k.flap_depth * (0.5f + 0.5f * dv_sin(v.flap));
        /* the sputters: dropouts, more of them as it runs out */
        if (v.sputter_left == 0u) {
            uint32_t r = dv_rng_u32(&v.rng);
            float chance = 0.08f + u * 0.5f;
            v.sputter = (float)(r & 1023u) < chance * 1023.0f ? 0.15f : 1.0f;
            v.sputter_left = (uint32_t)(DV_FS / 200) + (r >> 10) % (uint32_t)(DV_FS / 60);
        }
        v.sputter_left--;
        /* the level: a 6 ms push, held, out over the last fifth and the tail */
        float env = u < 0.01f ? u * 100.0f : u < 0.8f ? 1.0f : u < 1.0f ? (1.0f - u) * 5.0f : 0.0f;
        v.env += (env * flutter * v.sputter - v.env) * 0.01f;
        if ((i & 7u) == 0u) {
            dv_svf2_set(&v.body, 380.0f + v.hz * 4.0f, 60.0f);
            dv_svf_set(&v.air, 900.0f + v.hz * 6.0f, 0.5f);
        }
        float ia = v.hz * inv;
        v.phase += ia; if (v.phase >= 1.0f) v.phase -= 1.0f;
        float buzz = dv_softclip(dv_saw_blep(v.phase, ia) * 4.0f + 0.6f * flutter);   /* the rasp, lopsided */
        (void)dv_svf_lp(&v.air, dv_rng_bipolar(&v.rng));
        float x = dv_svf2_lp(&v.body, buzz) + v.air.band * k.wet * 1.6f * flutter;
        out[i] = dv_softclip(x * v.env * 0.9f);
        if (v.env > level) level = v.env;
    }
    shown_level = level;
}

/* the picture: two cheeks at the bottom, shaking while it plays, and a green cloud of puffs rising from
   between them, one puff per fart, drifting up and fading; the sequence as 32 dots along the top */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, by = (float)(y + h) - 22.0f, t = dv_ui_time();
    float lv = dv_clampf(shown_level * 1.3f, 0.0f, 1.0f);
    uint32_t count = shown_count;
    for (uint32_t p = 0; p < 6u; p++) {                     /* the last six farts' puffs */
        uint32_t id = count - p;
        if (id == 0u || id > count) break;
        float rise = (float)p * 18.0f + lv * 10.0f, sway = (dv_hash(id, 1u) - 0.5f) * 60.0f;
        float px = cx + sway * ((float)p + 1.0f) * 0.25f + 6.0f * dv_sin(t * 0.3f + dv_hash(id, 2u));
        float py = by - 26.0f - rise, r = 10.0f + (float)p * 3.0f;
        float k = (p == 0u ? 0.4f + lv : 0.7f) / ((float)p + 1.0f);
        dv_glow(fb, px, py, r * 1.8f, DV_C_LIME, k);
        dv_glow(fb, px + r * 0.6f, py - r * 0.4f, r * 1.2f, DV_C_DEEP, k * 0.8f);
    }
    float shake = lv * 2.5f * dv_sin(t * 9.0f);
    for (int s = -1; s <= 1; s += 2) {                     /* the cheeks */
        float ccx = cx + (float)s * (22.0f + shake);
        dv_disc(fb, ccx, by, 24.0f, DV_C_PANEL);
        dv_arc(fb, ccx, by, 24.0f, 1.5f, 0.0f, 1.0f, lv > 0.05f ? DV_C_K4 : DV_C_LINE);
    }
    if (lv > 0.05f) dv_glow(fb, cx, by - 4.0f, 10.0f + lv * 12.0f, DV_C_TEXT, lv);
    for (int i = 0; i < NSLOT; i++) {                      /* the sequence */
        float px = (float)x + 8.0f + (float)i * (float)(w - 16) / (float)(NSLOT - 1);
        int now = s16 < 16u && i == step_now;
        if (slot_on[i]) {
            if (now) dv_glow(fb, px, (float)y + 8.0f, 9.0f, DV_C_LIME, 1.0f);
            dv_disc(fb, px, (float)y + 8.0f, now ? 3.0f : 2.2f, now ? DV_C_TEXT : DV_C_LIME);
        } else {
            dv_disc(fb, px, (float)y + 8.0f, now ? 1.6f : 0.8f, now ? DV_C_TEXT : DV_C_LINE);
        }
    }
}

const dv_machine_t DV_PUM = {
    "PUM", "PUM", 20, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, play,
};
