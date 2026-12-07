/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Liga ("alloy" rev 2): dark, hypnotic underground techno voice (STNDRD / Mulero / Parker / Tozzi).
 * Slimmed ECHO_LEN to 2048u (4 KB SRAM with bitmask wrap), strengthened fundamental sub weight,
 * fast 10ms modular pitch punch, driven liquid resonant SVF, and polymetric 5/7 timbre drift.
 * Home: G3 (196 Hz), follows dv_song_step() & dv_chord_shift(). */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSLOT 16
#define ECHO_LEN 2048u
#define ECHO_MASK (ECHO_LEN - 1u)
enum { ALLOY, RESO, FOLD, DECAY, ENV, DRIFT, ECHO, LENGTH, SEED, TENSION, DENSITY, ACCENT, NPARAM };
enum { PAGE_LIGA, PAGE_MOTION, PAGE_LINE, NPAGE };

static const dv_param_t PARAMS[NPARAM] = {
    {"ALLOY", 0, 100, 40, 0},  {"RESO", 0, 100, 56, 0},   {"FOLD", 0, 100, 32, 0},    {"DECAY", 0, 100, 46, 0},
    {"ENV", 0, 100, 52, 0},    {"DRIFT", 0, 100, 52, 0},  {"ECHO", 0, 100, 45, 0},    {"LENGTH", 3, 16, 11, 0},
    {"SEED", 0, 127, 14, 0},   {"TENSION", 0, 100, 42, 0},{"DENSITY", 4, 16, 11, 0},  {"ACCENT", 0, 100, 65, 0},
};
static const int8_t LAYOUT[NPAGE][4] = {
    {ALLOY, RESO, FOLD, DECAY},
    {ENV, DRIFT, ECHO, LENGTH},
    {SEED, TENSION, DENSITY, ACCENT},
};
static const char *const PAGES[NPAGE] = {"LIGA", "MOTION", "LINE"};

static const int8_t TENSE[8] = {0, 1, -1, 7, 3, -5, 2, -2};

static int16_t values[NPARAM];
static int16_t echo_buf[ECHO_LEN];
static volatile int8_t transpose;
static volatile uint8_t step_now = 0xFFu, held;
static volatile uint8_t slot_on[NSLOT], slot_acc[NSLOT];
static volatile int8_t slot_note[NSLOT];
static volatile uint8_t lane5[5], lane7[7];
static volatile uint8_t pos5, pos7;
static volatile float shown_env, shown_mod;

static struct {
    float ratio, fb, reso, fold, decay, mdecay, pdecay, env, drift, echo, echo_fb;
} k;
static struct {
    float pc, ps, pm, pitch, shift, env, menv, penv, amp, target_amp, mod_a, mod_b;
    float echo_lp, step_len, atk, sus_decay, f0, ratio;
    uint32_t ew;
    dv_svf2_t svf;
    dv_dcblock_t echo_dc;
} v;

static void generate(void)
{
    dv_rng_t rng = {0x6A09E667u ^ ((uint32_t)values[SEED] * 2654435761u)};
    uint8_t on[NSLOT], acc[NSLOT];
    int8_t note[NSLOT];
    for (int i = 0; i < NSLOT; i++) {
        on[i] = 1;
        note[i] = 0;
        acc[i] = (uint8_t)(70u + dv_rng_u32(&rng) % 120u);
    }
    for (int n = NSLOT - values[DENSITY], tries = 0; n > 0 && tries < 64; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSLOT - 1u));
        if (on[at]) { on[at] = 0; n--; }
    }
    uint32_t tension = (uint32_t)values[TENSION] * 655u;
    for (int at = 1; at < NSLOT; at++) {
        if (!on[at]) continue;
        uint32_t r = dv_rng_u32(&rng);
        if ((r & 0xFFFFu) < tension) note[at] = TENSE[(r >> 16) % 8u];
    }
    acc[0] = 255;
    for (int n = 0; n < 3; n++) acc[1 + dv_rng_u32(&rng) % (NSLOT - 1u)] = (uint8_t)(205u + dv_rng_u32(&rng) % 51u);
    for (int i = 0; i < NSLOT; i++) { slot_on[i] = on[i]; slot_note[i] = note[i]; slot_acc[i] = acc[i]; }
    for (int i = 0; i < 5; i++) lane5[i] = (uint8_t)(dv_rng_u32(&rng) & 255u);
    for (int i = 0; i < 7; i++) lane7[i] = (uint8_t)(dv_rng_u32(&rng) & 255u);
}

static void update(void)
{
    float al = (float)values[ALLOY] * 0.01f;
    if (al < 0.35f) {
        float u = al / 0.35f;
        k.ratio = 1.0f + u * 0.4142f;
        k.fb = 0.28f + u * 0.38f;
    } else if (al < 0.70f) {
        float u = (al - 0.35f) / 0.35f;
        k.ratio = 1.4142f + u * (2.732f - 1.4142f);
        k.fb = 0.66f - u * 0.25f;
    } else {
        float u = (al - 0.70f) / 0.30f;
        k.ratio = 2.732f + u * (3.14159f - 2.732f);
        k.fb = 0.41f + u * 0.44f;
    }
    k.reso = (float)values[RESO] * 0.01f;
    k.fold = (float)values[FOLD] * 0.01f;
    float ms = 25.0f * dv_exp2((float)values[DECAY] * 0.047f);
    k.decay = dv_settle_ms(ms);
    k.mdecay = dv_settle_ms(16.0f + ms * 0.32f);
    k.pdecay = dv_settle_ms(9.5f);
    k.env = (float)values[ENV] * 0.01f;
    k.drift = (float)values[DRIFT] * 0.01f;
    k.echo = (float)values[ECHO] * 0.0058f;
    k.echo_fb = 0.18f + (float)values[ECHO] * 0.0048f;
    generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    held = 0;
    v.pc = v.ps = v.pm = v.pitch = v.shift = v.env = v.menv = v.penv = v.amp = v.target_amp = 0.0f;
    v.mod_a = v.mod_b = v.echo_lp = 0.0f;
    v.atk = dv_settle_ms(2.0f);
    v.sus_decay = dv_settle_ms(340.0f);
    v.f0 = 196.0f;
    v.ratio = 1.0f;
    v.echo_dc.x1 = v.echo_dc.y1 = 0.0f;
    v.step_len = 5000.0f;
    v.ew = 0;
    for (unsigned i = 0; i < ECHO_LEN; i++) echo_buf[i] = 0;
    v.svf.low = v.svf.band = 0.0f;
    update();
}

static void reset(void) { step_now = 0xFFu; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 1) & 127); generate(); }
static void key(int note)
{
    if (note >= 0) transpose = (int8_t)dv_clampf((float)(note - 14), -12.0f, 12.0f);
}
static uint32_t leds(void) { return 1u << (14 + transpose); }

static void trigger(float semi, float acc, float la, float lb)
{
    float a = 1.0f - 0.76f * (1.0f - acc) * ((float)values[ACCENT] * 0.01f);
    v.pitch = semi;
    v.target_amp = a;
    v.env = a;
    v.menv = a;
    v.penv = held ? 0.0f : a;
    v.mod_a = la;
    v.mod_b = lb;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    if (step_len > 100.0f) v.step_len = step_len;
    if (dv_keys_on(&DV_LIGA)) return;
    uint32_t ss = dv_song_step();
    unsigned slot = ss % (unsigned)values[LENGTH];
    unsigned p5 = ss % 5u, p7 = ss % 7u;
    step_now = (uint8_t)slot;
    pos5 = (uint8_t)p5;
    pos7 = (uint8_t)p7;
    if (slot_on[slot]) {
        float la = (float)lane5[p5] * (1.0f / 255.0f);
        float lb = (float)lane7[p7] * (1.0f / 255.0f);
        trigger((float)(slot_note[slot] + transpose), (float)slot_acc[slot] * (1.0f / 255.0f), la, lb);
    }
}

static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (on) trigger((float)semi, 1.0f, 0.5f, 0.5f);
}

static void render(float *out, unsigned n)
{
    float sh_c = 1.0f - dv_exp2((float)n * (-0.0045f));
    v.shift += ((float)dv_chord_shift() - v.shift) * sh_c;
    float d_samp = dv_clampf(v.step_len * 0.375f, 450.0f, (float)(ECHO_LEN - 4u));
    uint32_t d_int = (uint32_t)d_samp;
    uint32_t d_tap2 = (d_int * 618u) / 1000u;           /* golden-ratio second tap: zero metallic comb mode */
    float decay_now = held ? v.sus_decay : k.decay;
    float peak = 0.0f;
    float drift_a = (v.mod_a - 0.5f) * k.drift;
    float drift_b = (v.mod_b - 0.5f) * k.drift;
    const float inv_fs = 1.0f / (float)DV_FS;

    for (unsigned i = 0; i < n; i++) {
        v.amp += (v.target_amp - v.amp) * (1.0f - v.atk);
        if (!held) v.target_amp *= decay_now;
        else v.target_amp *= 0.99992f;
        v.env *= k.decay;
        v.menv *= k.mdecay;
        v.penv *= k.pdecay;

        if ((i & 7u) == 0u) {
            float semi = v.pitch + v.shift + k.env * 4.5f * v.penv + drift_a * 0.30f;
            v.f0 = 196.0f * dv_exp2(semi * (1.0f / 12.0f));  /* G3 */
            v.ratio = k.ratio * (1.0f + drift_a * 0.25f);
            float cut_hz = v.f0 * (2.15f + 5.8f * k.env * v.menv + 2.8f * (0.5f + drift_a) + 2.0f * k.reso);
            cut_hz = dv_clampf(cut_hz, 120.0f, 12500.0f);
            dv_svf2_set(&v.svf, cut_hz, k.reso * 105.0f);
        }
        float dpc = v.f0 * inv_fs;
        float dpm = v.f0 * v.ratio * inv_fs;
        v.pc += dpc; if (v.pc >= 1.0f) v.pc -= 1.0f;
        v.ps += dpc * 0.5f; if (v.ps >= 1.0f) v.ps -= 1.0f;
        v.pm += dpm; if (v.pm >= 1.0f) v.pm -= 1.0f;

        /* self-feedback modulator + through-zero FM + grounding G3 fundamental & true sub-octave */
        float mod = dv_sin(v.pm + k.fb * 0.16f * dv_sin(v.pm * 2.0f));
        float fm_idx = (0.14f + k.fold * 0.65f + drift_b * 0.32f) * (0.28f + 0.72f * v.menv);
        float fund = dv_sin(v.pc);
        float car = dv_sin(v.pc + mod * fm_idx);
        float sub = dv_sin(v.ps + 0.08f * mod) * (held ? 0.14f : 0.28f);
        float raw = car * 0.85f + sub;
        if (k.fold > 0.02f) {
            float fg = 1.0f + (k.fold * 1.65f + k.env * 0.85f * v.menv) * (0.45f + 0.55f * v.amp);
            raw = raw * fg - 0.30f * k.fold * dv_sin(raw * fg * 0.48f);
            raw = dv_softclip(raw * 0.80f);
        }
        float dry = raw * v.amp;

        float lp = dv_svf2_lp(&v.svf, dry), bp = v.svf.band;
        float voice = dv_softclip(lp * (1.02f - 0.32f * k.reso) + bp * (0.62f * k.reso + 0.12f) + fund * v.amp * 0.38f);

        /* bitmasked dark metallic micro-chamber with DC blocker (zero % ops) */
        uint32_t r1 = (v.ew + ECHO_LEN - d_int) & ECHO_MASK;
        uint32_t r2 = (v.ew + ECHO_LEN - d_tap2) & ECHO_MASK;
        float e1 = (float)echo_buf[r1] * (1.0f / 24576.0f);
        float e2 = (float)echo_buf[r2] * (1.0f / 24576.0f);
        float wet = e1 * 0.62f + e2 * 0.38f;
        v.echo_lp = dv_ftz(v.echo_lp + (wet - v.echo_lp) * 0.25f);
        float fb_in = dv_softclip(dv_dcblock(&v.echo_dc, (voice * 0.72f + v.echo_lp * k.echo_fb) * 0.92f));
        echo_buf[v.ew] = (int16_t)(dv_clampf(fb_in, -1.2f, 1.2f) * 24576.0f);
        v.ew = (v.ew + 1u) & ECHO_MASK;

        float mix = dv_softclip((voice * 0.88f + v.echo_lp * k.echo) * 0.84f);
        out[i] = mix;
        float a = mix < 0.0f ? -mix : mix;
        if (a > peak) peak = a;
    }
    v.amp = dv_ftz(v.amp);
    v.env = dv_ftz(v.env);
    v.menv = dv_ftz(v.menv);
    v.penv = dv_ftz(v.penv);
    shown_env = dv_clampf(v.env, 0.0f, 1.0f);
    shown_mod = dv_clampf(peak * 1.8f, 0.0f, 1.0f);
}

static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f;
    float al = (float)values[ALLOY] * 0.01f, fd = (float)values[FOLD] * 0.01f;
    float env = shown_env;
    float drift_ph = dv_song_cycle(32);
    dv_glow(fb, cx, cy, 20.0f + env * 18.0f, DV_C_K2, 0.22f + env * 0.55f);

    const int pts = 48;
    float lobes = (float)(2 + (int)(al * 3.5f + 0.5f));
    float lx = 0.0f, ly = 0.0f;
    for (int i = 0; i <= pts; i++) {
        float u = (float)i / (float)pts;
        float r = 21.0f + 11.0f * env + (6.0f + 9.0f * fd) * dv_sin(u * lobes + drift_ph);
        float px = cx + r * dv_sin(u), py = cy - r * dv_sin(u + 0.25f);
        if (i > 0) dv_line(fb, lx, ly, px, py, 1.5f, i & 1 ? DV_C_K2 : DV_C_K3);
        lx = px; ly = py;
    }

    for (int i = 0; i < 5; i++) {
        float a = (float)i / 5.0f, rr = 37.0f + (float)lane5[i] * (5.0f / 255.0f);
        int on = i == pos5 && s16 < 16u;
        float nx = cx + rr * dv_sin(a), ny = cy - rr * dv_sin(a + 0.25f);
        if (on) dv_glow(fb, nx, ny, 7.0f, DV_C_LIME, 0.7f);
        dv_disc(fb, nx, ny, on ? 2.6f : 1.4f, on ? DV_C_LIME : DV_C_LINE);
    }
    for (int i = 0; i < 7; i++) {
        float a = (float)i / 7.0f + 0.05f, rr = 44.0f + (float)lane7[i] * (4.0f / 255.0f);
        int on = i == pos7 && s16 < 16u;
        float nx = cx + rr * dv_sin(a), ny = cy - rr * dv_sin(a + 0.25f);
        if (on) dv_glow(fb, nx, ny, 7.0f, DV_C_K3, 0.7f);
        dv_disc(fb, nx, ny, on ? 2.4f : 1.3f, on ? DV_C_K3 : DV_C_FAINT);
    }

    dv_arc(fb, cx, cy, 53.0f, 1.0f, 0.0f, 1.0f, DV_C_PANEL);
    for (int i = 0; i < NSLOT; i++) {
        int now = s16 < 16u && i == step_now;
        float a0 = (float)i / (float)NSLOT, sa = dv_sin(a0), ca = dv_sin(a0 + 0.25f);
        if (i >= values[LENGTH] || !slot_on[i]) {
            dv_disc(fb, cx + 53.0f * sa, cy - 53.0f * ca, 1.0f, i < values[LENGTH] ? DV_C_LINE : DV_C_PANEL);
            continue;
        }
        float len = 3.0f + (float)slot_acc[i] * (4.0f / 255.0f);
        uint16_t c = now ? DV_C_TEXT : (slot_note[i] ? DV_C_K3 : DV_C_K2);
        dv_line(fb, cx + 51.0f * sa, cy - 51.0f * ca, cx + (51.0f + len) * sa, cy - (51.0f + len) * ca, now ? 2.4f : 1.4f, c);
        if (now) dv_glow(fb, cx + 53.0f * sa, cy - 53.0f * ca, 7.0f, DV_C_K2, 0.85f);
    }
}

const dv_machine_t DV_LIGA = {
    "LIGA", "LIGA", 21, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
