/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* TFAM: percussive analog FM synthesizer inspired by the Moog DFAM / JLTZ techno aesthetic.
 * Two wide-range oscillators (Triangle, Saw, Square, or Tri+Sqr with VCO1 -> VCO2 linear-ish FM)
 * plus white noise drive a 2x-oversampled nonlinear 24 dB transistor ladder filter (LP24 / HP24 / BP12).
 * An 8-step polymetric sequencer (STEPS 1..8) pairs pitch and velocity per step so accented hits open
 * both filter and VCA together; SEQ generates a new pattern from STYLE & SEED; KEYS plays chromatically. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTEP 8
enum {
    CUTOFF, RESO, FM, DECAY,
    PITCH, VCO2, NOISE, PENV,
    FENV, FDEC, DRIVE, MODE,
    STEPS, STYLE, SEED, SWING,
    MIX, WAVE, PDEC, VEL_F,
    S_NOTE, S_VEL = S_NOTE + NSTEP, NPARAM = S_VEL + NSTEP
};

static const char *const MODES[3]  = {"LP 24", "HP 24", "BP 12"};
static const char *const STYLES[4] = {"HYPNO", "SUB", "CLANG", "ACID"};
static const char *const WAVES[4]  = {"TRI", "SAW", "SQR", "T+S"};

static const dv_param_t PARAMS[NPARAM] = {
    {"CUTOFF", 0, 100, 38, 0},     {"RESO", 0, 100, 48, 0},     {"FM", 0, 100, 32, 0},     {"DECAY", 0, 100, 42, 0},
    {"PITCH", -24, 24, 0, 0},      {"VCO2", -24, 36, 7, 0},     {"NOISE", 0, 100, 18, 0},  {"P.ENV", 0, 100, 28, 0},
    {"F.ENV", -50, 50, 36, 0},     {"F.DEC", 0, 100, 35, 0},    {"DRIVE", 0, 100, 35, 0},  {"MODE", 0, 2, 0, MODES},
    {"STEPS", 1, 8, 8, 0},         {"STYLE", 0, 3, 0, STYLES},  {"SEED", 0, 127, 4, 0},    {"SWING", 0, 100, 16, 0},
    {"MIX", 0, 100, 45, 0},        {"WAVE", 0, 3, 3, WAVES},    {"P.DEC", 0, 100, 22, 0},  {"VEL>F", 0, 100, 70, 0},
#define SN8 {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}, {"NOTE", -24, 24, 0, 0}
    SN8,
#undef SN8
#define SV8 {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}, {"VEL", 0, 100, 80, 0}
    SV8,
#undef SV8
};

static const int8_t LAYOUT[5][4] = {
    {CUTOFF, RESO, FM, DECAY},
    {PITCH, VCO2, NOISE, PENV},
    {FENV, FDEC, DRIVE, MODE},
    {STEPS, STYLE, SEED, SWING},
    {MIX, WAVE, PDEC, VEL_F},
};
static const char *const PAGES[5] = {"DFAM", "VCO", "FILTER", "GROOVE", "SHAPE"};

static int16_t values[NPARAM];
static volatile uint8_t step_at, regen;
static volatile int8_t root = 7; /* G2 default center */
static int16_t seen_style = -1, seen_seed = -1;
static uint32_t seen_pat_hash;
static dv_rng_t noise_rng = {0xDF4A0401u};

static struct {
    float cutoff_oct, res, fb, fm, decay, fenv_oct, fdec, drive, penv_oct, pdec;
    float noise, vco2_ratio, mix, swing, vel_f;
    int wave, mode;
} k;

static struct {
    float p1, p2, hz, base_hz;
    float amp, amp_target, att, fenv, f_att, penv, vel;
    float s[4], g, pending, step_len_now;
    uint8_t pending_step, held;
    dv_dcblock_t dc;
} v;

static uint32_t pat_hash(void)
{
    uint32_t h = 2166136261u;
    for (int i = S_NOTE; i < NPARAM; i++) {
        uint16_t u = (uint16_t)values[i];
        h = (h ^ (u & 0xffu)) * 16777619u;
        h = (h ^ (u >> 8)) * 16777619u;
    }
    return h;
}

static void generate(void)
{
    static const int8_t SCALE_HYPNO[6] = {0, 0, 1, 7, 10, 12};
    static const int8_t SCALE_SUB[5]   = {0, 0, 0, 1, -12};
    static const int8_t SCALE_CLANG[6] = {0, 5, 7, 10, 13, 19};
    static const int8_t SCALE_ACID[6]  = {0, 0, 12, 3, 7, -12};
    static const uint8_t ACC_MASK[4]   = {0x95u, 0x11u, 0xA9u, 0x55u}; /* rhythmic accent skeletons */
    dv_rng_t r = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    int st = values[STYLE];
    for (int i = 0; i < NSTEP; i++) {
        uint32_t x = dv_rng_u32(&r);
        int8_t note = 0;
        if (i > 0) {
            if (st == 0)      note = SCALE_HYPNO[x % 6u];
            else if (st == 1) note = SCALE_SUB[x % 5u];
            else if (st == 2) note = SCALE_CLANG[x % 6u];
            else              note = SCALE_ACID[x % 6u];
        }
        int acc = (ACC_MASK[st] >> i) & 1u;
        int vel = acc ? (78 + (int)((x >> 8) % 23u)) : (22 + (int)((x >> 16) % 44u));
        if (st == 2 && !acc && ((x >> 24) & 3u) == 0u) vel = 12; /* sparse industrial ghosts */
        values[S_NOTE + i] = note;
        values[S_VEL + i] = (int16_t)vel;
    }
}

static float tri_wave(float p)
{
    float d = p - 0.5f;
    if (d < 0.0f) d = -d;
    return 1.0f - 4.0f * d;
}

static void update(void)
{
    k.cutoff_oct = (float)values[CUTOFF] * 0.075f;                    /* 55 Hz .. 10 kHz */
    k.res = (float)values[RESO] * 0.01f;
    k.fb = 3.88f * k.res * k.res + 0.10f * k.res;                     /* calibrated Moog ladder self-osc at top */
    float fm = (float)values[FM] * 0.01f;
    k.fm = fm * fm * 1.15f;
    k.decay = dv_decay_ms(14.0f * dv_exp2((float)values[DECAY] * 0.058f));
    k.fenv_oct = (float)values[FENV] * 0.11f;                         /* up to +-5.5 octaves */
    k.fdec = dv_decay_ms(12.0f * dv_exp2((float)values[FDEC] * 0.058f));
    k.drive = 1.0f + (float)values[DRIVE] * 0.04f;
    k.mode = values[MODE];
    k.swing = (float)values[SWING] * 0.003f;
    float penv = (float)values[PENV] * 0.01f;
    k.penv_oct = penv * penv * 3.0f;                                  /* up to +3 oct pitch transient */
    k.pdec = dv_decay_ms(4.0f * dv_exp2((float)values[PDEC] * 0.048f));
    k.vco2_ratio = dv_exp2((float)values[VCO2] * (1.0f / 12.0f));
    float nz = (float)values[NOISE] * 0.01f;
    k.noise = nz * nz * 0.85f;
    k.mix = (float)values[MIX] * 0.01f;
    k.wave = values[WAVE];
    k.vel_f = (float)values[VEL_F] * 0.03f;

    uint32_t h = pat_hash();
    if (h != seen_pat_hash) {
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
    v.base_hz = 98.0f;
    v.hz = 98.0f;
    v.vel = 0.8f;
    update();
}

static void reset(void)
{
    step_at = 0;
    v.pending = 0.0f;
    v.held = 0;
}

static void action(void)
{
    values[SEED] = (int16_t)((values[SEED] + 1) & 127);
    seen_seed = values[SEED];
    regen = 1;
}

static void key(int note)
{
    if (note >= 0) root = (int8_t)((note + 5) % 12);
}

static void fire_step(uint8_t idx)
{
    int8_t note = (int8_t)values[S_NOTE + idx];
    float vel = (float)values[S_VEL + idx] * 0.01f;
    step_at = idx;
    v.base_hz = 65.406f * dv_exp2((float)(root - 5 + note + values[PITCH]) * (1.0f / 12.0f));
    v.hz = v.base_hz;
    v.vel = vel;
    v.amp_target = 0.25f + 0.75f * vel;
    v.att = 36.0f;
    v.f_att = 36.0f;
    v.penv = 1.0f;
}

static void play(int semi, int on)
{
    if (!on) { v.held = 0; return; }
    v.held = 1;
    v.base_hz = 98.0f * dv_exp2((float)(semi + values[PITCH]) * (1.0f / 12.0f));
    v.hz = v.base_hz;
    v.vel = 0.85f;
    v.amp_target = 0.90f;
    v.att = 36.0f;
    v.f_att = 36.0f;
    v.penv = 1.0f;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    if (regen) {
        regen = 0;
        generate();
        seen_pat_hash = pat_hash();
    }
    if (dv_keys_on(&DV_TFAM)) return;
    int len = values[STEPS] < 1 ? 1 : (values[STEPS] > NSTEP ? NSTEP : values[STEPS]);
    uint32_t song = dv_song_step();
    uint8_t idx = (uint8_t)(song % (uint32_t)len);
    if ((song & 1u) && k.swing > 0.002f) {
        v.pending = step_len * k.swing;
        v.pending_step = idx;
    } else {
        fire_step(idx);
    }
}

static float osc_sample(int wtype, float p, float inc)
{
    if (wtype == 0) return tri_wave(p);
    if (wtype == 1) return dv_saw_blep(p, inc);
    return dv_pulse_blep(p, inc, 0.5f);
}

static float ladder_g(float fc_hz)
{
    float w = 3.14159265f * dv_clampf(fc_hz, 25.0f, 14500.0f) / (2.0f * (float)DV_FS);
    float w2 = w * w;
    float t = w * (1.0f + w2 * (0.333333f + 0.133333f * w2));
    return t / (1.0f + t);
}

static void render(float *out, unsigned n)
{
    float inv = 1.0f / (float)DV_FS;
    float base = v.hz > 10.0f ? v.hz : 98.0f;
    int keys = dv_keys_on(&DV_TFAM);
    float sustain = (keys && v.held) ? 0.55f : 0.0f;
    float decay = sustain > 0.0f ? 0.9998f : k.decay;
    int w1 = k.wave == 3 ? 0 : k.wave;
    int w2 = k.wave == 3 ? 2 : k.wave;

    for (unsigned i = 0; i < n; i++) {
        if (v.pending > 0.0f && (v.pending -= 1.0f) <= 0.0f) fire_step(v.pending_step);

        if (v.att > 0.0f) { v.amp += (v.amp_target - v.amp) / v.att; v.att -= 1.0f; }
        else v.amp = dv_ftz(sustain + (v.amp - sustain) * decay);

        if (v.f_att > 0.0f) { v.fenv += (1.0f - v.fenv) / v.f_att; v.f_att -= 1.0f; }
        else v.fenv = dv_ftz(v.fenv * k.fdec);

        v.penv = dv_ftz(v.penv * k.pdec);

        if ((i & 3u) == 0u) {
            float cut_oct = k.cutoff_oct + k.fenv_oct * v.fenv + k.vel_f * (v.vel - 0.5f);
            float fc = 45.0f * dv_exp2(dv_clampf(cut_oct, -1.5f, 8.2f));
            v.g = ladder_g(fc);
        }

        float pmult = k.penv_oct > 0.001f ? dv_exp2(k.penv_oct * v.penv) : 1.0f;
        float inc1 = dv_clampf(base * pmult * inv, 0.0001f, 0.44f);
        float inc2 = dv_clampf(base * pmult * k.vco2_ratio * inv, 0.0001f, 0.44f);

        v.p1 += inc1; if (v.p1 >= 1.0f) v.p1 -= 1.0f;
        v.p2 += inc2; if (v.p2 >= 1.0f) v.p2 -= 1.0f;

        float o1 = osc_sample(w1, v.p1, inc1);
        float o2 = osc_sample(w2, v.p2, inc2);
        if (k.fm > 0.001f) {
            float fm_depth = k.fm * 0.45f * (0.25f + 0.75f * v.fenv);
            float fm_voice = dv_sin(v.p2 + o1 * fm_depth);
            float mix_fm = k.fm > 0.8f ? 0.8f : k.fm;
            o2 = o2 * (1.0f - 0.65f * mix_fm) + fm_voice * (0.35f + 0.75f * mix_fm);
        }

        float nz = dv_rng_bipolar(&noise_rng) * k.noise * (0.35f + 0.65f * v.fenv);
        float osc = o1 * (1.0f - k.mix) + o2 * k.mix;
        float pre = dv_softclip((osc + nz) * k.drive * 0.85f);

        /* 2x oversampled ZDF 4-pole ladder */
        float y = 0.0f;
        float g = v.g;
        float G2 = g * g, G3 = G2 * g, G4 = G2 * G2;
        float x_in = pre * (1.0f + 0.42f * k.res);
        for (int os = 0; os < 2; os++) {
            float S = G3 * v.s[0] + G2 * v.s[1] + g * v.s[2] + v.s[3];
            float u = (x_in - k.fb * S) / (1.0f + k.fb * G4);
            u = dv_softclip(u * 0.85f) * 1.176f;
            float y0 = (u - v.s[0]) * g + v.s[0];
            v.s[0] = dv_ftz(dv_clampf(y0 + (u - v.s[0]) * g, -2.5f, 2.5f));
            float y1 = (y0 - v.s[1]) * g + v.s[1];
            v.s[1] = dv_ftz(dv_clampf(y1 + (y0 - v.s[1]) * g, -2.5f, 2.5f));
            float y2 = (y1 - v.s[2]) * g + v.s[2];
            v.s[2] = dv_ftz(dv_clampf(y2 + (y1 - v.s[2]) * g, -2.5f, 2.5f));
            float y3 = (y2 - v.s[3]) * g + v.s[3];
            v.s[3] = dv_ftz(dv_clampf(y3 + (y2 - v.s[3]) * g, -2.5f, 2.5f));
            if (os == 1) {
                if (k.mode == 0)      y = y3;
                else if (k.mode == 1) y = (u - 2.0f * y0 + y1) * 1.15f; /* punchy 12 dB resonant HP */
                else                  y = 2.0f * (y1 - y2);
            }
        }

        y = dv_dcblock(&v.dc, y);
        out[i] = dv_softclip(y * v.amp * 1.35f);
    }
}

static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    (void)s16;
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.34f;
    float pulse = dv_clampf(v.amp * 1.2f, 0.0f, 1.0f);
    float fe = dv_clampf(v.fenv, 0.0f, 1.0f);
    float rad = 14.0f + fe * 18.0f + pulse * 8.0f;
    float lx = 0.0f, ly = 0.0f;
    for (int i = 0; i <= 32; i++) {
        float u = (float)i / 32.0f;
        float mod = 1.0f + (k.fm * 0.35f) * dv_sin(u * 3.0f + v.p1);
        float px = cx + rad * mod * dv_sin(u), py = cy - rad * mod * dv_sin(u + 0.25f);
        if (i) dv_line_glow(fb, lx, ly, px, py, 1.6f, k.mode == 1 ? DV_C_K2 : DV_C_LIME, 0.35f + 0.65f * pulse);
        lx = px; ly = py;
    }
    dv_glow(fb, cx, cy, 8.0f + pulse * 10.0f, DV_C_TEXT, 0.25f + 0.65f * pulse);

    /* Bottom 8-step DFAM sequencer: cyan pitch dots above lime velocity bars */
    int len = values[STEPS] < 1 ? 1 : (values[STEPS] > NSTEP ? NSTEP : values[STEPS]);
    float colw = (float)(w - 16) / (float)NSTEP;
    float base = (float)(y + h - 8);
    for (int i = 0; i < NSTEP; i++) {
        float bx = (float)(x + 8) + ((float)i + 0.5f) * colw;
        int active = i < len;
        int cur = active && (i == (int)step_at) && dv_is_playing();
        float velh = ((float)values[S_VEL + i] * 0.01f) * 24.0f;
        uint16_t vc = cur ? DV_C_TEXT : active ? DV_C_LIME : DV_C_LINE;
        dv_fill(fb, (int)(bx - colw * 0.25f), (int)(base - velh), (int)(colw * 0.5f), (int)velh + 1, vc);
        float ny = base - 30.0f - (float)values[S_NOTE + i] * 0.55f;
        ny = dv_clampf(ny, (float)y + 52.0f, base - 26.0f);
        dv_disc(fb, bx, ny, cur ? 3.0f : 2.0f, cur ? DV_C_TEXT : active ? DV_C_K2 : DV_C_LINE);
        if (cur) dv_glow(fb, bx, ny, 8.0f, DV_C_LIME, 0.85f);
    }
}

const dv_machine_t DV_TFAM = {
    "TFAM", "TFAM", 23, NPARAM, 5, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, 0, play,
};
