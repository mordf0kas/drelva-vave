/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Sismo Box: the Sismo plugin idea as a machine. A synthesized kick on every beat plus a
 * synthesized low rumble: a decaying sine burst on each 1/16 step, shaped by the Sismo groove
 * figures, through a moving low-pass, saturated and ducked by the kick.
 *
 * The kick's attack has three parts: it starts at the top of the sine (a hard edge), a very
 * fast extra pitch drop (the tick) and a short bright noise burst (the click). Ported from the
 * Drelvarom program of the same name; times and depths are the same, the arithmetic is float
 * at 44.1 kHz instead of Q15 at 16.7 kHz.
 *
 * The keyboard is the step editor on every page, as on Breaks: the sixteen white keys (F3 .. G5) are
 * the sixteen steps; the first black key chooses KICK, the second RUMBLE, the third CLEARs the chosen
 * one. A white key switches the kick there, or the rumble burst (strong, or a hole). The keys light the
 * steps, the step playing blinks through. GROOVE and SEED write the rumble again when they change (the
 * kicks stay); the steps are parameters, so presets keep them. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { RUMBLE, GROOVE, WEIGHT, GRIT, PUMP, PITCH, DECAY, TAIL, CLICK, SNAP, SEED,
       GEN,                     /* the GROOVE and SEED the rumble steps were written from */
       S_STEP, NPARAM = S_STEP + 16 };   /* the steps: rumble level 0..255, +256 a kick */
#define KICK_BIT 256
#define HOLE 12
#define STRONG 217

static const char *const GROOVES[6] = {"ROLL", "OFFBT", "GALLP", "TRIPL", "WAREH", "GEN"};
static const dv_param_t PARAMS[NPARAM] = {
    {"RUMBLE", 0, 100, 65, 0}, {"GROOVE", 0, 5, 4, GROOVES}, {"WEIGHT", 0, 100, 50, 0},
    {"GRIT", 0, 100, 45, 0},   {"PUMP", 0, 100, 80, 0},      {"PITCH", -12, 12, 0, 0},
    {"DECAY", 0, 100, 34, 0},  {"TAIL", 0, 100, 50, 0},      {"CLICK", 0, 100, 55, 0},
    {"SNAP", 0, 100, 50, 0},   {"SEED", 0, 127, 1, 0},
    {"GEN", -1, 32767, -1, 0},
#define S4 {"STEP", 0, 511, 0, 0}, {"STEP", 0, 511, 0, 0}, {"STEP", 0, 511, 0, 0}, {"STEP", 0, 511, 0, 0}
    S4, S4, S4, S4,
#undef S4
};
static const int8_t LAYOUT[3][4] = {
    {PITCH, DECAY, RUMBLE, GROOVE}, {WEIGHT, GRIT, PUMP, TAIL}, {CLICK, SNAP, SEED, -1}};
static const char *const PAGES[3] = {"KICK", "BODY", "PUNCH"};

#define KICK_BASE_HZ 49.0f      /* about G1 at PITCH 0 */
#define PITCH_CEILING_HZ 6000.0f

static int16_t values[NPARAM];
#define LEVEL(i) (values[S_STEP + (i)] & 255)
static uint8_t voice;                    /* the keys edit: 0 kick, 1 rumble */
static volatile uint8_t step_now = 255;

/* coefficients, written by update() and read by the audio */
static struct {
    float base_hz, kick_decay, burst_decay, duck_release, pitch_drop, tick_drop, click_decay;
    float click_amt, tick_oct, snap_oct, cutoff_hz, cutoff_oct, rumble, grit, pump;
} k;
/* voice state, audio only */
static struct {
    float kick_phase, rumble_phase, kick_env, pitch_env, tick_env, click_env, burst_env, burst_target, duck;
    float last_noise, burst_cutoff_hz;
    dv_svf_t filter;
    dv_rng_t noise;
} v;

/* Groove figures from the Sismo plugin (beat accents repeated over the bar), or a seeded
 * figure after the Pyramidal Decode rumble loops. */
static void generate(void)
{
    static const uint8_t fixed[5][4] = {
        {255, 179, 217, 179},  /* Rolling 16th */
        {89, 140, 255, 204},   /* Offbeat Sync */
        {230, 38, 217, 255},   /* Gallop 3-4 */
        {128, 255, 153, 242},  /* Triplet Push */
        {102, 255, 191, 217},  /* Warehouse Tail */
    };
    int g = values[GROOVE];
    uint8_t groove[16];
    if (g < 5) {
        for (int i = 0; i < 16; i++) groove[i] = fixed[g][i & 3];
        goto write;
    }
    dv_rng_t rng = {(uint32_t)values[SEED] * 7919u * 2654435761u + 0x9E3779B9u};
    int cycle = (dv_rng_u32(&rng) & 3u) == 0u ? 4 : ((dv_rng_u32(&rng) & 1u) ? 8 : 16);
    uint8_t fig[16];
    for (int i = 0; i < cycle; i++) {
        uint32_t u = dv_rng_u32(&rng) & 0xFFFFu;
        if (i % 4 == 0) fig[i] = (uint8_t)(128u + u % 100u);            /* under the duck */
        else if ((u & 0xFFu) < 72u) fig[i] = (uint8_t)(8u + u % 24u);   /* hole */
        else fig[i] = (uint8_t)(115u + u % 140u);
    }
    for (int b = 0; b < cycle; b += 4) {   /* one strong off-beat per beat */
        int best = b + 1;
        for (int i = b + 2; i < b + 4 && i < cycle; i++)
            if (fig[i] > fig[best]) best = i;
        if (fig[best] < 217) fig[best] = 217;
    }
    for (int i = 0; i < 16; i++) groove[i] = fig[i % cycle];
write:                                   /* into the steps, the kicks kept */
    for (int i = 0; i < 16; i++) values[S_STEP + i] = (int16_t)((values[S_STEP + i] & KICK_BIT) | groove[i]);
}

static void update(void)
{
    float weight = (float)values[WEIGHT] * 0.01f;
    k.base_hz = KICK_BASE_HZ * dv_exp2((float)values[PITCH] / 12.0f);
    k.kick_decay = dv_settle_ms(60.0f + (float)values[DECAY] * 6.0f);
    k.burst_decay = dv_settle_ms(40.0f + (float)values[TAIL] * 5.0f);
    k.duck_release = dv_settle_ms(60.0f + (float)values[PUMP] * 3.0f);
    k.pitch_drop = dv_decay_ms(4.4f);
    k.tick_drop = dv_decay_ms(0.44f);
    k.click_decay = dv_decay_ms(0.66f);
    k.click_amt = (float)values[CLICK] * 0.01f;
    k.tick_oct = (float)values[CLICK] * 0.04f;          /* up to +4 oct for about 1 ms */
    k.snap_oct = 1.0f + (float)values[SNAP] * 0.04f;    /* +1 .. +5 oct, 50 = +3 */
    k.cutoff_hz = 50.0f * dv_exp2(weight * 3.8f);       /* about 50 Hz .. 700 Hz */
    k.cutoff_oct = 1.0f + weight * 1.95f;               /* opening per step accent */
    k.rumble = (float)values[RUMBLE] * 0.01f;
    k.grit = (float)values[GRIT] * (1.0f / 32.0f);
    k.pump = (float)values[PUMP] * 0.01f;
    int code = values[SEED] * 8 + values[GROOVE];   /* rewritten only when they change, not on a preset load */
    if (code != values[GEN]) {
        values[GEN] = (int16_t)code;
        generate();
    }
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    v.noise.s = 0x1234ABCDu;
    v.burst_cutoff_hz = 100.0f;
    for (int i = 0; i < 16; i += 4) values[S_STEP + i] = KICK_BIT;   /* four on the floor */
    update();
}

static void action(void)
{
    values[SEED] = (int16_t)((values[SEED] + 1) & 127);   /* SEQ: the next generated groove */
    values[GROOVE] = 5;
    update();
}

static void step(unsigned s, float step_len)
{
    const int accent = 0;
    (void)step_len;
    step_now = (uint8_t)(s & 15u);
    if (values[S_STEP + (s & 15u)] & KICK_BIT) {   /* the kick steps (every beat unless edited) */
        v.kick_phase = 0.25f;          /* top of the sine: the body starts on a hard edge */
        v.kick_env = accent ? 1.1f : 1.0f;
        v.pitch_env = 1.0f;
        v.tick_env = 1.0f;
        v.click_env = accent ? 1.0f : 0.79f;
    }
    float level = (float)LEVEL(s & 15u) * (1.0f / 255.0f);
    v.burst_target = level * k.rumble;
    v.burst_cutoff_hz = k.cutoff_hz * dv_exp2(level * k.cutoff_oct);
}

static void render(float *out, unsigned n)
{
    float inv_fs = 1.0f / (float)DV_FS;
    dv_svf_set(&v.filter, dv_clampf(v.burst_cutoff_hz, 30.0f, 5000.0f), 0.8f);
    for (unsigned i = 0; i < n; i++) {
        /* kick: sine with a fast pitch drop and an exponential decay */
        v.pitch_env *= k.pitch_drop;
        v.tick_env *= k.tick_drop;
        float hz = (v.pitch_env > 1e-4f || v.tick_env > 1e-4f)
            ? k.base_hz * dv_exp2(v.pitch_env * k.snap_oct + v.tick_env * k.tick_oct) : k.base_hz;
        if (hz > PITCH_CEILING_HZ) hz = PITCH_CEILING_HZ;
        v.kick_phase += hz * inv_fs;
        if (v.kick_phase >= 1.0f) v.kick_phase -= 1.0f;
        v.kick_env *= k.kick_decay;
        float kick = dv_sin(v.kick_phase) * v.kick_env;
        /* click: a short burst of high-passed noise on the attack */
        v.click_env *= k.click_decay;
        float noise = dv_rng_bipolar(&v.noise);
        float click = (noise - v.last_noise) * 0.5f * v.click_env * k.click_amt;
        v.last_noise = noise;
        kick = dv_softclip(kick * 1.5f + click);   /* a little drive */

        /* rumble: low sine burst through a moving low-pass, smoothed onset, saturated and ducked */
        v.rumble_phase += k.base_hz * inv_fs;
        if (v.rumble_phase >= 1.0f) v.rumble_phase -= 1.0f;
        v.burst_env += (v.burst_target - v.burst_env) * 0.025f;
        v.burst_target *= k.burst_decay;
        float r = dv_sin(v.rumble_phase) * v.burst_env;
        r += dv_rng_bipolar(&v.noise) * v.burst_env * (1.0f / 16.0f);   /* a touch of air */
        r = dv_svf_lp(&v.filter, r);
        r = dv_softclip(r + r * k.grit);
        v.duck = v.kick_env > v.duck ? v.kick_env : v.duck * k.duck_release;
        r *= dv_clampf(1.0f - dv_clampf(v.duck, 0.0f, 1.0f) * k.pump, 0.0f, 1.0f);

        out[i] = dv_softclip(kick + r);
    }
    v.filter.low = dv_ftz(v.filter.low);
    v.filter.band = dv_ftz(v.filter.band);
    v.kick_env = dv_ftz(v.kick_env);
    v.burst_env = dv_ftz(v.burst_env);
    v.burst_target = dv_ftz(v.burst_target);
}

/* the picture: a seismograph line across the screen, shaking with the rumble; the groove as sixteen
   spokes around a core, each as long as its step's rumble is strong (the kicks as dots on the inner
   ring); the step playing lights its spoke, and every kick swells the core and sends a shock ring out */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float kick = s < 16u ? dv_clampf(v.kick_env, 0.0f, 1.0f) : 0.0f;
    float rumble = s < 16u ? dv_clampf(v.burst_env * 1.6f, 0.0f, 1.0f) : 0.0f;
    float pos = s < 16u ? (float)s + dv_step_phase() : 0.0f, px = (float)x, py = cy;
    for (int i = 1; i <= 48; i++) {
        float f = (float)i / 48.0f, xx = (float)x + f * (float)w;
        float n = dv_hash((uint32_t)i, (uint32_t)(t * 24.0f)) - 0.5f;
        float yy = cy + n * rumble * 70.0f * dv_sin(f * 0.5f) + dv_sin(f * 3.0f + t * 0.2f) * 1.5f;
        dv_line_glow(fb, px, py, xx, yy, 1.2f, DV_C_DEEP, 0.35f + rumble * 0.5f);
        px = xx; py = yy;
    }
    for (int i = 0; i < 16; i++) {
        float a = (float)i / 16.0f, sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        float behind = pos - (float)i;
        if (behind < 0.0f) behind += 16.0f;
        float trail = s < 16u && behind < 3.0f ? 1.0f - behind / 3.0f : 0.0f;
        float r0 = 27.0f, r1 = r0 + 5.0f + (float)LEVEL(i) * (28.0f / 255.0f) + trail * 6.0f;
        uint16_t c = dv_mix565(LEVEL(i) > 200 ? DV_C_LIME : DV_C_DEEP, DV_C_TEXT, trail);
        dv_line(fb, cx + r0 * sa, cy - r0 * ca, cx + r1 * sa, cy - r1 * ca, 3.0f, c);
        if (trail > 0.05f) dv_glow(fb, cx + r1 * sa, cy - r1 * ca, 10.0f, DV_C_LIME, trail * 0.9f);
        if (values[S_STEP + i] & KICK_BIT)
            dv_disc(fb, cx + 20.0f * sa, cy - 20.0f * ca, 2.0f, trail > 0.5f ? DV_C_TEXT : DV_C_LIME);
    }
    if (kick > 0.03f)
        dv_arc(fb, cx, cy, 22.0f + (1.0f - kick) * 44.0f, 2.0f, 0.0f, 1.0f, dv_mix565(DV_C_BASE, DV_C_LIME, kick));
    dv_glow(fb, cx, cy, 14.0f + kick * 18.0f, DV_C_LIME, 0.25f + kick * 0.9f);
    dv_disc(fb, cx, cy, 5.0f + kick * 5.0f, dv_mix565(DV_C_DEEP, DV_C_TEXT, kick));
}

static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t BLACK[3] = {1, 3, 5};

static void key(int note)
{
    if (note < 0) return;
    for (int i = 0; i < 16; i++) {
        if (WHITE[i] != note) continue;
        int16_t *st = &values[S_STEP + i];
        if (voice == 0) *st = (int16_t)(*st ^ KICK_BIT);
        else *st = (int16_t)((*st & KICK_BIT) | ((*st & 255) > 40 ? HOLE : STRONG));
    }
    if (BLACK[0] == note) voice = 0;
    if (BLACK[1] == note) voice = 1;
    if (BLACK[2] == note)
        for (int i = 0; i < 16; i++)
            values[S_STEP + i] = (int16_t)(voice == 0 ? values[S_STEP + i] & 255 : (values[S_STEP + i] & KICK_BIT) | HOLE);
}

static uint32_t leds(void)
{
    uint32_t on = 1u << BLACK[voice];
    int now = dv_is_playing() ? step_now : -1;
    for (int i = 0; i < 16; i++) {
        int set = voice == 0 ? (values[S_STEP + i] & KICK_BIT) != 0 : LEVEL(i) > 40;
        if (set != (now == i)) on |= 1u << WHITE[i];
    }
    return on;
}

const dv_machine_t DV_SISMO_BOX = {
    "SISMO BOX", "SISMO", 3, NPARAM, 3, PARAMS, PAGES, LAYOUT, values, init, update, 0, step, render, action, key, visual, leds, 0,
};
