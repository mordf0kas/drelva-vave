/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Umbra: dark, futuristic sound design in the way of Diogo's own synths (third version, 2026-11-26).
 * The first (legato blooms) and the second (a clean saw line) were both wrong: his synth bounces
 * (Powders II and VII, P33) are grainy, metallic and full up to 8 kHz, over a low line that never
 * stops, with space between the hits instead of silence.
 *
 * Three layers:
 * - the DRONE: a low line on the root (G2), a sine with some saw through a low-pass, always sounding
 *   while the transport runs, so the gaps are never empty; each hit swells it and opens its filter;
 * - the hits: an FM pair at an inharmonic ratio (COLOR: 1 to 4, whole numbers sound tuned, anything
 *   between sounds like metal), its index (METAL) falling faster than its level, plus a burst of
 *   band-passed NOISE; each sixteenth of the line fires one, accented ones harder; DECAY is its length;
 * - the COMB: a tuned feedback comb on the note, damped in its loop, whose length the SWEEP pushes over
 *   four bars (the diagonal lines in his spectra), then a SPACE: four diffusers and a damped loop, a
 *   dark room of its own (a track is mono: the width comes from the master's reverb).
 *
 * The line: sixteen sixteenths from SEED; DENSITY of them fire, SPREAD sends notes from the root to its
 * neighbours (a semitone or a tone, now and then the octave). SEQ rolls the next seed. Every place comes
 * from the song position (dv_song_step). The keys transpose (the G in the middle: as written); in KEYS
 * (EDIT) they fire hits. It follows the swarm's chord (dv_chord_shift). Home: G2 drone, G3 hits. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
enum { COLOR, METAL, NOISE, DECAY, COMB, SWEEP, SPACE, DRONE, SEED, SPREAD, DENSITY, ACCENT, NPARAM };
enum { PAGE_TONE, PAGE_VOICE, PAGE_LINE, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"COLOR", 0, 100, 47, 0}, {"METAL", 0, 100, 55, 0}, {"NOISE", 0, 100, 55, 0},    {"DECAY", 0, 100, 45, 0},
    {"COMB", 0, 100, 40, 0},  {"SWEEP", 0, 100, 40, 0}, {"SPACE", 0, 100, 65, 0},    {"DRONE", 0, 100, 50, 0},
    {"SEED", 0, 127, 5, 0},   {"SPREAD", 0, 100, 30, 0}, {"DENSITY", 4, 16, 11, 0}, {"ACCENT", 0, 100, 60, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {COLOR, METAL, NOISE, DECAY},
    {COMB, SWEEP, SPACE, DRONE},
    {SEED, SPREAD, DENSITY, ACCENT},
};
static const char *const PAGES[NPAGE] = {"UMBRA", "VOICE", "LINE"};

#define COMB_LEN 2048u                          /* down to 21.5 Hz */
#define SP_LEN (142 + 107 + 379 + 277 + 1557)
#define SP_SCALE 4096.0f
static const uint16_t SP_SIZE[5] = {142, 107, 379, 277, 1557};
static int16_t comb_line[COMB_LEN];
static int16_t sp_line[SP_LEN];

static int16_t values[NPARAM];
static volatile int8_t transpose;               /* the keys, outside KEYS: semitones from the middle G */
static volatile uint8_t step_now = 0xFFu, held;
static volatile uint8_t slot_on[NSLOT], slot_acc[NSLOT];
static volatile int8_t slot_note[NSLOT];

static struct {
    float ratio, metal, noise, decay, idecay, comb, sweep, space, tail, drone;
} k;
static struct {
    float pc, pm, pd, pitch, idx, hit, shift, droneamp, denv, damp, splow;
    uint32_t cw, sw[5];
    dv_rng_t rng;
    dv_svf_t nbp;
    dv_svf2_t dlp;
} v;
static volatile float shown_open;               /* the last hit as it rings, 0..1, for the picture */

static const int8_t AWAY[8] = {1, 1, 2, -1, -2, 2, 12, -1};

static void generate(void)
{
    dv_rng_t rng = {0x2545F491u ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t on[NSLOT], acc[NSLOT];
    int8_t note[NSLOT];
    for (int i = 0; i < NSLOT; i++) { on[i] = 1; note[i] = 0; acc[i] = (uint8_t)(dv_rng_u32(&rng) % 150u); }
    for (int n = NSLOT - values[DENSITY], tries = 0; n > 0 && tries < 64; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSLOT - 1u));
        if (on[at]) { on[at] = 0; n--; }
    }
    uint32_t spread = (uint32_t)values[SPREAD] * 655u;
    for (int at = 1; at < NSLOT; at++) {
        if (!on[at]) continue;
        uint32_t r = dv_rng_u32(&rng);
        if (note[at - 1] == 0 && (r & 0xFFFFu) < spread) note[at] = AWAY[(r >> 16) % 8u];
    }
    acc[0] = 255;
    for (int n = 0; n < 3; n++) acc[1 + dv_rng_u32(&rng) % (NSLOT - 1u)] = (uint8_t)(200u + dv_rng_u32(&rng) % 56u);
    for (int i = 0; i < NSLOT; i++) { slot_on[i] = on[i]; slot_note[i] = note[i]; slot_acc[i] = acc[i]; }
}

static void update(void)
{
    k.ratio = 1.0f + (float)values[COLOR] * 0.03f;                        /* 1 .. 4 */
    k.metal = (float)values[METAL] * 0.06f;                               /* FM index up to 6 */
    k.noise = (float)values[NOISE] * 0.01f;
    float ms = 30.0f * dv_exp2((float)values[DECAY] * 0.045f);           /* 30 .. 680 ms */
    k.decay = dv_settle_ms(ms);
    k.idecay = dv_settle_ms(ms * 0.35f);
    k.comb = (float)values[COMB] * 0.0094f;                               /* feedback 0 .. 0.94 */
    k.sweep = (float)values[SWEEP] * 0.01f;
    k.space = (float)values[SPACE] * 0.01f;
    k.tail = 0.55f + (float)values[SPACE] * 0.0038f;                     /* the room's loop: 0.55 .. 0.93 */
    k.drone = (float)values[DRONE] * 0.01f;
    generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    held = 0;
    v.rng.s = 0x9E3779B9u;
    v.pitch = 0.0f;
    for (unsigned i = 0; i < COMB_LEN; i++) comb_line[i] = 0;
    for (unsigned i = 0; i < SP_LEN; i++) sp_line[i] = 0;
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
    v.hit = a;
    v.idx = a;
    v.denv = a;
}

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    if (dv_keys_on(&DV_UMBRA)) return;            /* KEYS: the keys fire it */
    unsigned slot = dv_song_step() % NSLOT;       /* from the song position: always on the bar */
    step_now = (uint8_t)slot;
    if (slot_on[slot]) hit((float)(slot_note[slot] + transpose), (float)slot_acc[slot] * (1.0f / 255.0f));
}

static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) hit((float)semi, 1.0f);
}

static inline float sp_read(unsigned line) { return (float)sp_line[line] * (1.0f / SP_SCALE); }

static void render(float *out, unsigned n)
{
    const float inv = 1.0f / (float)DV_FS;
    int playing = dv_is_playing() || held;
    v.shift += ((float)dv_chord_shift() - v.shift) * 0.02f;
    float sweep = dv_sin(dv_song_cycle(64u)) * k.sweep;        /* over four bars, up to an octave each way */
    float drone_target = playing ? k.drone : 0.0f;
    float root = (dv_keys_on(&DV_UMBRA) ? v.pitch : (float)transpose) + v.shift;   /* KEYS: it follows the keys */
    float dhz = 98.0f * dv_exp2(root * (1.0f / 12.0f));       /* G2 */
    float hz = 196.0f * dv_exp2((v.pitch + v.shift) * (1.0f / 12.0f));   /* G3 */
    float ci = hz * inv, mi = ci * k.ratio, di = dhz * inv;
    float clen = dv_clampf((float)DV_FS / (hz * dv_exp2(sweep)) * 2.0f, 8.0f, (float)(COMB_LEN - 4u));
    dv_svf_set(&v.nbp, 2600.0f + 2400.0f * k.ratio * 0.33f, 0.35f);
    float open = 0.0f;
    unsigned base[5];
    for (unsigned j = 0, at = 0; j < 5; at += SP_SIZE[j], j++) base[j] = at;
    for (unsigned i = 0; i < n; i++) {
        /* the hit: FM, index falling faster than the level, plus a noise burst */
        v.hit *= k.decay;
        v.idx *= k.idecay;
        v.pm += mi; if (v.pm >= 1.0f) v.pm -= 1.0f;
        float mod = dv_sin(v.pm) * k.metal * (0.25f + v.idx);
        v.pc += ci; if (v.pc >= 1.0f) v.pc -= 1.0f;
        float fm = dv_sin(v.pc + mod * 0.159f);
        float nz = dv_rng_bipolar(&v.rng);
        (void)dv_svf_lp(&v.nbp, nz);
        float burst = v.nbp.band * k.noise * 1.6f * v.idx;
        float h = (fm * 0.6f + burst) * v.hit;
        /* the comb: tuned on the note, swept, damped in its loop */
        float rd = (float)v.cw + (float)COMB_LEN - clen;
        uint32_t i0 = (uint32_t)rd;
        float fr = rd - (float)i0;
        float cy = ((float)comb_line[i0 % COMB_LEN] * (1.0f - fr) + (float)comb_line[(i0 + 1u) % COMB_LEN] * fr) * (1.0f / SP_SCALE);
        v.damp += (cy - v.damp) * 0.3f;
        float cin = dv_clampf(h + v.damp * k.comb, -7.9f, 7.9f);
        comb_line[v.cw] = (int16_t)(cin * SP_SCALE);
        v.cw = (v.cw + 1u) % COMB_LEN;
        float voice = h * 0.6f + cy * 0.7f;
        /* the space: four diffusers, then a damped loop */
        float x = voice;
        for (unsigned j = 0; j < 4; j++) {
            unsigned at = base[j] + v.sw[j];
            float d = sp_read(at), w = dv_clampf(x + d * 0.6f, -7.9f, 7.9f);
            sp_line[at] = (int16_t)(w * SP_SCALE);
            x = d - w * 0.6f;
            if (++v.sw[j] >= SP_SIZE[j]) v.sw[j] = 0;
        }
        unsigned at = base[4] + v.sw[4];
        float loop = sp_read(at);
        v.splow += (loop - v.splow) * 0.3f;
        sp_line[at] = (int16_t)(dv_clampf(x + v.splow * k.tail, -7.9f, 7.9f) * SP_SCALE);
        if (++v.sw[4] >= SP_SIZE[4]) v.sw[4] = 0;
        float wet = (x + loop) * 0.5f;
        /* the drone: a low line that never stops while playing */
        v.droneamp += (drone_target - v.droneamp) * 0.0004f;
        v.denv *= k.decay;
        if ((i & 15u) == 0u) dv_svf2_set(&v.dlp, 140.0f * dv_exp2(v.denv * 2.0f), 18.0f);   /* each hit opens it, gently */
        v.pd += di; if (v.pd >= 1.0f) v.pd -= 1.0f;
        float dr = dv_svf2_lp(&v.dlp, dv_sin(v.pd) * 0.7f + dv_saw_blep(v.pd, di) * 0.15f) * v.droneamp * (0.6f + 0.3f * v.denv);
        float y = voice * (1.0f - 0.5f * k.space) + wet * k.space * 1.2f + dr;
        out[i] = dv_softclip(y * 0.9f);
        open = v.hit;
    }
    shown_open = open;
}

/* the picture: an eclipse. A dark disc hides a lime corona that flares with each hit (rays flicker
   round its rim). The line orbits outside: sixteen steps on a ring, a hit as a point lifted by its
   pitch and sized by its accent, a rest as a dot, the step playing white. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float open = dv_clampf(shown_open * 1.4f, 0.0f, 1.0f);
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
