/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Fabrica: experimental techno from three Turing-machine lanes. Each lane is a 16-bit loop of LENGTH
 * steps that turns once per its own division; when a step comes round, LOCK decides whether its bit is
 * kept (full LOCK: the loop repeats for ever) or redrawn (DENSITY: how likely a redrawn bit is a hit),
 * so a pattern holds, drifts or melts. A set bit plays its voice; the next bits pick the pitch.
 *   METAL  an inharmonic FM hit (bells, rails, struck sheet)
 *   BREAK  noise through a band-pass the loop retunes: broken hats, ghost snares
 *   DRONE  a saw through a screaming low-pass, gliding between the loop's notes
 * DIV sets each lane's speed (1/16, 1/8, 1/4 or 3/16): odd LENGTHs and different DIVs drift against
 * the bar, and a DRONE at 1/4 under METAL at 1/16 gives the half-time pull of downtempo and drum and
 * bass over the techno grid. No kick, no sub. SEQ (REGEN) redraws every loop from scratch; a key held
 * freezes them all (LOCK 100) while it is down, and moves the root. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NLANE 3
enum { M_LOCK, M_DENS, M_LEN, M_DIV, B_LOCK, B_DENS, B_LEN, B_DIV, D_LOCK, D_DENS, D_LEN, D_DIV,
       M_TONE, B_TONE, D_RESO, ROOT, M_DECAY, B_DECAY, D_DECAY, D_GLIDE, L_M, L_B, L_D, NPARAM };
static const char *const DIVS[4] = {"1/16", "1/8", "1/4", "3/16"};
#define LANE(L, LEN, DIV) {"LOCK", 0, 100, L, 0}, {"DENSITY", 0, 100, 50, 0}, {"LENGTH", 2, 16, LEN, 0}, {"DIV", 0, 3, DIV, DIVS}
static const dv_param_t PARAMS[NPARAM] = {
    LANE(80, 16, 0), LANE(65, 7, 0), LANE(90, 5, 2),
    {"TONE", 0, 100, 55, 0},   {"TONE", 0, 100, 60, 0},  {"RESO", 0, 100, 70, 0},  {"ROOT", -12, 12, 0, 0},
    {"DECAY", 0, 100, 30, 0},  {"DECAY", 0, 100, 20, 0}, {"DECAY", 0, 100, 60, 0}, {"GLIDE", 0, 100, 40, 0},
    {"METAL", 0, 100, 70, 0},  {"BREAK", 0, 100, 60, 0}, {"DRONE", 0, 100, 65, 0},
};
static const int8_t LAYOUT[6][4] = {
    {M_LOCK, M_DENS, M_LEN, M_DIV}, {B_LOCK, B_DENS, B_LEN, B_DIV}, {D_LOCK, D_DENS, D_LEN, D_DIV},
    {M_TONE, B_TONE, D_RESO, ROOT}, {M_DECAY, B_DECAY, D_DECAY, D_GLIDE}, {L_M, L_B, L_D, -1}};
static const char *const PAGES[6] = {"METAL", "BREAK", "DRONE", "TONE", "DECAY", "LEVELS"};
static const int8_t SCALE[8] = {0, 1, 3, 5, 7, 8, 10, 12};     /* phrygian, dark */

static int16_t values[NPARAM];
static volatile uint16_t reg[NLANE];
static volatile uint8_t pos[NLANE], hit[NLANE], freeze, regen = 1;
static uint8_t sixteenths;
static volatile int8_t root_key;
static dv_rng_t rng = {0xFAB51CA5u};
static struct { float m_decay, b_decay, d_decay, glide, m_index, b_q, d_res, level[NLANE]; } k;
static struct {
    float att[NLANE], peak[NLANE];               /* each hit rises over ~1 ms from where its voice is: no click */
    float m_car, m_mod, m_env, m_hz, m_ratio;
    float b_env, b_hz;
    dv_svf_t b_filter;
    float d_phase, d_hz, d_target, d_env;
    dv_svf2_t d_filter;
} v;

static void update(void)
{
    k.m_decay = dv_settle_ms(30.0f * dv_exp2((float)values[M_DECAY] * 0.04f));    /* 30 ms .. 480 ms */
    k.b_decay = dv_settle_ms(15.0f * dv_exp2((float)values[B_DECAY] * 0.04f));
    k.d_decay = dv_settle_ms(80.0f * dv_exp2((float)values[D_DECAY] * 0.045f));   /* 80 ms .. 1.8 s */
    k.glide = 1.0f - dv_decay_ms(1.0f + (float)values[D_GLIDE] * 2.0f);
    k.m_index = 0.3f + (float)values[M_TONE] * 0.05f;
    k.b_q = 0.6f - (float)values[B_TONE] * 0.0055f;
    k.d_res = (float)values[D_RESO] * 1.2f;
    for (int i = 0; i < NLANE; i++) { float l = (float)values[L_M + i] * 0.01f; k.level[i] = l * l; }
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    update();
}

static void reset(void) { sixteenths = 0; for (int i = 0; i < NLANE; i++) pos[i] = 0; }
static void action(void) { regen = 1; }
static void key(int note)
{
    freeze = note >= 0;
    if (note >= 0) root_key = (int8_t)(note % 12);
}

static void lane_step(int l)
{
    int len = values[M_LEN + 4 * l], lock = freeze ? 100 : values[M_LOCK + 4 * l];
    uint16_t r = reg[l];
    uint16_t bit = (uint16_t)((r >> (len - 1)) & 1u);             /* the bit coming round */
    if ((int)(dv_rng_u32(&rng) % 100u) >= lock)
        bit = (uint16_t)((int)(dv_rng_u32(&rng) % 100u) < values[M_DENS + 4 * l]);
    r = (uint16_t)(((r << 1) | bit) & ((1u << len) - 1u));
    reg[l] = r;
    pos[l] = (uint8_t)((pos[l] + 1u) % (unsigned)len);
    if (!(r & 1u)) return;
    hit[l] = 8;
    int semis = SCALE[(r >> 1) & 7u] + values[ROOT] + root_key;
    if (l == 0) {                                  /* METAL: high, inharmonic; the loop picks the ratio too */
        static const float ratios[4] = {1.41f, 2.76f, 3.53f, 5.19f};
        v.m_hz = 261.63f * 2.0f * dv_exp2((float)semis * (1.0f / 12.0f));
        v.m_ratio = ratios[(r >> 4) & 3u];
        v.peak[0] = 0.9f; v.att[0] = 44.0f;      /* the phases run on: no restart */
    } else if (l == 1) {                           /* BREAK: the band moves with the loop */
        v.b_hz = 500.0f * dv_exp2((float)((r >> 1) & 15u) * 0.22f + (float)values[B_TONE] * 0.012f);
        v.peak[1] = 1.0f; v.att[1] = 22.0f;
    } else {                                       /* DRONE: two octaves down, gliding */
        v.d_target = 65.41f * dv_exp2((float)semis * (1.0f / 12.0f));
        v.peak[2] = 0.8f; v.att[2] = 132.0f;
    }
}

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    static const uint8_t every[4] = {1, 2, 4, 3};
    sixteenths = (uint8_t)(dv_song_step() % 48u);      /* from the song position (dv_song_step), never counted here: always on the bar */
    if (regen) {
        regen = 0;
        for (int l = 0; l < NLANE; l++) {
            uint16_t r = 0;
            for (int b = 0; b < 16; b++)
                if ((int)(dv_rng_u32(&rng) % 100u) < values[M_DENS + 4 * l]) r |= (uint16_t)(1u << b);
            reg[l] = r;
        }
    }
    for (int l = 0; l < NLANE; l++) {
        if (hit[l]) hit[l]--;
        if (sixteenths % every[values[M_DIV + 4 * l]] == 0u) lane_step(l);
    }
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    dv_svf_set(&v.b_filter, v.b_hz > 40.0f ? v.b_hz : 40.0f, k.b_q < 0.05f ? 0.05f : k.b_q);
    for (unsigned i = 0; i < n; i++) {
        float *env[NLANE] = {&v.m_env, &v.b_env, &v.d_env};
        const float decay[NLANE] = {k.m_decay, k.b_decay, k.d_decay};
        for (int l = 0; l < NLANE; l++) {
            if (v.att[l] > 0.0f) { *env[l] += (v.peak[l] - *env[l]) / v.att[l]; v.att[l] -= 1.0f; }
            else *env[l] *= decay[l];
        }
        /* METAL */
        v.m_mod += v.m_hz * v.m_ratio * inv; if (v.m_mod >= 1.0f) v.m_mod -= 1.0f;
        v.m_car += v.m_hz * inv; if (v.m_car >= 1.0f) v.m_car -= 1.0f;
        float metal = dv_sin(v.m_car + dv_sin(v.m_mod) * k.m_index * v.m_env * 0.4f) * v.m_env;
        /* BREAK */
        dv_svf_lp(&v.b_filter, dv_rng_bipolar(&rng) * v.b_env);
        float brk = v.b_filter.band * 1.5f;
        /* DRONE */
        v.d_hz += (v.d_target - v.d_hz) * k.glide;
        float dinc = v.d_hz * inv;
        v.d_phase += dinc; if (v.d_phase >= 1.0f) v.d_phase -= 1.0f;
        dv_svf2_set(&v.d_filter, v.d_hz * (2.0f + 14.0f * v.d_env), k.d_res);
        float drone = dv_softclip(dv_svf2_lp(&v.d_filter, dv_saw_blep(v.d_phase, dinc)) * 1.6f) * v.d_env;
        out[i] = dv_softclip((metal * k.level[0] + brk * k.level[1] + drone * k.level[2]) * 1.8f);
    }
}

/* the picture: the three loops as rings of bits turning in the dark, METAL outside (cyan), BREAK
   (amber), DRONE inside (lime): each ring has as many cells as its loop is long, a set bit lit, and
   it turns one cell each time its lane steps; a hit flashes the ring. FREEZE: the rings lock, white. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    const uint16_t col[NLANE] = {DV_C_K2, DV_C_K4, DV_C_LIME};
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f;
    for (int l = 0; l < NLANE; l++) {
        int len = values[M_LEN + 4 * l];
        float r = 60.0f - (float)l * 17.0f, turn = (float)pos[l] / (float)len, flash = hit[l] > 5 ? (float)(hit[l] - 5) * 0.33f : 0.0f;
        uint16_t r16 = reg[l];
        for (int b = 0; b < len; b++) {
            int on = (r16 >> (len - 1 - b)) & 1;
            float a0 = (float)b / (float)len - turn, a1 = a0 + 0.8f / (float)len;
            if (a0 < 0.0f) { a0 += 1.0f; a1 += 1.0f; }
            uint16_t c = on ? dv_mix565(col[l], DV_C_TEXT, freeze ? 0.8f : flash) : DV_C_PANEL;
            dv_arc(fb, cx, cy, r, on ? 7.0f : 3.0f, a0, a1, c);
        }
        if (flash > 0.05f) dv_glow(fb, cx + r * dv_sin(0.0f), cy - r, 16.0f, col[l], flash * 1.4f);   /* the head */
        dv_disc(fb, cx, cy - r, 1.5f, DV_C_TEXT);
    }
    dv_glow(fb, cx, cy, 16.0f, freeze ? DV_C_TEXT : DV_C_LIME, freeze ? 0.6f : 0.15f);
}

const dv_machine_t DV_FABRICA = {
    "FABRICA", "FABRIC", 12, NPARAM, 6, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, 0,
};
