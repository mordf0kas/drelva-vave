/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Phrase Box: hypnotic techno tension & transition engine (STNDRD / Mulero / Parker / Tozzi aesthetic).
 * Replaces cheesy laser zaps, rave sirens and harsh bitcrush with deep modular textures:
 *
 * Before the phrase line (last LEAD steps):
 *   STEAM   pressurized bandpass air + dark fifth harmonic drift climbing smoothly into the downbeat
 *   PULSE   accelerating modular clock pings (1/4 -> 1/8 -> 1/16 -> 1/32) drenched in cavern reverb
 *   AIR     filtered high-pressure condensation cutting dead cleanly on beat 1
 *   SHEPARD continuous phase-locked Shepard/octave tension sweep (zero wobble siren)
 *   RUMB    muted sub-pressure rumble pulse accelerating under the mix
 *   TUBE    resonant waveguide comb sweep settling gently on G
 * On the downbeat:
 *   THUD    deep chesty analog club-wall sub impact blooming into dark chamber decay
 *   FOG     warm dark G minor-add9 Dub Techno chord swell through a sweeping resonant lowpass
 *   PLATE   struck iron spring/plate across four tuned inharmonic modes
 * After the line (first LEAD steps):
 *   WASH    subtractive vapor release fading calmly over the bar
 *   SUB     smooth sinusoidal sub-pressure drop to G1
 *
 * Shots (DENSITY, white keys 1..16, SEQ): THUD, SONAR, PLATE, STEAM, CHORD, PULSE, TUBE, SUB.
 * Zero pew-pew zaps, zero digital aliasing: every transient blooms smoothly through a dark room. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { PHRASE, FX, LEAD, LEN_RND, RES, TONE, PITCH, TAIL, AIR, WARMTH, SHIMMER, DENSITY, EVERY, COLOR, SHOTS, NPARAM };
enum { F_STEAM = 1, F_THUD = 2, F_PULSE = 4, F_WASH = 8, F_AIR = 16, F_SHEP = 32, F_RUMB = 64, F_FOG = 128,
       F_SUB = 256, F_TUBE = 512, F_PLATE = 1024 };
#define LEAD_FX (F_STEAM | F_PULSE | F_AIR | F_SHEP | F_RUMB | F_TUBE)
#define FALL_FX (F_WASH | F_SUB)
#define VARY 0xFFFFu
#define NTYPE 14
#define NVARY 17
#define NO_STEP 0xFFFFu

static const uint16_t TYPE_MASK[NTYPE] = {
    F_THUD, F_STEAM, F_STEAM | F_THUD, F_PULSE | F_THUD, F_THUD | F_WASH, F_AIR | F_THUD, F_SHEP | F_THUD,
    F_RUMB | F_THUD, F_STEAM | F_FOG, F_THUD | F_SUB, F_TUBE | F_PLATE, F_STEAM | F_PLATE, F_STEAM | F_FOG | F_WASH, VARY};
static const char *const TYPE_NAMES[NTYPE] = {
    "THUD", "STEAM", "S+THUD", "PULSE", "WASH", "AIR", "SHEP", "RUMB", "FOG", "SUB", "TUBE", "PLATE", "ALL", "VARY"};
static const uint16_t VARIED[NVARY] = {
    F_STEAM | F_THUD, F_PULSE | F_THUD, F_THUD | F_WASH, F_STEAM | F_FOG | F_WASH, F_FOG, F_PULSE | F_FOG | F_WASH,
    F_AIR | F_THUD, F_SHEP | F_THUD, F_RUMB | F_THUD, F_STEAM | F_FOG, F_THUD | F_SUB, F_AIR | F_FOG | F_SUB,
    F_RUMB | F_THUD | F_SUB, F_TUBE | F_PLATE, F_TUBE | F_THUD | F_WASH, F_STEAM | F_PLATE, F_PULSE | F_PLATE | F_SUB};
static const int16_t PHRASE_LEN[5] = {16, 32, 64, 128, 256}, LEAD_LEN[5] = {4, 8, 16, 32, 64};
static const char *const PHRASE_NAMES[5] = {"16", "32", "64", "128", "256"};
static const char *const LEAD_NAMES[5] = {"4", "8", "16", "32", "64"};
static const char *const ON_OFF[2] = {"OFF", "ON"};
static const char *const EVERY_NAMES[3] = {"1 BAR", "2 BARS", "4 BARS"};

static const dv_param_t PARAMS[NPARAM] = {
    {"PHRASE", 0, 4, 3, PHRASE_NAMES}, {"FX", 0, NTYPE - 1, NTYPE - 1, TYPE_NAMES}, {"LEAD", 0, 4, 2, LEAD_NAMES},
    {"RNDLEN", 0, 1, 1, ON_OFF},       {"RESO", 0, 100, 55, 0},             {"TONE", 0, 100, 40, 0},
    {"PITCH", -12, 12, 0, 0},          {"TAIL", 0, 100, 68, 0},             {"AIR", 0, 100, 45, 0},
    {"WARMTH", 0, 100, 35, 0},         {"SHIMMR", 0, 100, 30, 0},           {"DENSITY", 0, 100, 45, 0},
    {"EVERY", 0, 2, 1, EVERY_NAMES},   {"COLOR", 0, 100, 62, 0},            {"LEVEL", 0, 100, 75, 0},
};
static const int8_t LAYOUT[4][4] = {{PHRASE, FX, LEAD, LEN_RND}, {RES, TONE, PITCH, TAIL}, {AIR, WARMTH, SHIMMER, -1},
                                    {DENSITY, EVERY, COLOR, SHOTS}};
static const char *const PAGES[4] = {"PHRASE", "RISE", "SHAPE", "SHOTS"};

/* 8 expressive dark techno shots: white keys 1..8 (next 8 an octave up) */
enum { S_THUD, S_SONAR, S_PLATE, S_STEAM, S_CHORD, S_PULSE, S_TUBE, S_SUB, NSHOT };
static const char *const SHOT_NAMES[NSHOT] = {"THUD", "SONAR", "PLATE", "STEAM", "CHORD", "PULSE", "TUBE", "SUB"};
static const uint8_t CANDY[6] = {S_SONAR, S_PLATE, S_STEAM, S_CHORD, S_PULSE, S_SUB};
static const float MODES[4] = {1.0f, 2.32f, 4.25f, 6.63f};
static const uint8_t OFFBEAT[7] = {2, 3, 6, 7, 10, 11, 14};
static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t PENTA[5] = {0, 3, 5, 7, 10};          /* G minor pentatonic */
static const float CHORD_OFFS[4] = {0.0f, 896.0f, 1920.0f, 3328.0f};   /* G, D, Bb+1oct, A+2oct */

#define HIT_BASE (3.0f * 1536.0f - 5.0f * 128.0f)        /* G1 (~49 Hz) */
#define OCT 1536.0f
#define FLOOR 0.00010f
#define RAMP 132.0f                                      /* ~3 ms smooth bloom, zero hard clicks */
#define TUBE_LEN 512u
#define TUBE_FAR 360.0f
static const uint16_t RV_LEN[3] = {751, 827, 293};   /* 2 combs + 1 allpass: ~3.7 KB SRAM */
#define RV_TOTAL (751 + 827 + 293)
#define RV_SCALE 4096.0f
#define RV_IDLE (5u * 44100u)

static int16_t values[NPARAM];
static volatile uint16_t step_now = NO_STEP, current = F_STEAM | F_THUD, next = F_STEAM | F_THUD;
static volatile uint8_t fire_hit;
static volatile uint16_t key_fire;
static volatile uint8_t last_shot = 0xFF;
static int lead_steps = 16;

static struct {
    float res, tone, base, boom_decay, air_decay, air_amt, warmth, pulse_decay, rumb_decay;
    float sonar_decay, plate_decay, plate_bite, body_decay, fog_decay, shots, color, shimmer;
    float rv_fb, rv_wet, shim_hz, pulse_hz;
} k;

typedef struct { float env, peak, att; } env_t;
static inline float env_run(env_t *e, float decay)
{
    if (e->att > 0.0f) { e->env += (e->peak - e->env) / e->att; e->att -= 1.0f; }
    else { e->env *= decay; if (e->env < FLOOR) e->env = 0.0f; }
    return e->env;
}
static inline void env_go(env_t *e, float peak, float att) { e->peak = peak; e->att = att; }
static inline int env_on(const env_t *e) { return e->env > 0.0f || e->att > 0.0f; }

static struct {
    float in_step, step_len;
    uint8_t half_fired;
    float boom_phase, body_phase, body_env, boom_env, boom_pitch, body_pitch, boom_up, air_env, air_target;
    float ris_ph[3], shep_phase, shep_ph2, rumb_phase, sub_phase, pulse_phase, shim_ph[2];
    float pulse_env, pulse_target, rumb_env, rumb_pitch;
    dv_svf2_t sweep, air, swell, color, pulse_bp;
    dv_rng_t noise;
    /* shots */
    env_t sonar; float sonar_hz, sonar_ph[2], sonar_mod, sonar_echo_t, sonar_echo_dt; uint8_t sonar_taps;
    env_t plate, plate_hit; float plate_hz, plate_bite, plate_ph[2]; dv_svf_t mode[4];
    float steam_t, steam_dt, steam_up, steam_ph[2]; dv_svf2_t steam_bp;
    env_t fog; float fog_t, fog_dt, fog_up, fog_ph[4]; dv_svf2_t fog_lp;
    float pseq_up, pseq_left, pseq_slot, pseq_hz, pseq_ph, pseq_env, pseq_gate;
    dv_svf2_t pseq_bp;
    float tube_p, tube_dp, tube_amp; uint32_t tube_ring, tube_w; int16_t tube_buf[TUBE_LEN];
    float drop_t, drop_dt, drop_up, drop_ph; dv_svf2_t drop_lp;
    /* dark chamber */
    uint16_t rv_pos[3]; float rv_damp[2]; dv_dcblock_t rv_dc; uint32_t rv_idle;
    /* scheduled bar off-beat shot */
    uint32_t bar_seen; int8_t plan_pos; uint8_t plan_shot, plan_up;
} v;
static int16_t rv_line[RV_TOTAL];

static uint16_t fixed_mask(void)
{
    uint16_t m = TYPE_MASK[values[FX]];
    return m == VARY ? VARIED[0] : m;
}

static int16_t fx_seen = -1, lead_seen = -1;
static void update(void)
{
    float tail = 450.0f * dv_exp2((float)values[TAIL] * 0.01f * 3.5f);      /* 450 ms .. 5.1 s */
    k.res = 15.0f + (float)values[RES] * 1.05f;
    k.tone = (float)values[TONE] * 0.01f;
    k.base = HIT_BASE + (float)values[PITCH] * 128.0f;
    k.boom_decay = dv_settle_ms(tail * 0.7f);
    k.air_decay = dv_settle_ms(tail * 0.45f);
    k.air_amt = (float)values[AIR] * 0.008f;
    k.warmth = (float)values[WARMTH] * 0.018f;
    k.pulse_decay = dv_settle_ms(55.0f);
    k.rumb_decay = dv_settle_ms(140.0f);
    k.sonar_decay = dv_settle_ms(420.0f + tail * 0.25f);
    k.plate_decay = dv_settle_ms(tail * 0.85f);
    k.plate_bite = dv_settle_ms(220.0f);
    k.body_decay = dv_settle_ms(180.0f);
    k.fog_decay = dv_settle_ms(850.0f + tail * 0.35f);
    k.rv_fb = 0.79f + (float)values[TAIL] * 0.0017f;
    k.rv_wet = 0.28f + (float)values[TAIL] * 0.0032f;
    k.shots = (float)values[SHOTS] * 0.01f;
    k.color = dv_pitch_hz(7000.0f + (float)values[COLOR] * 78.0f);         /* ~260 Hz .. 10 kHz */
    k.shimmer = (float)values[SHIMMER] * 0.0035f;
    k.shim_hz = dv_pitch_hz(k.base + 3.0f * OCT);
    k.pulse_hz = dv_pitch_hz(k.base + 3.0f * OCT + 512.0f);
    dv_svf2_set(&v.color, k.color, 18.0f);
    dv_svf2_set(&v.air, 4050.0f, 12.0f);
    dv_svf2_set(&v.pulse_bp, dv_pitch_hz(k.base + 4.0f * OCT + 512.0f), 95.0f);
    if (values[FX] != fx_seen || values[LEAD] != lead_seen) {
        fx_seen = values[FX];
        lead_seen = values[LEAD];
        current = next = fixed_mask();
        lead_steps = LEAD_LEN[values[LEAD]];
    }
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    v.noise.s = 0xC0FFEE11u;
    v.step_len = 4937.0f;
    v.plan_pos = -1;
    v.bar_seen = 0xFFFFFFFFu;
    v.rv_dc.x1 = v.rv_dc.y1 = 0.0f;
    for (unsigned i = 0; i < RV_TOTAL; i++) rv_line[i] = 0;
    for (unsigned i = 0; i < TUBE_LEN; i++) v.tube_buf[i] = 0;
    update();
}

static void reset(void) { step_now = NO_STEP; v.bar_seen = 0xFFFFFFFFu; v.plan_pos = -1; }

static void thud(float up)
{
    v.boom_phase = 0.0f;
    v.body_phase = 0.0f;
    v.boom_up = up;
    v.boom_env = v.boom_pitch = v.air_target = v.body_env = v.body_pitch = 1.0f;
}

static void fire(unsigned shot, float up)
{
    last_shot = (uint8_t)shot;
    switch (shot) {
    case S_THUD: thud(up); break;
    case S_SONAR:
        v.sonar_hz = dv_pitch_hz(k.base + 3.0f * OCT + up);                 /* G4 submarine sonar */
        v.sonar_echo_t = 0.0f;
        v.sonar_echo_dt = 1.0f / (3.0f * v.step_len);                        /* dotted-8th dub repeat */
        v.sonar_taps = 2u;
        env_go(&v.sonar, 0.85f, 320.0f);
        break;
    case S_PLATE:
        v.plate_hz = dv_pitch_hz(k.base + 2.0f * OCT + up);
        v.plate_bite = 1.0f;
        env_go(&v.plate, 0.55f, 120.0f);
        env_go(&v.plate_hit, 0.9f, 66.0f);
        for (int m = 0; m < 4; m++) dv_svf_set(&v.mode[m], v.plate_hz * MODES[m], 0.004f + 0.002f * (float)m);
        break;
    case S_STEAM: v.steam_up = up; v.steam_t = 0.0f; v.steam_dt = 1.0f / (7.0f * v.step_len); break;
    case S_CHORD:
        v.fog_up = up; v.fog_t = 0.0f; v.fog_dt = 1.0f / (10.0f * v.step_len);
        env_go(&v.fog, 0.85f, 1100.0f);                                     /* 25 ms velvet attack */
        break;
    case S_PULSE: v.pseq_up = up; v.pseq_left = 4.0f * v.step_len; v.pseq_slot = 0.0f; break;
    case S_TUBE: v.tube_p = 0.0f; v.tube_dp = 1.0f / (8.0f * v.step_len); break;
    case S_SUB: v.drop_up = up; v.drop_t = 0.0f; v.drop_dt = 1.0f / (8.0f * v.step_len); break;
    }
}

static void action(void) { fire_hit = 1; }

static void key(int note)
{
    if (note < 0) return;
    for (int i = 0; i < 16; i++)
        if (WHITE[i] == note) key_fire |= (uint16_t)(1u << i);
}

static int sounding(unsigned shot)
{
    switch (shot) {
    case S_THUD: return v.boom_env > 0.04f;
    case S_SONAR: return v.sonar.env > 0.04f;
    case S_PLATE: return v.plate.env > 0.04f;
    case S_STEAM: return v.steam_dt > 0.0f;
    case S_CHORD: return v.fog.env > 0.04f;
    case S_PULSE: return v.pseq_left > 0.0f;
    case S_TUBE: return v.tube_dp > 0.0f;
    default: return v.drop_dt > 0.0f;
    }
}

static uint32_t leds(void)
{
    uint32_t on = 0;
    unsigned s = last_shot;
    if (s < NSHOT && sounding(s)) on |= (1u << WHITE[s]) | (1u << WHITE[s + 8u]);
    return on;
}

static void pulse_hit(void)
{
    if (next & F_PULSE) {
        v.pulse_target = 1.0f;
    }
    if (next & F_RUMB) {
        v.rumb_phase = 0.0f;
        v.rumb_env = v.rumb_pitch = 1.0f;
    }
}

static int lead_now(int len) { return lead_steps < len / 2 ? lead_steps : len / 2; }

static void step(unsigned s16, float step_len)
{
    int len = PHRASE_LEN[values[PHRASE]];
    uint32_t song = dv_song_step();
    unsigned s = song % (unsigned)len;
    step_now = (uint16_t)s;
    v.in_step = 0.0f;
    v.step_len = step_len;
    if (s == 0u) {
        if (next & F_THUD) thud(0.0f);
        if (next & F_FOG) fire(S_CHORD, 0.0f);
        if (next & F_PLATE) fire(S_PLATE, 0.0f);
        if (next & F_SUB) v.sub_phase = 0.0f;
        current = next;
        if (TYPE_MASK[values[FX]] == VARY) {
            next = VARIED[dv_rng_u32(&v.noise) % NVARY];
            if (values[LEN_RND]) lead_steps = LEAD_LEN[1u + dv_rng_u32(&v.noise) % 3u];
        } else {
            next = TYPE_MASK[values[FX]];
            lead_steps = LEAD_LEN[values[LEAD]];
        }
        v.half_fired = 0;
    } else {
        int lead = lead_now(len), into = (int)s - (len - lead);
        if (into >= 0 && (next & (F_PULSE | F_RUMB))) {
            int quarter = lead / 4 ? lead / 4 : 1;
            int every = into < 2 * quarter ? 4 : into < 3 * quarter ? 2 : 1;
            if (into % every == 0) { pulse_hit(); v.half_fired = 0; }
        }
    }

    uint32_t bar = song / 16u;
    if (bar != v.bar_seen) {
        v.bar_seen = bar;
        uint32_t every = 1u << values[EVERY];
        v.plan_pos = -1;
        if (bar % every == 0u && (int)(dv_rng_u32(&v.noise) % 100u) < values[DENSITY]) {
            uint32_t r = dv_rng_u32(&v.noise);
            v.plan_pos = (int8_t)OFFBEAT[r % 7u];
            v.plan_shot = CANDY[(r >> 8) % 6u];
            v.plan_up = (uint8_t)((r >> 16) % 3u == 0u);
        }
    }
    if (v.plan_pos == (int)s16) {
        int lead = lead_now(len);
        v.plan_pos = -1;
        if (!((next & LEAD_FX) && (int)s >= len - lead) && s != 0u)
            fire(v.plan_shot, v.plan_up ? OCT : 0.0f);
    }
}

static inline float turn(float *phase, float hz)
{
    *phase += hz * (1.0f / (float)DV_FS);
    if (*phase >= 1.0f) *phase -= 1.0f;
    return *phase;
}

static inline float tri(float *phase, float hz)
{
    float p = turn(phase, hz);
    return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
}

/* dark damped chamber reverb: 2 combs + 1 unity-gain Schroeder allpass + DC block; sleeps when silent */
static float room(float in)
{
    if (in > 0.0001f || in < -0.0001f) v.rv_idle = 0;
    else if (v.rv_idle < RV_IDLE) v.rv_idle++;
    else return 0.0f;
    int16_t *line = rv_line;
    float out = 0.0f;
    for (int c = 0; c < 2; c++) {
        int16_t *at = line + v.rv_pos[c];
        float y = (float)*at * (1.0f / RV_SCALE);
        v.rv_damp[c] = dv_ftz(y * 0.52f + v.rv_damp[c] * 0.48f);       /* deep dark air absorption */
        *at = (int16_t)(dv_clampf(in + v.rv_damp[c] * k.rv_fb, -7.9f, 7.9f) * RV_SCALE);
        if (++v.rv_pos[c] >= RV_LEN[c]) v.rv_pos[c] = 0;
        out += y;
        line += RV_LEN[c];
    }
    out *= 0.5f;
    {
        int16_t *at = line + v.rv_pos[2];
        float b = (float)*at * (1.0f / RV_SCALE);
        float w = out + b * 0.5f;
        *at = (int16_t)(dv_clampf(w, -7.9f, 7.9f) * RV_SCALE);
        if (++v.rv_pos[2] >= RV_LEN[2]) v.rv_pos[2] = 0;
        out = b - w * 0.5f;
    }
    return dv_dcblock(&v.rv_dc, out);
}

/* dark hypnotic one-shot textures routed through COLOR */
static float shots(unsigned idx, float noise, float tube_lead)
{
    float bus = 0.0f;
    int ctrl = (idx & 7u) == 0u;

    /* SONAR (Luigi Tozzi submarine ping): regenerative dotted-8th dub echo + gentle fifth FM shimmer */
    if (v.sonar_taps > 0u && v.sonar_echo_dt > 0.0f) {
        v.sonar_echo_t += v.sonar_echo_dt;
        if (v.sonar_echo_t >= 1.0f) {
            v.sonar_echo_t -= 1.0f;
            float tap_gain = v.sonar_taps == 2u ? 0.56f : 0.34f;
            v.sonar_hz *= 0.994f;
            env_go(&v.sonar, tap_gain, 320.0f);
            v.sonar_taps--;
        }
    }
    if (env_on(&v.sonar)) {
        float e = env_run(&v.sonar, k.sonar_decay);
        float drift_hz = v.sonar_hz * (0.985f + 0.015f * e);
        float mod = dv_sin(turn(&v.sonar_mod, drift_hz * 1.500f));
        float p1 = dv_sin(turn(&v.sonar_ph[0], drift_hz) + 0.22f * e * mod);
        float p2 = dv_sin(turn(&v.sonar_ph[1], drift_hz * 0.502f));
        bus += (p1 * 0.68f + p2 * 0.38f) * e * 0.78f;
    }

    /* PLATE (Mike Parker iron resonator): four inharmonic metallic modes fed by damped noise */
    if (env_on(&v.plate) || env_on(&v.plate_hit)) {
        float e = env_run(&v.plate, k.plate_decay), strike = env_run(&v.plate_hit, 0.9972f) * noise;
        v.plate_bite *= k.plate_bite;
        float ring = 0.0f;
        for (int m = 0; m < 4; m++) {
            dv_svf_lp(&v.mode[m], strike);
            ring += v.mode[m].band * (1.0f - 0.18f * (float)m);
        }
        float hz = v.plate_hz, mod = dv_sin(turn(&v.plate_ph[1], hz * 1.414f));
        float fm = dv_sin(turn(&v.plate_ph[0], hz) + (0.12f + 0.45f * v.plate_bite) * mod);
        bus += dv_softclip(ring * 0.28f * (0.25f + e)) + fm * e * 0.36f;
    }

    /* STEAM (industrial vapor sweep): filtered resonant bandpass noise + soft fifth sine */
    if (v.steam_dt > 0.0f) {
        float t = v.steam_t += v.steam_dt;
        if (t >= 1.0f) { t = 1.0f; v.steam_dt = 0.0f; }
        float near = t < 0.5f ? t * 2.0f : (1.0f - t) * 2.0f, amp = near * near;
        static float s_hz = 392.0f;
        if (ctrl || t <= v.steam_dt * 1.5f) {
            s_hz = dv_pitch_hz(k.base + 3.0f * OCT + v.steam_up);
            float centre = k.base + v.steam_up + OCT * (2.2f + 3.6f * near);
            dv_svf2_set(&v.steam_bp, dv_pitch_hz(dv_clampf(centre, 0.0f, 12000.0f)), 55.0f + k.res * 0.35f);
        }
        float harm = (dv_sin(turn(&v.steam_ph[0], s_hz)) + dv_sin(turn(&v.steam_ph[1], s_hz * 1.498f))) * 0.18f;
        dv_svf2_lp(&v.steam_bp, noise + harm);
        bus += v.steam_bp.band * amp * 1.4f;
    }

    /* CHORD (Hypnus / Dub Techno G minor-add9 dark pad swell with rich resonant filter sweep) */
    if (env_on(&v.fog)) {
        float t = v.fog_t += v.fog_dt;
        if (t > 1.0f) t = 1.0f;
        float e = env_run(&v.fog, t < 0.65f ? 1.0f : k.fog_decay);
        float r = k.base + OCT + v.fog_up;
        static float fog_hz[4];
        if (ctrl || t <= v.fog_dt * 1.5f) {
            for (int j = 0; j < 4; j++) fog_hz[j] = dv_pitch_hz(r + CHORD_OFFS[j]);
            dv_svf2_set(&v.fog_lp, dv_pitch_hz(dv_clampf(r + OCT * (0.6f + 4.0f * e), 0.0f, 11500.0f)), 24.0f + k.res * 0.65f);
        }
        float x = 0.0f;
        for (int j = 0; j < 4; j++)
            x += (j == 0 ? dv_sin(turn(&v.fog_ph[j], fog_hz[j])) : tri(&v.fog_ph[j], fog_hz[j] * (1.0f + 0.002f * (float)j)) * 0.75f);
        x = dv_softclip(x * 0.52f);
        bus += dv_softclip(dv_svf2_lp(&v.fog_lp, x) * 1.75f) * e * 0.85f;
    }

    /* PULSE (modular analog 1/32 resonant FM clock burst) */
    if (v.pseq_left > 0.0f || v.pseq_env > 0.0001f) {
        if (v.pseq_left > 0.0f) {
            v.pseq_left -= 1.0f;
            if ((v.pseq_slot -= 1.0f) <= 0.0f) {
                uint32_t r = dv_rng_u32(&v.noise);
                v.pseq_slot = v.step_len * 0.5f;
                v.pseq_gate = (r % 10u) < 8u ? 1.0f : 0.0f;
                v.pseq_hz = dv_pitch_hz(k.base + 3.0f * OCT + v.pseq_up + (float)(PENTA[(r >> 5) % 5u] * 128)
                                        + (float)((r >> 8) % 2u) * OCT);
            }
            if (v.pseq_slot < v.step_len * 0.12f) v.pseq_gate = 0.0f;
        } else {
            v.pseq_gate = 0.0f;
        }
        v.pseq_env += (v.pseq_gate - v.pseq_env) * 0.032f;
        if (ctrl) dv_svf2_set(&v.pseq_bp, dv_clampf(v.pseq_hz * (0.7f + 2.4f * v.pseq_env), 120.0f, 11000.0f), 62.0f + k.res * 0.3f);
        float ping = dv_sin(turn(&v.pseq_ph, v.pseq_hz) + 0.18f * v.pseq_env * dv_sin(v.pseq_ph * 2.73f)) * 0.68f;
        dv_svf2_lp(&v.pseq_bp, ping + noise * 0.45f);
        bus += (ping * 0.55f + v.pseq_bp.band * 0.95f) * v.pseq_env * 0.88f;
    }

    /* TUBE: damped resonant waveguide sweep */
    float jp = -1.0f, amp = 0.0f;
    if (v.tube_dp > 0.0f) {
        v.tube_p += v.tube_dp;
        if (v.tube_p >= 1.0f) { v.tube_p = 1.0f; v.tube_dp = 0.0f; }
        jp = v.tube_p;
        amp = v.tube_dp > 0.0f ? jp * jp : 0.0f;
    }
    if (tube_lead >= 0.0f && tube_lead > jp) { jp = tube_lead; amp = tube_lead * tube_lead; }
    v.tube_amp += (amp - v.tube_amp) * (amp > v.tube_amp ? 0.01f : 0.004f);
    if (v.tube_amp > 0.0001f) v.tube_ring = 4096u;
    if (v.tube_ring) {
        v.tube_ring--;
        float pos = jp >= 0.0f ? jp : 1.0f;
        static float t_d = 120.0f;
        if (ctrl) t_d = TUBE_FAR * dv_exp2(-pos * 2.5f);
        float rd = (float)(v.tube_w + TUBE_LEN) - t_d;
        uint32_t i0 = (uint32_t)rd;
        float fr = rd - (float)i0;
        float y = ((float)v.tube_buf[i0 & (TUBE_LEN - 1u)] * (1.0f - fr)
                 + (float)v.tube_buf[(i0 + 1u) & (TUBE_LEN - 1u)] * fr) * (1.0f / 4096.0f);
        float in = noise * v.tube_amp * 0.24f;
        v.tube_buf[v.tube_w & (TUBE_LEN - 1u)] = (int16_t)(dv_clampf(in + y * 0.80f, -1.8f, 1.8f) * 4096.0f);
        v.tube_w = (v.tube_w + 1u) & (TUBE_LEN - 1u);
        bus += dv_softclip((y + in) * 1.6f);
    }

    /* SUB DROP: smooth pressure glide two octaves down to G1 */
    if (v.drop_dt > 0.0f) {
        float t = v.drop_t += v.drop_dt;
        if (t >= 1.0f) { t = 1.0f; v.drop_dt = 0.0f; }
        float fade = 1.0f - t, a = t < 0.04f ? t * (1.0f / 0.04f) : fade * dv_sqrt(fade);
        static float d_hz = 49.0f;
        if (ctrl || t <= v.drop_dt * 1.5f) {
            d_hz = dv_pitch_hz(k.base + v.drop_up + 2.0f * OCT * fade * fade);
            dv_svf2_set(&v.drop_lp, dv_pitch_hz(k.base + v.drop_up + OCT * (6.2f - 4.4f * t)), 35.0f);
        }
        bus += (dv_sin(turn(&v.drop_ph, d_hz)) * 0.85f + dv_svf2_lp(&v.drop_lp, noise) * 0.3f) * a;
    }

    if (values[COLOR] < 100) bus = dv_svf2_lp(&v.color, bus);
    return bus * k.shots;
}

static void render(float *out, unsigned n)
{
    int len = PHRASE_LEN[values[PHRASE]], lead = lead_now(len);
    float inv_step = v.step_len > 1.0f ? 1.0f / v.step_len : 0.0002f;
    float inv_lead = lead > 0 ? 1.0f / (float)lead : 1.0f;
    unsigned s = step_now;
    if (fire_hit) { fire_hit = 0; fire(CANDY[dv_rng_u32(&v.noise) % 6u], 0.0f); }
    uint16_t keys = key_fire;
    if (keys) {
        key_fire = 0;
        for (unsigned i = 0; i < 16u; i++)
            if (keys & (1u << i)) fire(i & 7u, i >= 8u ? OCT : 0.0f);
    }
    for (unsigned i = 0; i < n; i++) {
        int ctrl = (i & 7u) == 0u;
        float mix = 0.0f, noise = dv_rng_bipolar(&v.noise);
        float frac = v.in_step * inv_step;
        if (frac > 0.9999f) frac = 0.9999f;
        v.in_step += 1.0f;

        float lead_p = -1.0f, fall_p = -1.0f;
        if (s != NO_STEP && dv_is_playing()) {
            if ((next & LEAD_FX) && (int)s >= len - lead) lead_p = ((float)((int)s - (len - lead)) + frac) * inv_lead;
            if ((current & FALL_FX) && (int)s < lead) fall_p = 1.0f - ((float)s + frac) * inv_lead;
            if (lead_p >= 0.0f && (next & (F_PULSE | F_RUMB)) && (int)s >= len - 2 && frac >= 0.5f && !v.half_fired) {
                v.half_fired = 1;
                pulse_hit();
            }
        }
        float rise = lead_p >= 0.0f && (next & F_STEAM) ? lead_p : -1.0f;
        float fall = fall_p >= 0.0f && (current & F_WASH) ? fall_p : -1.0f;

        /* STEAM / WASH: resonant bandpass noise + driven fifth harmonic cluster */
        if (rise >= 0.0f || fall >= 0.0f) {
            float p = rise >= 0.0f ? rise : fall;
            static float sw_hz = 196.0f;
            if (ctrl) {
                dv_svf2_set(&v.sweep, dv_pitch_hz(dv_clampf(5900.0f + p * 7400.0f, 0.0f, 13400.0f)), 28.0f + k.res * 0.72f);
                sw_hz = dv_pitch_hz(dv_clampf(k.base + 2.0f * OCT + p * 1.5f * OCT, 0.0f, 11000.0f));
            }
            float hcluster = (tri(&v.ris_ph[0], sw_hz) + tri(&v.ris_ph[1], sw_hz * 1.498f) * 0.75f
                            + dv_sin(turn(&v.ris_ph[2], sw_hz * 2.004f)) * 0.55f) * 0.45f;
            float src = noise * (1.0f - k.tone * 0.65f) + hcluster * (0.28f + k.tone * 0.85f);
            float y = dv_softclip((dv_svf2_lp(&v.sweep, src) * 0.35f + v.sweep.band * 0.82f) * 1.35f);
            mix += y * p * p * 0.66f;
        }

        /* PULSE rhythmic tension pings (smoothed attack) */
        if (v.pulse_env > 0.0f || v.pulse_target > 0.0f) {
            v.pulse_env += (v.pulse_target - v.pulse_env) * 0.045f;
            v.pulse_target *= k.pulse_decay;
            if (v.pulse_target < FLOOR) v.pulse_target = 0.0f;
            if (v.pulse_env < FLOOR && v.pulse_target == 0.0f) v.pulse_env = 0.0f;
            float p1 = dv_sin(turn(&v.pulse_phase, k.pulse_hz));
            dv_svf2_lp(&v.pulse_bp, noise);
            mix += (p1 * 0.4f + v.pulse_bp.band * 0.8f) * v.pulse_env * (lead_p >= 0.0f ? 0.35f + lead_p * 0.6f : 0.7f);
        }

        /* AIR swell: clean high-passed air pressure cutting on step 1 */
        if (lead_p >= 0.0f && (next & F_AIR)) {
            float n2 = dv_rng_bipolar(&v.noise);
            if (ctrl) dv_svf2_set(&v.swell, dv_pitch_hz(13400.0f - lead_p * 3600.0f), k.res * 0.35f);
            mix += dv_clampf(dv_svf2_hp(&v.swell, n2), -1.0f, 1.0f) * lead_p * lead_p * lead_p * 0.22f;
        }

        /* SHEPARD harmonic riser: own phase pair (zero clash with STEAM/SHIMMER) */
        if (lead_p >= 0.0f && (next & F_SHEP)) {
            float u = lead_p, u2 = (u + 0.5f) > 1.0f ? u - 0.5f : u + 0.5f;
            float env1 = dv_sin(u * 0.5f), env2 = dv_sin(u2 * 0.5f);
            static float sh1 = 196.0f, sh2 = 392.0f;
            if (ctrl) {
                sh1 = dv_pitch_hz(k.base + 2.0f * OCT + u * 2.0f * OCT);
                sh2 = dv_pitch_hz(k.base + 2.0f * OCT + u2 * 2.0f * OCT);
            }
            float w = dv_sin(turn(&v.shep_phase, sh1)) * env1 + dv_sin(turn(&v.shep_ph2, sh2)) * env2 * 0.65f;
            mix += w * (0.14f + 0.28f * u);
        }

        /* RUMB: low-passed dark muted club rumble pulse */
        if (v.rumb_env > 0.0f) {
            v.rumb_pitch *= 0.996f;
            static float r_hz = 49.0f;
            if (ctrl) r_hz = dv_pitch_hz(dv_clampf(k.base + 256.0f + v.rumb_pitch * OCT, 0.0f, 4000.0f));
            v.rumb_env *= k.rumb_decay;
            if (v.rumb_env < FLOOR) v.rumb_env = 0.0f;
            mix += dv_softclip(dv_sin(turn(&v.rumb_phase, r_hz)) * 1.3f) * v.rumb_env * (lead_p >= 0.0f ? 0.3f + 0.55f * lead_p : 0.7f);
        }

        /* SUB after-line drop */
        if (fall_p >= 0.0f && (current & F_SUB)) {
            static float sub_hz = 49.0f;
            if (ctrl) sub_hz = dv_pitch_hz(dv_clampf(k.base + v.boom_up - (1.0f - fall_p) * OCT, 0.0f, 8000.0f));
            mix += dv_sin(turn(&v.sub_phase, sub_hz)) * fall_p * fall_p * 0.38f;
        }

        /* THUD: deep warm analog sub + filtered air bloom (smoothed air onset) */
        if (v.boom_env > 0.0f || v.air_env > 0.0f || v.air_target > 0.0f) {
            v.boom_pitch *= 0.9982f;
            v.body_pitch *= 0.9958f;
            static float b_hz = 49.0f, bd_hz = 98.0f;
            if (ctrl) {
                b_hz = dv_pitch_hz(dv_clampf(k.base + v.boom_up + v.boom_pitch * 2.2f * OCT, 0.0f, 8000.0f));
                bd_hz = dv_pitch_hz(dv_clampf(k.base + v.boom_up + OCT + v.body_pitch * 1.4f * OCT, 0.0f, 8000.0f));
            }
            v.boom_env *= k.boom_decay;
            v.air_env += (v.air_target - v.air_env) * 0.045f;
            v.air_target *= k.air_decay;
            v.body_env *= k.body_decay;
            float hp = dv_clampf(dv_svf2_hp(&v.air, noise), -1.0f, 1.0f);
            float x = dv_sin(turn(&v.boom_phase, b_hz)) * v.boom_env
                    + dv_sin(turn(&v.body_phase, bd_hz)) * v.body_env * 0.55f
                    + hp * k.air_amt * v.air_env * 0.7f;
            mix += dv_softclip(x * (1.15f + k.warmth * 0.7f));
            if (v.boom_env < FLOOR) v.boom_env = 0.0f;
            if (v.air_target < FLOOR) v.air_target = 0.0f;
            if (v.air_env < FLOOR && v.air_target == 0.0f) v.air_env = 0.0f;
        }

        float bus = shots(i, noise, lead_p >= 0.0f && (next & F_TUBE) ? lead_p : -1.0f);
        mix += bus;

        /* SHIMMER + cavern dark room (own dedicated oscillators) */
        float sh = 0.0f;
        if (k.shimmer > 0.001f) {
            sh = (dv_sin(turn(&v.shim_ph[0], k.shim_hz)) + dv_sin(turn(&v.shim_ph[1], k.shim_hz * 1.498f)) * 0.5f) * k.shimmer;
        }
        float wet = room(mix * 0.34f + bus * 0.30f + sh * (mix > 0.0f ? mix : -mix));
        mix += wet * k.rv_wet;
        out[i] = dv_softclip(mix);
    }
}

static char *put(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *put_number(char *p, int value)
{
    char tmp[6];
    int n = 0;
    do { tmp[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (n) *p++ = tmp[--n];
    return p;
}

/* sonar radar fitted cleanly inside the 232x127 stage */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    char text[64], *p = text;
    int len = PHRASE_LEN[values[PHRASE]], s = step_now == NO_STEP || s16 >= 16u ? 0 : step_now, lead = lead_now(len);
    float cx = (float)x + 68.0f, cy = (float)y + (float)h * 0.53f, R = 50.0f;
    float done = s16 < 16u ? ((float)s + dv_step_phase()) / (float)len : 0.0f, boom = dv_clampf(v.boom_env, 0.0f, 1.0f);
    for (int r = 1; r <= 3; r++) dv_arc(fb, cx, cy, R * (float)r / 3.0f, 1.0f, 0.0f, 1.0f, DV_C_PANEL);
    float la = (float)(len - lead) / (float)len;
    dv_arc(fb, cx, cy, R, 2.5f, la, 1.0f, DV_C_LINE);
    for (int k2 = 0; k2 < 8; k2++) {
        float a = done - (float)k2 * 0.014f, sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        dv_line(fb, cx, cy, cx + R * sa, cy - R * ca, k2 == 0 ? 1.8f : 1.0f,
                dv_mix565(DV_C_BASE, done >= la ? DV_C_K4 : DV_C_LIME, 1.0f - (float)k2 * 0.12f));
    }
    unsigned shot = last_shot;
    if (shot < NSHOT && sounding(shot)) {
        float a = done, bx = cx + R * 0.7f * dv_sin(a), by = cy - R * 0.7f * dv_sin(a + 0.25f);
        dv_glow(fb, bx, by, 12.0f, DV_C_K2, 0.85f);
        dv_arc(fb, bx, by, 8.0f, 1.5f, 0.0f, 1.0f, DV_C_TEXT);
    }
    dv_glow(fb, cx, cy, 10.0f + boom * 20.0f, DV_C_LIME, 0.25f + boom * 0.7f);
    uint16_t m = next;
    if (m & F_STEAM) p = put(p, "STEAM ");
    if (m & F_PULSE) p = put(p, "PULSE ");
    if (m & F_AIR) p = put(p, "AIR ");
    if (m & F_SHEP) p = put(p, "SHEP ");
    if (m & F_RUMB) p = put(p, "RUMB ");
    if (m & F_TUBE) p = put(p, "TUBE ");
    if (m & F_THUD) p = put(p, "THUD ");
    if (m & F_FOG) p = put(p, "FOG ");
    if (m & F_PLATE) p = put(p, "PLATE ");
    if (m & F_WASH) p = put(p, "WASH ");
    if (m & F_SUB) p = put(p, "SUB ");
    *p = 0;
    dv_text(fb, DV_FONT_SMALL, x + 2, y + 2, 0, text, boom > 0.3f ? DV_C_TEXT : DV_C_LIME);
    p = put_number(text, s + 1); *p = 0;
    dv_text(fb, DV_FONT_LARGE, x + w - 4, y + (int)((float)h * 0.28f), 2, text, DV_C_TEXT);
    p = put(text, "OF "); p = put_number(p, len); *p = 0;
    dv_text(fb, DV_FONT_SMALL, x + w - 4, y + (int)((float)h * 0.28f) + 30, 2, text, DV_C_DIM);
    dv_text(fb, DV_FONT_SMALL, x + w - 4, y + h - 18, 2, shot < NSHOT ? SHOT_NAMES[shot] : "STEP",
            shot < NSHOT && sounding(shot) ? DV_C_K2 : DV_C_FAINT);
}

const dv_machine_t DV_PHRASE_BOX = {
    "PHRASE BOX", "PHRASE", 2, NPARAM, 4, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render, action, key,
    visual, leds, 0,
};
