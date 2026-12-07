/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Perc Box: the top of the groove in one track. Three voices, each on its own Euclidean
 * pattern (HITS spread over the 16 steps, turned by ROTATE):
 *   Hat   metallic squares and noise through a high-pass; off-beat hits ring longer (OPEN)
 *   Clap  three quick noise bursts and a tail through a band-pass
 *   Perc  a two-operator FM hit with a short pitch drop: toms, rims, bells
 * ACCENT sets how much the off-beats stand out. A new machine, built on the Hat Box idea
 * from Drelvarom.
 * The keyboard is the step editor on every page, as on Breaks: the sixteen white keys (F3 .. G5) are
 * the sixteen steps and switch the chosen voice there; the first black keys choose HAT, CLAP or PERC,
 * the fourth CLEARs that voice. The keys light the voice's steps, the step playing blinks through.
 * HITS and ROTATE still write a voice's Euclidean pattern when they are turned (over its edits); the
 * steps are parameters, so presets keep them. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum {
    H_HITS, H_ROT, H_DECAY, H_OPEN, C_HITS, C_ROT, C_DECAY, C_TONE, P_HITS, P_ROT, P_PITCH, P_DECAY,
    H_TONE, P_FM, P_RATIO, ACCENT, L_HAT, L_CLAP, L_PERC,
    GEN,                            /* the HITS and ROTATE the steps were written from, 3 voices x 5 bits each */
    S_STEP, NPARAM = S_STEP + 16    /* the steps: bit 0 hat, 1 clap, 2 perc */
};
static const char *const RATIOS[4] = {"1.41", "2.00", "2.76", "3.50"};
static const float RATIO[4] = {1.41f, 2.0f, 2.76f, 3.5f};
static const dv_param_t PARAMS[NPARAM] = {
    {"HITS", 0, 16, 4, 0},   {"ROTATE", 0, 15, 2, 0}, {"DECAY", 0, 100, 22, 0},  {"OPEN", 0, 100, 75, 0},
    {"HITS", 0, 16, 1, 0},   {"ROTATE", 0, 15, 12, 0}, {"DECAY", 0, 100, 40, 0}, {"TONE", 0, 100, 50, 0},
    {"HITS", 0, 16, 5, 0},   {"ROTATE", 0, 15, 3, 0}, {"PITCH", -12, 24, 5, 0},  {"DECAY", 0, 100, 22, 0},
    {"HAT TON", 0, 100, 72, 0}, {"FM", 0, 100, 58, 0}, {"RATIO", 0, 3, 2, RATIOS}, {"ACCENT", 0, 100, 50, 0},
    {"HAT", 0, 100, 75, 0},  {"CLAP", 0, 100, 45, 0}, {"PERC", 0, 100, 60, 0},
    {"GEN", -1, 32767, -1, 0},
#define S4 {"STEP", 0, 7, 0, 0}, {"STEP", 0, 7, 0, 0}, {"STEP", 0, 7, 0, 0}, {"STEP", 0, 7, 0, 0}
    S4, S4, S4, S4,
#undef S4
};
static const int8_t LAYOUT[5][4] = {
    {H_HITS, H_ROT, H_DECAY, H_OPEN}, {C_HITS, C_ROT, C_DECAY, C_TONE}, {P_HITS, P_ROT, P_PITCH, P_DECAY},
    {H_TONE, P_FM, P_RATIO, ACCENT},  {L_HAT, L_CLAP, L_PERC, -1}};
static const char *const PAGES[5] = {"HAT", "CLAP", "PERC", "SHAPE", "LEVELS"};

static int16_t values[NPARAM];
static uint8_t voice;                            /* the voice the keys edit: 0 hat, 1 clap, 2 perc */
static volatile uint8_t step_now = 255;
static struct {
    float hat_closed, hat_open, clap_tail, clap_hz, perc_hz, perc_decay, fm, accent, level[3];
} k;
static struct {
    uint32_t square[4];
    float hat_env, hat_decay, hat_gain;
    float clap_t, clap_env, clap_gain, perc_env, perc_target, perc_mod, perc_drop, perc_gain, carrier, modulator;
    dv_svf2_t hat_hp;
    dv_svf_t clap_filter;
    dv_rng_t noise;
} v;

/* Euclidean rhythm: `hits` spread as evenly as 16 steps allow, turned by `rotate` */
static int hit_on(int hits, int rotate, unsigned s16)
{
    return hits > 0 && ((s16 + 16u - (unsigned)rotate) * (unsigned)hits) % 16u < (unsigned)hits;
}

/* a voice's Euclidean pattern written into the steps whenever its HITS or ROTATE differ from what the
   steps were written from (GEN): turning them rewrites that voice, loading a preset does not */
static int16_t seen_hits[3] = {-1, -1, -1}, seen_rots[3] = {-1, -1, -1};
static void write_euclid(void)
{
    static const uint8_t hits[3] = {H_HITS, C_HITS, P_HITS}, rots[3] = {H_ROT, C_ROT, P_ROT};
    uint32_t h = (uint32_t)(values[H_HITS] * 17 + values[H_ROT]);
    h = h * 131u + (uint32_t)(values[C_HITS] * 17 + values[C_ROT]) * 37u;
    h = h * 73u + (uint32_t)(values[P_HITS] * 17 + values[P_ROT]);
    int16_t next = (int16_t)(h & 0x7FFFu);
    int gen_diff = values[GEN] != next;
    for (int r = 0; r < 3; r++) {
        int changed = (seen_hits[r] >= 0) ? (values[hits[r]] != seen_hits[r] || values[rots[r]] != seen_rots[r]) : gen_diff;
        seen_hits[r] = values[hits[r]];
        seen_rots[r] = values[rots[r]];
        if (!changed) continue;
        for (int i = 0; i < 16; i++) {
            int on = hit_on(values[hits[r]], values[rots[r]], (unsigned)i);
            values[S_STEP + i] = (int16_t)((values[S_STEP + i] & ~(1 << r)) | (on << r));
        }
    }
    values[GEN] = next;
}

static void update(void)
{
    write_euclid();
    k.hat_closed = dv_settle_ms(15.0f + (float)values[H_DECAY] * 1.2f);
    k.hat_open = dv_settle_ms((15.0f + (float)values[H_DECAY] * 1.2f) * (1.0f + (float)values[H_OPEN] * 0.09f));
    dv_svf2_set(&v.hat_hp, 3000.0f * dv_exp2((float)values[H_TONE] * 0.0174f), 25.0f);
    k.clap_tail = dv_settle_ms(60.0f + (float)values[C_DECAY] * 3.4f);
    k.clap_hz = 900.0f * dv_exp2((float)values[C_TONE] * 0.0142f);            /* 900 Hz .. 2.4 kHz */
    k.perc_hz = 150.0f * dv_exp2((float)values[P_PITCH] / 12.0f);
    k.perc_decay = dv_settle_ms(40.0f + (float)values[P_DECAY] * 5.6f);
    k.fm = (float)values[P_FM] * 0.04f / 6.2831853f;                          /* index up to 4, in turns */
    k.accent = (float)values[ACCENT] * 0.006f;
    for (int i = 0; i < 3; i++) k.level[i] = (float)values[L_HAT + i] * 0.01f;
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    for (int r = 0; r < 3; r++) seen_hits[r] = seen_rots[r] = -1;
    v.noise.s = 0xB5297A4Du;
    v.clap_t = 1.0e6f;
    update();
}

static void step(unsigned s16, float step_len)
{
    (void)step_len;
    int off_beat = (s16 & 3u) == 2u;
    float strong = 1.0f, weak = 1.0f - k.accent;
    uint8_t s = (uint8_t)values[S_STEP + (s16 & 15u)];
    step_now = (uint8_t)(s16 & 15u);
    if (s & 1u) {
        v.hat_env = 1.0f;
        v.hat_decay = off_beat ? k.hat_open : k.hat_closed;
        v.hat_gain = off_beat ? strong : weak;
    }
    if (s & 2u) {
        v.clap_t = 0.0f;
        v.clap_gain = (s16 & 3u) == 0u ? strong : weak;
    }
    if (s & 4u) {
        v.perc_target = v.perc_mod = v.perc_drop = 1.0f;
        v.perc_gain = (s16 & 1u) ? weak : strong;
    }
}

static void render(float *out, unsigned n)
{
    /* inharmonic squares, the classic metal recipe */
    static const uint32_t SQUARE_INC[4] = {
        (uint32_t)(3155.0 * 4294967296.0 / DV_FS), (uint32_t)(4217.0 * 4294967296.0 / DV_FS),
        (uint32_t)(5328.0 * 4294967296.0 / DV_FS), (uint32_t)(6861.0 * 4294967296.0 / DV_FS)};
    const float ms = 1000.0f / (float)DV_FS, inv_fs = 1.0f / (float)DV_FS;
    float p_ratio = RATIO[values[P_RATIO]], burst = 0.0f;
    dv_svf_set(&v.clap_filter, k.clap_hz, 0.55f);
    for (unsigned i = 0; i < n; i++) {
        float noise = dv_rng_bipolar(&v.noise);

        /* hat */
        float metal = 0.0f;
        for (int o = 0; o < 4; o++) metal += (v.square[o] += SQUARE_INC[o]) < 0x80000000u ? 0.25f : -0.25f;
        float high = dv_svf2_hp(&v.hat_hp, metal * 0.6f + noise * 0.5f);
        v.hat_env *= v.hat_decay;
        float hat = high * v.hat_env * v.hat_gain;

        /* clap: bursts at 0, 10 and 20 ms, then the tail */
        if (v.clap_t < 30.0f) {
            if ((i & 3u) == 0u || i == 0u) {
                float t = v.clap_t;
                while (t >= 10.0f) t -= 10.0f;
                burst = dv_exp2(-t * 0.48f);
            }
            v.clap_env = 0.8f;
            v.clap_t += ms;
        } else {
            v.clap_env *= k.clap_tail;
            burst = v.clap_env;
            if (v.clap_t < 2500.0f) v.clap_t += ms;
        }
        dv_svf_lp(&v.clap_filter, noise);
        float clap = v.clap_t < 2000.0f ? v.clap_filter.band * burst * v.clap_gain * 1.6f : 0.0f;

        /* perc: FM with smooth 1 ms attack, index and pitch falling fast */
        v.perc_env += (v.perc_target - v.perc_env) * 0.05f;
        v.perc_target *= k.perc_decay;
        v.perc_mod *= 0.99925f;                                            /* about 30 ms */
        v.perc_drop *= 0.99717f;                                           /* about 8 ms */
        float hz = k.perc_hz * (1.0f + 0.41f * v.perc_drop);
        v.carrier += hz * inv_fs;
        v.modulator += hz * p_ratio * inv_fs;
        if (v.carrier >= 1.0f) v.carrier -= 1.0f;
        if (v.modulator >= 1.0f) v.modulator -= 1.0f;
        float perc = dv_sin(v.carrier + k.fm * v.perc_mod * dv_sin(v.modulator) + 1.0f) * v.perc_env * v.perc_gain;

        out[i] = dv_softclip(hat * k.level[0] + clap * k.level[1] + perc * k.level[2] * 0.9f);
    }
    v.hat_env = dv_ftz(v.hat_env);
    v.clap_env = dv_ftz(v.clap_env);
    v.perc_env = dv_ftz(v.perc_env);
    v.perc_target = dv_ftz(v.perc_target);
}

/* the picture: the three Euclidean rings, HAT outside (cyan), CLAP (violet), PERC inside (amber); a dot
   per step, the steps a voice plays bright; a hand sweeps round with the bar, and each hit flashes its
   dot white and lights its ring. The ring the keys edit is drawn whole. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    static const float radius[3] = {62.0f, 46.0f, 30.0f};
    const uint16_t col[3] = {DV_C_K2, DV_C_K3, DV_C_K4};
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f;
    float pos = s16 < 16u ? (float)s16 + dv_step_phase() : -9.0f;
    float env[3] = {v.hat_env, v.clap_env, v.perc_env};
    for (int r = 0; r < 3; r++) {
        float e = s16 < 16u ? dv_clampf(env[r] * 1.3f, 0.0f, 1.0f) : 0.0f;
        dv_arc(fb, cx, cy, radius[r], r == voice ? 1.5f : 1.0f, 0.0f, 1.0f, dv_mix565(DV_C_PANEL, col[r], r == voice ? 0.6f : 0.2f + e * 0.5f));
        for (int i = 0; i < 16; i++) {
            float a = (float)i / 16.0f, px = cx + radius[r] * dv_sin(a), py = cy - radius[r] * dv_sin(a + 0.25f);
            int on = (values[S_STEP + i] >> r) & 1;
            float behind = pos - (float)i;
            if (behind < 0.0f) behind += 16.0f;
            float flash = s16 < 16u && on && behind < 1.5f ? 1.0f - behind / 1.5f : 0.0f;
            if (on) {
                if (flash > 0.05f) dv_glow(fb, px, py, 12.0f, col[r], flash);
                dv_disc(fb, px, py, 3.2f, dv_mix565(col[r], DV_C_TEXT, flash));
            } else {
                dv_disc(fb, px, py, 1.2f, DV_C_LINE);
            }
        }
    }
    if (s16 < 16u) {
        float a = pos / 16.0f, sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        dv_line_glow(fb, cx, cy, cx + 68.0f * sa, cy - 68.0f * ca, 1.5f, DV_C_TEXT, 0.35f);
        for (int k = 1; k <= 4; k++) {                     /* a fading wake behind the hand */
            float b = a - (float)k * 0.012f, sb = dv_sin(b), cb = dv_sin(b + 0.25f);
            dv_line_glow(fb, cx + 16.0f * sb, cy - 16.0f * cb, cx + 68.0f * sb, cy - 68.0f * cb, 1.5f, DV_C_LIME, 0.25f - (float)k * 0.05f);
        }
    }
    dv_disc(fb, cx, cy, 3.0f, DV_C_DIM);
}

static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t BLACK[4] = {1, 3, 5, 8};

static void key(int note)
{
    if (note < 0) return;
    for (int i = 0; i < 16; i++)
        if (WHITE[i] == note) values[S_STEP + i] = (int16_t)(values[S_STEP + i] ^ (1 << voice));
    for (int i = 0; i < 3; i++)
        if (BLACK[i] == note) voice = (uint8_t)i;
    if (BLACK[3] == note)
        for (int i = 0; i < 16; i++) values[S_STEP + i] = (int16_t)(values[S_STEP + i] & ~(1 << voice));
}

static uint32_t leds(void)
{
    uint32_t on = 1u << BLACK[voice];
    int now = dv_is_playing() ? step_now : -1;
    for (int i = 0; i < 16; i++)
        if ((((values[S_STEP + i] >> voice) & 1) != 0) != (now == i)) on |= 1u << WHITE[i];
    return on;
}

const dv_machine_t DV_PERC_BOX = {
    "PERC BOX", "PERC", 6, NPARAM, 5, PARAMS, PAGES, LAYOUT, values, init, update, 0, step, render, 0, key, visual, leds, 0,
};
