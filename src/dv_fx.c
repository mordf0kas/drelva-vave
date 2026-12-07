/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The master section: a tempo-synced dub delay and a small reverb fed by the track sends,
 * then on the whole mix a modulation effect (chorus, flanger or phaser), CORPUS (a tuned
 * resonator that makes the mix ring like a struck bar), GLUE (a bus compressor whose release
 * can wander, after Axiom's chaos compressor), a one-knob filter and a drive. PUMP ducks every
 * track except the one holding Sismo Box on each beat, the sidechain of a techno mix. It shows
 * up as a seventh "machine" (ARP button) so its pages and knobs work like any track's. Only the
 * stereo mix passes through here; the per-track outputs stay dry.
 *
 * MOD, CORPUS and GLUE are skipped while their MIX is 0, so a mix without them is the same, to
 * the bit, as before they existed.
 *
 * Memory: the delay line is 128 KB (16-bit), the reverb about 52 KB, the modulation line 16 KB
 * (float). */
#include "dv.h"
#include "dv_dsp.h"
#include "dv_gfx.h"
#include "dv_mod.h"

/* new parameters go at the end: presets store the values in this order */
enum { D_TIME, D_FEEDBACK, D_TONE, D_RETURN, R_SIZE, R_DAMP, R_RETURN, O_FILTER, O_DRIVE, O_PUMP,
       M_TYPE, M_RATE, M_DEPTH, M_MIX, C_NOTE, C_DECAY, C_BRIGHT, C_MIX, G_AMOUNT, G_RELEASE, G_CHAOS, G_MIX,
       LFO1 /* SHAPE, RATE, DEPTH, TARGET for LFO 1..4 (dv_mod.c) */, LFO_EVOLVE = LFO1 + 16, LFO_SEED,
       NPARAM };
static const char *const TIMES[6] = {"1/16", "1/8", "3/16", "1/4", "3/8", "1/2"};
static const char *const MOD_TYPES[3] = {"CHORUS", "FLANGE", "PHASER"};
static const char *const NOTES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const SHAPES[DV_MOD_SHAPES] = {"SINE", "TRI", "SAW", "SQUARE", "S&H", "DRUNK"};
static const char *const RATES[DV_MOD_RATES] = {"1/16", "1/8", "1/4", "1/2", "1 BAR", "2 BAR", "4 BAR", "8 BAR", "16 BAR", "32 BAR"};
#define TARGETS_MAX 320
#define LFO_PARAMS(N) {"SHAPE", 0, DV_MOD_SHAPES - 1, 0, SHAPES}, {"RATE", 0, DV_MOD_RATES - 1, 4, RATES}, \
                      {"DEPTH", 0, 100, 40, 0}, {"TARGET", 0, 0, 0, 0}
static dv_param_t PARAMS[NPARAM] = {   /* (TARGET's range follows the tracks: dv_fx_mod_target_max) */
    {"TIME", 0, 5, 2, TIMES},  {"FEEDBK", 0, 100, 48, 0}, {"TONE", 0, 100, 45, 0}, {"RETURN", 0, 100, 70, 0},
    {"SIZE", 0, 100, 68, 0},   {"DAMP", 0, 100, 50, 0},   {"RETURN", 0, 100, 60, 0},
    {"FILTER", -100, 100, 0, 0}, {"DRIVE", 0, 100, 0, 0}, {"PUMP", 0, 100, 35, 0},
    {"TYPE", 0, 2, 0, MOD_TYPES}, {"RATE", 0, 100, 30, 0}, {"DEPTH", 0, 100, 50, 0}, {"RETURN", 0, 100, 70, 0},
    {"NOTE", 0, 11, 9, NOTES},  {"DECAY", 0, 100, 55, 0}, {"BRIGHT", 0, 100, 40, 0}, {"MIX", 0, 100, 0, 0},
    {"AMOUNT", 0, 100, 40, 0},  {"REL", 0, 100, 35, 0},    {"CHAOS", 0, 100, 0, 0}, {"MIX", 0, 100, 0, 0},
    LFO_PARAMS(0), LFO_PARAMS(1), LFO_PARAMS(2), LFO_PARAMS(3),
    {"EVOLVE", 0, 100, 0, 0}, {"SEED", 0, 127, 1, 0},
};
#define NPAGE 11
#define PAGE_LFO1 6
static const int8_t LAYOUT[NPAGE][4] = {
    {D_TIME, D_FEEDBACK, D_TONE, D_RETURN}, {R_SIZE, R_DAMP, R_RETURN, -1}, {M_TYPE, M_RATE, M_DEPTH, M_MIX},
    {C_NOTE, C_DECAY, C_BRIGHT, C_MIX},     {O_FILTER, O_DRIVE, O_PUMP, -1}, {G_AMOUNT, G_RELEASE, G_CHAOS, G_MIX},
    {LFO1, LFO1 + 1, LFO1 + 2, LFO1 + 3}, {LFO1 + 4, LFO1 + 5, LFO1 + 6, LFO1 + 7},
    {LFO1 + 8, LFO1 + 9, LFO1 + 10, LFO1 + 11}, {LFO1 + 12, LFO1 + 13, LFO1 + 14, LFO1 + 15},
    {LFO_EVOLVE, LFO_SEED, -1, -1}};
static const char *const PAGES[NPAGE] = {"DELAY", "REVERB", "MOD", "CORPUS", "OUTPUT", "GLUE", "LFO 1", "LFO 2", "LFO 3", "LFO 4", "EVOLVE"};
static int16_t values[NPARAM];

int16_t *dv_fx_mod_values(void) { return &values[LFO1]; }
int dv_fx_lfo_of_page(unsigned page) { return page >= PAGE_LFO1 && page < PAGE_LFO1 + 4u ? (int)(page - PAGE_LFO1) : -1; }

void dv_fx_mod_target_max(unsigned lfo, int max)
{
    PARAMS[LFO1 + lfo * 4u + 3u].max = (int16_t)(max > TARGETS_MAX ? TARGETS_MAX : max);
}

/* The delay, reverb and modulation lines (about 196 KB) do not fit in the device's static RAM,
   so the platform hands over one block with dv_fx_attach() before audio starts. Until then the
   master section passes the dry mix through. */
#define DELAY_LEN 65536u
static int16_t *delay_line;
static uint32_t delay_pos;
static float delay_lp, delay_hp;

#define NCOMB 4
static const uint16_t COMB_LEN[NCOMB] = {1116, 1188, 1277, 1356}, AP_LEN[2] = {556, 441};
#define STEREO_SPREAD 23u
#define COMB_MAX (1356u + STEREO_SPREAD)
#define AP_MAX (556u + STEREO_SPREAD)
static float (*comb_buf)[NCOMB][COMB_MAX], (*ap_buf)[2][AP_MAX];
static float comb_lp[2][NCOMB];
static uint16_t comb_at[2][NCOMB], ap_at[2][2];
static dv_dcblock_t rv_dc[2];
static float delay_now;

/* MOD: chorus and flanger read a swept tap of this line; the phaser is four all-passes */
#define MOD_LEN 2048u
static float (*mod_line)[MOD_LEN];
static uint32_t mod_pos;
static float mod_phase, mod_fb[2], ap_x[2][4], ap_y[2][4];

/* CORPUS: four modes per side at the ratios of a struck bar */
#define NMODE 4
static const float MODE_RATIO[NMODE] = {1.0f, 2.756f, 5.404f, 8.933f};
static dv_svf_t modes[2][NMODE];
static float mode_in[NMODE], mode_out[NMODE];

/* GLUE */
static float glue_env, glue_chaos = 0.5f, glue_release;
static unsigned glue_tick;
static float glue_gr_db;                       /* for the picture */

static dv_svf2_t out_filter[2];
static dv_svf2_t sweep_filter[2];                /* ENV held (dv_fx_sweep): a high-pass after the FILTER */
static float sweep;
void dv_fx_sweep(float amount) { sweep = amount < 0.0f ? 0.0f : amount > 1.0f ? 1.0f : amount; }
static struct {
    float fb, tone, d_return, room, damp, r_return, drive, makeup, f_hz; int f_mode;
    float m_rate, m_depth, m_mix, c_mix, g_amount, g_chaos, g_mix, g_release_ms, g_attack, g_thr, g_slope, g_makeup;
} k, prev_k;
static uint8_t smooth_init;

static void update(void)
{
    k.fb = (float)values[D_FEEDBACK] * 0.0092f;
    k.tone = dv_clampf(6.2831853f * 400.0f * dv_exp2((float)values[D_TONE] * 0.043f) / (float)DV_FS, 0.0f, 0.9f);
    k.d_return = (float)values[D_RETURN] * 0.01f;
    k.room = 0.70f + (float)values[R_SIZE] * 0.0027f;
    k.damp = 0.05f + (float)values[R_DAMP] * 0.0065f;
    k.r_return = (float)values[R_RETURN] * 0.01f;
    k.drive = 1.0f + (float)values[O_DRIVE] * 0.03f;
    k.makeup = 1.0f / (1.0f + (float)values[O_DRIVE] * 0.012f);
    int f = values[O_FILTER];
    k.f_mode = f < -2 ? -1 : f > 2 ? 1 : 0;
    /* left of centre: low-pass closing from 16 kHz to 150 Hz; right: high-pass opening 30 Hz to 3 kHz */
    k.f_hz = f < 0 ? 16000.0f * dv_exp2((float)f * 0.0674f) : 30.0f * dv_exp2((float)f * 0.0664f);

    /* MOD: 0.03 Hz to about 6 Hz */
    k.m_rate = 0.03f * dv_exp2((float)values[M_RATE] * 0.076f) / (float)DV_FS;
    k.m_depth = (float)values[M_DEPTH] * 0.01f;
    k.m_mix = (float)values[M_MIX] * 0.01f;

    /* CORPUS: the note in the octave from C3; DECAY from a knock (40 ms) to a long ring;
       BRIGHT lifts the upper modes; each higher mode dies a little sooner */
    float base = 130.81f * dv_exp2((float)values[C_NOTE] * (1.0f / 12.0f));
    float damping = 0.06f * dv_exp2((float)values[C_DECAY] * -0.055f);
    float bright = 0.15f + (float)values[C_BRIGHT] * 0.0075f, weight = 1.0f, sum = 0.0f;
    float w[NMODE];
    for (unsigned i = 0; i < NMODE; i++) {
        float hz = base * MODE_RATIO[i], q = damping * (1.0f + 0.6f * (float)i);
        if (hz > (float)DV_FS * 0.11f) weight = 0.0f;           /* keep the resonator stable */
        dv_svf_set(&modes[0][i], hz, q);
        dv_svf_set(&modes[1][i], hz * 1.004f, q);               /* a little apart: width */
        mode_in[i] = dv_exp2(0.75f * dv_log2(q));             /* the band-pass peaks at 1 / q: a long ring still speaks */
        w[i] = weight;
        sum += weight;
        weight *= bright;
    }
    if (sum > 0.0f)
        for (unsigned i = 0; i < NMODE; i++) mode_out[i] = w[i] / sum;
    k.c_mix = (float)values[C_MIX] * 0.01f;

    /* GLUE: one amount sets threshold, ratio and make-up together (Axiom's chaos compressor) */
    k.g_amount = (float)values[G_AMOUNT] * 0.01f;
    k.g_release_ms = 30.0f * dv_exp2((float)values[G_RELEASE] * 0.037f);   /* 30 ms to about 400 ms */
    k.g_chaos = (float)values[G_CHAOS] * 0.01f;
    k.g_mix = (float)values[G_MIX] * 0.01f;
    k.g_attack = dv_decay_ms(3.0f);
    k.g_thr = -30.0f * k.g_amount;
    k.g_slope = 1.0f - 1.0f / (1.0f + 7.0f * k.g_amount);
    k.g_makeup = -k.g_thr * k.g_slope * 0.6f;              /* more make-up than Axiom: this is the whole mix */
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    smooth_init = 0;
    delay_now = 0.0f;
    rv_dc[0].x1 = rv_dc[0].y1 = rv_dc[1].x1 = rv_dc[1].y1 = 0.0f;
    update();
    prev_k = k;
}

/* (the device keeps these lines in its resource arena: platform/tools/build.py checks they fit; update its
   number with this one) */
/* the lines in two blocks: the delay and the reverb (dv_fx_mem_size), and MOD's two lines (16 KB,
   dv_fx_mod_mem_size), which the device keeps in another bank (its RAM tail) */
unsigned dv_fx_mem_size(void)
{
    return DELAY_LEN * sizeof(int16_t) + 2u * NCOMB * COMB_MAX * sizeof(float) + 2u * 2u * AP_MAX * sizeof(float);
}
unsigned dv_fx_mod_mem_size(void) { return 2u * MOD_LEN * sizeof(float); }
void dv_fx_attach_mod(void *mem)
{
    float *m = (float *)mem;
    for (unsigned i = 0; i < 2u * MOD_LEN; i++) m[i] = 0.0f;
    mod_line = (float (*)[MOD_LEN])mem;
}

void dv_fx_attach(void *mem)
{
    uint8_t *m = (uint8_t *)mem;
    for (unsigned i = 0; i < dv_fx_mem_size(); i++) m[i] = 0;
    comb_buf = (float (*)[NCOMB][COMB_MAX])m;
    m += 2u * NCOMB * COMB_MAX * sizeof(float);
    ap_buf = (float (*)[2][AP_MAX])m;
    m += 2u * 2u * AP_MAX * sizeof(float);
    delay_line = (int16_t *)m;
}

float dv_fx_pump(void) { return (float)values[O_PUMP] * 0.01f; }

static float reverb_channel(unsigned c, float in)
{
    float out = 0.0f;
    for (unsigned i = 0; i < NCOMB; i++) {
        unsigned len = COMB_LEN[i] + c * STEREO_SPREAD;
        float y = comb_buf[c][i][comb_at[c][i]];
        comb_lp[c][i] = dv_ftz(comb_lp[c][i] + (y - comb_lp[c][i]) * (1.0f - k.damp));
        comb_buf[c][i][comb_at[c][i]] = dv_ftz(in + comb_lp[c][i] * k.room);
        if (++comb_at[c][i] >= len) comb_at[c][i] = 0;
        out += y;
    }
    for (unsigned i = 0; i < 2; i++) {
        unsigned len = AP_LEN[i] + c * STEREO_SPREAD;
        float b = ap_buf[c][i][ap_at[c][i]];
        float w = out + b * 0.5f;
        ap_buf[c][i][ap_at[c][i]] = dv_ftz(w);
        if (++ap_at[c][i] >= len) ap_at[c][i] = 0;
        out = b - w * 0.5f;
    }
    return dv_dcblock(&rv_dc[c], out);
}

/* a tap `delay` samples back on one side of the modulation line, linearly interpolated */
static float mod_tap(unsigned c, float delay)
{
    float at = (float)((mod_pos & (MOD_LEN - 1u)) + MOD_LEN) - delay;
    uint32_t i = (uint32_t)at;
    float frac = at - (float)i;
    float a = mod_line[c][i & (MOD_LEN - 1u)], b = mod_line[c][(i + 1u) & (MOD_LEN - 1u)];
    return a + (b - a) * frac;
}

/* MOD on one sample of both sides; the right side's sweep runs a quarter turn later */
static void modulate(float *l, float *r)
{
    float in[2] = {*l, *r}, wet[2];
    int type = values[M_TYPE];
    for (unsigned c = 0; c < 2; c++) {
        float sweep = 0.5f + 0.5f * dv_sin(mod_phase + 0.25f * (float)c);     /* 0..1 */
        if (type == 2) {
            /* four first-order all-passes swept from 300 Hz up to about 3.4 kHz, with feedback */
            float hz = 300.0f * dv_exp2(k.m_depth * 3.5f * sweep);
            float w = 3.1415927f * hz / (float)DV_FS, a = (1.0f - w) / (1.0f + w);
            float x = in[c] + mod_fb[c] * 0.5f;
            for (unsigned s = 0; s < 4; s++) {
                float y = a * (x - ap_y[c][s]) + ap_x[c][s];
                ap_x[c][s] = x;
                ap_y[c][s] = y;
                x = y;
            }
            mod_fb[c] = dv_softclip(x);
            wet[c] = x;
            mod_line[c][mod_pos & (MOD_LEN - 1u)] = in[c];
        } else {
            /* chorus: 8 to 22 ms; flanger: 0.3 to 4.7 ms fed back on itself */
            float centre = type == 0 ? 0.015f : 0.0025f, swing = type == 0 ? 0.007f : 0.0022f;
            float delay = ((centre + swing * k.m_depth * (2.0f * sweep - 1.0f)) * (float)DV_FS);
            wet[c] = mod_tap(c, delay < 2.0f ? 2.0f : delay);
            float feed = type == 1 ? wet[c] * 0.7f : 0.0f;
            mod_line[c][mod_pos & (MOD_LEN - 1u)] = dv_softclip(in[c] + feed);
        }
    }
    mod_pos++;
    mod_phase += k.m_rate;
    if (mod_phase >= 1.0f) mod_phase -= 1.0f;
    *l = wet[0];                                 /* a return: the effect alone, the dry is in the mix */
    *r = wet[1];
}

static float corpus_channel(unsigned c, float x)
{
    float out = 0.0f;
    for (unsigned i = 0; i < NMODE; i++) {
        dv_svf_lp(&modes[c][i], x * mode_in[i]);
        out += modes[c][i].band * mode_out[i];
    }
    return out;
}

/* GLUE's gain for this sample from the stereo-linked detector */
static float glue_gain(float l, float r)
{
    if (glue_tick-- == 0u) {
        glue_tick = 31u;
        glue_chaos = 3.95f * glue_chaos * (1.0f - glue_chaos);           /* logistic map, chaotic */
        if (glue_chaos < 0.001f || glue_chaos > 0.999f) glue_chaos = 0.37f;
        float ms = k.g_release_ms * (1.0f + k.g_chaos * 1.5f * (glue_chaos - 0.5f));
        glue_release = dv_decay_ms(ms);
    }
    float det = 0.5f * (l < 0.0f ? -l : l) + 0.5f * (r < 0.0f ? -r : r);
    float coef = det > glue_env ? k.g_attack : glue_release;
    glue_env = dv_ftz(det + coef * (glue_env - det));

    float over = 6.0206f * dv_log2(glue_env) - k.g_thr, gr;           /* dB above the threshold */
    const float knee = 6.0f;
    if (2.0f * over < -knee) gr = 0.0f;
    else if (2.0f * over > knee) gr = k.g_slope * over;
    else gr = k.g_slope * (over + 0.5f * knee) * (over + 0.5f * knee) / (2.0f * knee);
    glue_gr_db = gr;
    float g = dv_exp2((k.g_makeup - gr) * (1.0f / 6.0206f));
    return 1.0f + k.g_mix * (g - 1.0f);
}

void dv_fx_process(const float *to_delay, const float *to_reverb, const float *to_mod, float *left, float *right,
                   float step_len)
{
    static const uint8_t steps[6] = {1, 2, 3, 4, 6, 8};
    uint32_t delay = (uint32_t)(step_len * (float)steps[values[D_TIME]]);
    if (delay > DELAY_LEN - 64u) delay = DELAY_LEN - 64u;
    if (delay < 32u) delay = 32u;
    if (!delay_line) return;
    if (!smooth_init) { prev_k = k; smooth_init = 1; }
    if (delay_now <= 0.0f) delay_now = (float)delay;
    if (k.f_mode) {
        dv_svf2_set(&out_filter[0], k.f_hz, 9.2f);
        out_filter[1].f = out_filter[0].f;
        out_filter[1].q = out_filter[0].q;
    } else {
        out_filter[0].low = out_filter[0].band = out_filter[1].low = out_filter[1].band = 0.0f;
    }
    /* the sweep: 20 Hz (nothing heard) up to about 3 kHz, a little resonant so the rise is heard */
    int sweep_on = sweep > 0.0005f;
    if (sweep_on) {
        dv_svf2_set(&sweep_filter[0], 20.0f * dv_exp2(sweep * 7.3f), 54.0f);
        sweep_filter[1].f = sweep_filter[0].f;
        sweep_filter[1].q = sweep_filter[0].q;
    } else {
        sweep_filter[0].low = sweep_filter[0].band = sweep_filter[1].low = sweep_filter[1].band = 0.0f;
    }
    /* MOD runs only while some track sends to it, and a little after (its line and feedback empty out) */
    static uint32_t mod_tail;
    for (unsigned i = 0; i < DV_BLOCK; i++)
        if (to_mod[i] != 0.0f) { mod_tail = 2u * MOD_LEN; break; }
    if (mod_tail) mod_tail = mod_tail > DV_BLOCK ? mod_tail - DV_BLOCK : 0u;
    int mod_on = (values[M_MIX] > 0 || prev_k.m_mix > 0.0f) && mod_tail && mod_line;
    int corpus_on = values[C_MIX] > 0 || prev_k.c_mix > 0.0f;
    int glue_on = values[G_MIX] > 0 && values[G_AMOUNT] > 0;
    if (!glue_on) glue_gr_db = 0.0f;
    const float inv_b = 1.0f / (float)DV_BLOCK;
    float d_ret = prev_k.d_return, d_step = (k.d_return - d_ret) * inv_b;
    float r_ret = prev_k.r_return, r_step = (k.r_return - r_ret) * inv_b;
    float m_mix = prev_k.m_mix, m_step = (k.m_mix - m_mix) * inv_b;
    float c_mix = prev_k.c_mix, c_step = (k.c_mix - c_mix) * inv_b;
    float drv = prev_k.drive, drv_step = (k.drive - drv) * inv_b;
    float mkp = prev_k.makeup, mkp_step = (k.makeup - mkp) * inv_b;
    prev_k = k;
    for (unsigned i = 0; i < DV_BLOCK; i++) {
        d_ret += d_step; r_ret += r_step; m_mix += m_step; c_mix += c_step; drv += drv_step; mkp += mkp_step;
        /* delay: smoothed read pointer + damped feedback */
        delay_now += ((float)delay - delay_now) * 0.003f;
        uint32_t di = (uint32_t)delay_now;
        float df = delay_now - (float)di;
        float e0 = (float)delay_line[(delay_pos - di) & (DELAY_LEN - 1u)];
        float e1 = (float)delay_line[(delay_pos - di - 1u) & (DELAY_LEN - 1u)];
        float echo = (e0 + (e1 - e0) * df) * (1.0f / 16384.0f);
        delay_lp = dv_ftz(delay_lp + (echo - delay_lp) * k.tone);
        delay_hp = dv_ftz(delay_hp + (delay_lp - delay_hp) * 0.017f);   /* about 120 Hz */
        float back = dv_softclip(to_delay[i] + (delay_lp - delay_hp) * k.fb);
        delay_line[delay_pos & (DELAY_LEN - 1u)] = (int16_t)(back * 16383.0f);
        delay_pos++;

        float wet_in = (to_reverb[i] + echo * 0.15f) * 0.06f;
        float l = left[i] + echo * d_ret + reverb_channel(0, wet_in) * r_ret;
        float r = right[i] + echo * d_ret + reverb_channel(1, wet_in) * r_ret;

        if (mod_on) {                            /* MOD is a send: only what the tracks' MOD knobs send */
            float ml = to_mod[i], mr = to_mod[i];
            modulate(&ml, &mr);
            l += ml * m_mix;
            r += mr * m_mix;
        }
        if (corpus_on) {
            float cl = corpus_channel(0, l), cr = corpus_channel(1, r);
            l = l * (1.0f - 0.5f * c_mix) + cl * 2.4f * c_mix;
            r = r * (1.0f - 0.5f * c_mix) + cr * 2.4f * c_mix;
        }
        if (glue_on) {
            float g = glue_gain(l, r);
            l *= g;
            r *= g;
        }

        if (k.f_mode) {
            float hp_l = 0.0f, hp_r = 0.0f;
            float ll = dv_svf2_step(&out_filter[0], l, &hp_l, 0);
            float rl = dv_svf2_step(&out_filter[1], r, &hp_r, 0);
            l = k.f_mode < 0 ? ll : hp_l;
            r = k.f_mode < 0 ? rl : hp_r;
        }
        if (sweep_on) {
            l = dv_svf2_hp(&sweep_filter[0], l);
            r = dv_svf2_hp(&sweep_filter[1], r);
        }
        left[i] = dv_softclip(l * drv) * mkp;
        right[i] = dv_softclip(r * drv) * mkp;
    }
}

/* the picture. On the LFO pages: the four LFOs as four lanes of light, each a bead swinging with its LFO
   (in its knob's colour, the one on this page bright, one with no target dark). Elsewhere: the mix as a
   sun, as big and bright as the output; the four tracks as four arcs round it in their colours, as long
   as they are loud; on GLUE a dark arc inside eats the sun as far as the compressor pulls down. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    int page = dv_machine_page(&DV_MASTER);
    if (page >= PAGE_LFO1) {
        for (unsigned i = 0; i < 4u; i++) {
            float cy = (float)y + 18.0f + (float)i * (float)(h - 30) / 3.0f;
            int on = values[LFO1 + i * 4u + 3u] > 0 && values[LFO1 + i * 4u + 2u] > 0, here = page == PAGE_LFO1 + (int)i;
            float o = dv_mod_lfo(i), px = (float)x + (float)w * 0.5f + o * (float)(w / 2 - 12);
            dv_fill(fb, x + 6, (int)cy, w - 12, 1, here ? DV_C_DIM : DV_C_LINE);
            dv_fill(fb, x + w / 2, (int)cy - 4, 1, 9, DV_C_LINE);
            if (!on) { dv_disc(fb, px, cy, 2.0f, DV_C_LINE); continue; }
            dv_line_glow(fb, (float)x + (float)w * 0.5f, cy, px, cy, 2.0f, DV_KNOB_C[i], here ? 0.9f : 0.4f);
            dv_glow(fb, px, cy, here ? 14.0f : 9.0f, DV_KNOB_C[i], here ? 1.0f : 0.6f);
            dv_disc(fb, px, cy, here ? 3.5f : 2.5f, DV_C_TEXT);
        }
        return;
    }
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f;
    float out = dv_clampf((dv_meter_out(0) + dv_meter_out(1)) * 0.6f, 0.0f, 1.0f);
    dv_glow(fb, cx, cy, 26.0f + out * 30.0f, DV_C_LIME, 0.3f + out * 0.9f);
    dv_disc(fb, cx, cy, 8.0f + out * 10.0f, dv_mix565(DV_C_DEEP, DV_C_TEXT, out));
    if (page == 5) {
        float gr = dv_clampf(glue_gr_db * (1.0f / 12.0f), 0.0f, 1.0f);
        if (gr > 0.01f) dv_arc(fb, cx, cy, 22.0f, 6.0f, 0.0f, gr, DV_C_BASE);
        dv_arc(fb, cx, cy, 28.0f, 1.0f, 0.0f, gr > 0.01f ? gr : 0.001f, DV_C_TEXT);
    }
    for (unsigned t = 0; t < DV_LIVE; t++) {
        const float span = 1.0f / (float)DV_LIVE, arc = span - 0.04f;      /* a share of the ring each */
        float a0 = (float)t * span + 0.02f, level = dv_clampf(dv_meter(t) * 1.3f, 0.0f, 1.0f);
        dv_arc(fb, cx, cy, 52.0f, 2.0f, a0, a0 + arc, DV_C_PANEL);
        if (level > 0.01f) {
            dv_arc(fb, cx, cy, 52.0f, 5.0f, a0, a0 + arc * level, DV_KNOB_C[t & 3u]);
            float e = a0 + arc * level;
            dv_glow(fb, cx + 52.0f * dv_sin(e), cy - 52.0f * dv_sin(e + 0.25f), 10.0f, DV_KNOB_C[t & 3u], 0.8f);
        }
    }
    for (unsigned c = 0; c < 2u; c++) {                     /* left and right, the outer edge */
        float level = dv_clampf(dv_meter_out(c) * 1.2f, 0.0f, 1.0f), mid = c ? 0.75f : 0.25f;
        dv_arc(fb, cx, cy, 64.0f, 1.0f, mid - 0.12f, mid + 0.12f, DV_C_LINE);
        if (level > 0.01f) dv_arc(fb, cx, cy, 64.0f, 3.0f, mid - 0.12f * level, mid + 0.12f * level, level > 0.83f ? DV_C_TEXT : DV_C_LIME);
    }
}

const dv_machine_t DV_MASTER = {
    "MASTER", "MASTER", 100, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, 0, 0, 0, 0, 0, visual, 0, 0,
};
