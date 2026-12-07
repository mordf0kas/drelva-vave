/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Umbra (rev 4): hypnotic underground modular FM & waveguide synth.
 * Memory & CPU slimmed for FM-1 SRAM budget: drops 9 KB redundant internal reverb buffers in favor of
 * a 512-sample (1 KB) bitmasked metallic waveguide resonator, resonant SVF voice filter, fast pitch
 * snap, self-feedback 2-op FM, harmonic bloom (SPACE), and a clean breathing sub-fundamental (DRONE)
 * designed to feed FM-1's stereo master delay/reverb without mud. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
enum { COLOR, METAL, NOISE, DECAY, COMB, SWEEP, SPACE, DRONE, SEED, SPREAD, DENSITY, ACCENT, NPARAM };
enum { PAGE_TONE, PAGE_VOICE, PAGE_LINE, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"COLOR", 0, 100, 47, 0}, {"METAL", 0, 100, 55, 0}, {"NOISE", 0, 100, 40, 0},    {"DECAY", 0, 100, 45, 0},
    {"COMB", 0, 100, 42, 0},  {"SWEEP", 0, 100, 45, 0}, {"SPACE", 0, 100, 55, 0},    {"DRONE", 0, 100, 48, 0},
    {"SEED", 0, 127, 5, 0},   {"SPREAD", 0, 100, 30, 0}, {"DENSITY", 4, 16, 11, 0}, {"ACCENT", 0, 100, 60, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {COLOR, METAL, NOISE, DECAY},
    {COMB, SWEEP, SPACE, DRONE},
    {SEED, SPREAD, DENSITY, ACCENT},
};
static const char *const PAGES[NPAGE] = {"UMBRA", "VOICE", "LINE"};

#define COMB_LEN 512u
#define COMB_MASK (COMB_LEN - 1u)
#define WG_SCALE 4096.0f
static int16_t comb_line[COMB_LEN];             /* 1,024 B tuned waveguide resonator */

static int16_t values[NPARAM];
static volatile int8_t transpose;               /* semitones from middle G */
static volatile uint8_t step_now = 0xFFu, held;
static volatile uint8_t slot_on[NSLOT], slot_acc[NSLOT];
static volatile int8_t slot_note[NSLOT];

static struct {
    float ratio, metal, noise, decay, idecay, fdecay, comb, sweep, space, drone, pdecay;
} k;
static struct {
    float pc, pm, ps, pd, pitch, idx, hit, target_hit, fenv, target_fenv, penv, shift, droneamp, damp, fb, clen_now, atk;
    uint32_t cw;
    dv_rng_t rng;
    dv_svf_t nbp;
    dv_svf2_t vfilt;
    dv_dcblock_t wg_dc;
} v;
static volatile float shown_open;

static const int8_t AWAY[8] = {1, 2, -1, 3, 5, -2, 12, 7};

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
    k.ratio = 1.0f + (float)values[COLOR] * 0.03f;                        /* 1.0 .. 4.0 FM ratio */
    k.metal = (float)values[METAL] * 0.045f;                              /* tighter, musical FM index */
    k.noise = (float)values[NOISE] * 0.01f;
    float ms = 32.0f * dv_exp2((float)values[DECAY] * 0.042f);            /* 32 .. 580 ms */
    k.decay = dv_settle_ms(ms);
    k.idecay = dv_settle_ms(ms * 0.32f);
    k.space = (float)values[SPACE] * 0.01f;
    k.fdecay = dv_settle_ms(ms * (0.45f + 0.95f * k.space));              /* SPACE extends bloom tail */
    k.pdecay = dv_settle_ms(11.0f);                                       /* 11 ms modular snap */
    k.comb = (float)values[COMB] * 0.0086f;                               /* tuned waveguide feedback */
    k.sweep = (float)values[SWEEP] * 0.01f;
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
    v.fb = 0.0f;
    v.hit = v.target_hit = v.fenv = v.target_fenv = 0.0f;
    v.clen_now = 225.0f;
    v.atk = dv_settle_ms(1.5f);
    v.vfilt.low = v.vfilt.band = 0.0f;
    v.wg_dc.x1 = v.wg_dc.y1 = 0.0f;
    for (unsigned i = 0; i < COMB_LEN; i++) comb_line[i] = 0;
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
    float a = 1.0f - 0.78f * (1.0f - acc) * ((float)values[ACCENT] * 0.01f);
    v.target_hit = a;
    v.idx = a;
    v.target_fenv = a;
    v.penv = 1.0f;
}

static void step(unsigned s16, float step_len)
{
    (void)s16; (void)step_len;
    if (dv_keys_on(&DV_UMBRA)) return;
    unsigned slot = dv_song_step() % NSLOT;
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
    const float inv = 1.0f / (float)DV_FS;
    int playing = dv_is_playing() || held;
    float sh_c = 1.0f - dv_exp2((float)n * (-0.0045f));
    v.shift += ((float)dv_chord_shift() - v.shift) * sh_c;
    float sweep = dv_sin(dv_song_cycle(64u)) * k.sweep;
    float drone_target = playing ? k.drone : 0.0f;
    float root = (dv_keys_on(&DV_UMBRA) ? v.pitch : (float)transpose) + v.shift;
    float dhz = 98.0f * dv_exp2(root * (1.0f / 12.0f));                  /* G2 sub-root */
    float hz = 196.0f * dv_exp2((v.pitch + v.shift) * (1.0f / 12.0f));    /* G3 voice */
    float ci_base = hz * inv, mi_base = ci_base * k.ratio, si = ci_base * 1.4983f, di = dhz * inv;
    float clen = dv_clampf((float)DV_FS / (hz * dv_exp2(sweep * 0.65f)), 8.0f, (float)(COMB_LEN - 4u));
    dv_svf_set(&v.nbp, 2400.0f + 2200.0f * k.ratio * 0.25f, 0.42f);
    float cut_base = dv_clampf(hz * (1.5f + 2.2f * k.sweep + 2.0f * sweep * 0.4f), 110.0f, 9500.0f);
    float open = 0.0f;

    for (unsigned i = 0; i < n; i++) {
        v.hit += (v.target_hit - v.hit) * (1.0f - v.atk);
        v.target_hit *= k.decay;
        v.idx *= k.idecay;
        v.fenv += (v.target_fenv - v.fenv) * (1.0f - v.atk);
        v.target_fenv *= k.fdecay;
        v.penv *= k.pdecay;

        float snap = 1.0f + 0.65f * v.penv;
        float ci = ci_base * snap;
        float mi = mi_base * snap;

        v.pm += mi; if (v.pm >= 1.0f) v.pm -= 1.0f;
        float mod = dv_sin(v.pm + v.fb * 0.08f) * k.metal * (0.18f + v.idx);
        v.fb = dv_clampf(mod, -1.0f, 1.0f);
        v.pc += ci; if (v.pc >= 1.0f) v.pc -= 1.0f;
        float fm = dv_sin(v.pc + mod * 0.12f);

        /* Harmonic shimmer fifth oscillator shaped by SPACE */
        v.ps += si; if (v.ps >= 1.0f) v.ps -= 1.0f;
        float shim = dv_sin(v.ps + mod * 0.06f) * k.space * 0.36f * v.fenv;

        /* Crisp transient air noise */
        (void)dv_svf_lp(&v.nbp, dv_rng_bipolar(&v.rng));
        float burst = v.nbp.band * k.noise * 1.15f * v.idx * v.penv;

        /* Resonant 2x SVF sculpting (updated every 16 samples to keep CPU tiny) */
        if ((i & 15u) == 0u) {
            float cut = dv_clampf(cut_base + (1800.0f + 4200.0f * k.metal * 0.25f) * v.fenv, 110.0f, 12000.0f);
            dv_svf2_set(&v.vfilt, cut, 45.0f + 22.0f * k.sweep);
        }
        float raw_voice = (fm * 0.72f + burst) * v.hit + shim;
        float bp = 0.0f;
        float filt = dv_svf2_step(&v.vfilt, raw_voice, 0, &bp);
        float shaped = filt * 0.78f + bp * (0.28f * k.space);

        /* 512-sample bitmasked metallic waveguide resonator with smoothed length & DC blocker */
        v.clen_now += (clen - v.clen_now) * 0.02f;
        float clen2 = dv_clampf(v.clen_now * 0.667f, 6.0f, (float)(COMB_LEN - 4u));
        float rd = (float)v.cw + (float)COMB_LEN - v.clen_now;
        uint32_t i0 = (uint32_t)rd;
        float fr = rd - (float)i0;
        float cy = ((float)comb_line[i0 & COMB_MASK] * (1.0f - fr)
                  + (float)comb_line[(i0 + 1u) & COMB_MASK] * fr) * (1.0f / WG_SCALE);
        float tap2 = (float)comb_line[(v.cw - (uint32_t)clen2) & COMB_MASK] * (1.0f / WG_SCALE);
        v.damp = dv_ftz(v.damp + (cy - v.damp) * 0.35f);
        float cin = dv_clampf(dv_dcblock(&v.wg_dc, shaped + v.damp * k.comb), -7.5f, 7.5f);
        comb_line[v.cw] = (int16_t)(cin * WG_SCALE);
        v.cw = (v.cw + 1u) & COMB_MASK;
        float voice = shaped * 0.72f + cy * (0.25f + 0.42f * k.comb) + tap2 * (0.22f * k.space);

        /* Velvety G2 sub-root that breathes smoothly around hits (or steady on KEYS) */
        v.droneamp += (drone_target - v.droneamp) * 0.0008f;
        v.pd += di; if (v.pd >= 1.0f) v.pd -= 1.0f;
        float duck = held ? 1.0f : (1.0f - 0.35f * v.hit);
        float dr = (dv_sin(v.pd) * 0.85f + dv_sin(v.pd * 2.0f) * 0.15f) * v.droneamp * 0.45f * duck;

        out[i] = dv_softclip((voice + dr) * 0.92f);
        open = v.fenv;
    }
    v.hit = dv_ftz(v.hit);
    v.fenv = dv_ftz(v.fenv);
    shown_open = open;
}

static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    float open = dv_clampf(shown_open * 1.35f, 0.0f, 1.0f);
    dv_glow(fb, cx, cy, 42.0f + open * 16.0f, DV_C_LIME, 0.30f + open * 0.65f);
    for (int r = 0; r < 12; r++) {
        float a = (float)r / 12.0f + t * 0.003f;
        float len = 7.0f + (7.0f + open * 15.0f) * dv_hash((uint32_t)r, (uint32_t)(t * 8.0f));
        float sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        dv_line(fb, cx + 30.0f * sa, cy - 30.0f * ca, cx + (30.0f + len) * sa, cy - (30.0f + len) * ca, 1.2f,
                dv_mix565(DV_C_DEEP, DV_C_LIME, 0.4f + open * 0.6f));
    }
    dv_disc(fb, cx, cy, 29.0f, DV_C_BASE);
    dv_arc(fb, cx, cy, 29.0f, 1.0f, 0.0f, 1.0f, dv_mix565(DV_C_DEEP, DV_C_TEXT, open));
    dv_arc(fb, cx, cy, 57.0f, 1.0f, 0.0f, 1.0f, DV_C_DEEP);
    for (int i = 0; i < NSLOT; i++) {
        int now = s16 < 16u && i == step_now;
        float a0 = (float)i / (float)NSLOT, note = (float)slot_note[i];
        if (note > 6.0f) note = 6.0f;
        float r = 57.0f + note * 2.8f, px = cx + r * dv_sin(a0), py = cy - r * dv_sin(a0 + 0.25f);
        if (!slot_on[i]) { dv_disc(fb, px, py, 0.8f, DV_C_LINE); continue; }
        float size = 1.5f + (float)slot_acc[i] * (2.0f / 255.0f);
        if (now) dv_glow(fb, px, py, 11.0f, DV_C_LIME, 0.95f);
        dv_disc(fb, px, py, now ? size + 1.0f : size, now ? DV_C_TEXT : (slot_note[i] ? DV_C_K3 : DV_C_LIME));
    }
}

const dv_machine_t DV_UMBRA = {
    "UMBRA", "UMBRA", 19, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
