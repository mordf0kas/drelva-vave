/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Phrase Box: an FX box. It counts phrases and plays a transition at every phrase line, the way
 * hypnotic techno marks its 64 and 128 step sections, and between the lines it drops sci-fi shots
 * (metal, laser, alien, data, sonar) on the off-beats. Every shot is also a pad on the keys.
 *
 * Before the phrase line (the last LEAD steps):
 *   Rise   a noise + detuned saw riser, filter opening
 *   Roll   a snare-style noise roll: 1/4, 1/8, 1/16, then 1/32 in the last two steps
 *   Swell  a reverse cymbal: bright noise that grows and stops dead on the downbeat
 *   Siren  a rave siren: a sine wobbling faster and higher
 *   Kicks  a kick roll on the same accelerating grid, its pitch climbing
 *   Jet    noise through a comb whose delay shrinks: a flanged whoosh that lands on G
 * On the downbeat:
 *   Hit    an impact: sub boom with a pitch drop, noise crash, click
 *   Zap    a dub laser: an FM tone that rises in, then drops four octaves, its bite fading
 *   Metal  a struck plate: inharmonic FM and ring partials through a resonant band, long tail
 * After it (the first LEAD steps of the new phrase):
 *   Down   a downlifter: the riser played backwards
 *   Sub    a sub drop: a low sine gliding down an octave and fading
 * FX picks a fixed combination, or VARY picks a new one (and a new length) for every phrase.
 *
 * Shots (DENSITY, the keys, SEQ): Hit, Zap, Metal, Laser (a chirp with dub repeats), Alien (ring
 * modulation that talks), Data (crushed bleeps on 1/64s), Jet, Sonar (a ping with repeats). Every
 * envelope rises in and no oscillator restarts, so nothing clicks. Everything pitched sits on G.
 *
 * Ported from the Drelvarom program; the tempo comes from the instrument's clock. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { PHRASE, FX, LEAD, LEN_RND, RES, TONE, PITCH, TAIL, CRASH, DRIVE, CRUSH, DENSITY, EVERY, COLOR, SHOTS, NPARAM };
enum { F_RISE = 1, F_HIT = 2, F_ROLL = 4, F_DOWN = 8, F_SWELL = 16, F_SIREN = 32, F_KICKS = 64, F_ZAP = 128, F_SUB = 256,
       F_JET = 512, F_METAL = 1024 };
#define LEAD_FX (F_RISE | F_ROLL | F_SWELL | F_SIREN | F_KICKS | F_JET)   /* before the 1 */
#define FALL_FX (F_DOWN | F_SUB)                                          /* after the 1 */
#define VARY 0xFFFFu
#define NTYPE 14
#define NVARY 17
#define NO_STEP 0xFFFFu

static const uint16_t TYPE_MASK[NTYPE] = {
    F_HIT, F_RISE, F_RISE | F_HIT, F_ROLL | F_HIT, F_HIT | F_DOWN, F_SWELL | F_HIT, F_SIREN | F_HIT,
    F_KICKS | F_HIT, F_RISE | F_ZAP, F_HIT | F_SUB, F_JET | F_METAL, F_RISE | F_METAL, F_RISE | F_HIT | F_DOWN, VARY};
static const char *const TYPE_NAMES[NTYPE] = {
    "HIT", "RISE", "R+HIT", "ROLL", "DOWN", "SWELL", "SIREN", "KICKS", "ZAP", "SUB", "JET", "METAL", "ALL", "VARY"};
static const uint16_t VARIED[NVARY] = {
    F_RISE | F_HIT, F_ROLL | F_HIT, F_HIT | F_DOWN, F_RISE | F_HIT | F_DOWN, F_HIT, F_ROLL | F_HIT | F_DOWN,
    F_SWELL | F_HIT, F_SIREN | F_HIT, F_KICKS | F_HIT, F_RISE | F_ZAP, F_HIT | F_SUB, F_SWELL | F_ZAP | F_SUB,
    F_KICKS | F_HIT | F_SUB, F_JET | F_METAL, F_JET | F_HIT | F_DOWN, F_RISE | F_METAL, F_ROLL | F_METAL | F_SUB};
static const int16_t PHRASE_LEN[5] = {16, 32, 64, 128, 256}, LEAD_LEN[5] = {4, 8, 16, 32, 64};
static const char *const PHRASE_NAMES[5] = {"16", "32", "64", "128", "256"};
static const char *const LEAD_NAMES[5] = {"4", "8", "16", "32", "64"};
static const char *const ON_OFF[2] = {"OFF", "ON"};
static const char *const EVERY_NAMES[3] = {"1 BAR", "2 BARS", "4 BARS"};

static const dv_param_t PARAMS[NPARAM] = {
    {"PHRASE", 0, 4, 3, PHRASE_NAMES}, {"FX", 0, NTYPE - 1, NTYPE - 1, TYPE_NAMES}, {"LEAD", 0, 4, 2, LEAD_NAMES},
    {"RNDLEN", 0, 1, 1, ON_OFF},       {"RESO", 0, 100, 45, 0},             {"TONE", 0, 100, 35, 0},
    {"PITCH", -12, 12, 0, 0},          {"TAIL", 0, 100, 55, 0},             {"CRASH", 0, 100, 60, 0},
    {"DRIVE", 0, 100, 40, 0},          {"CRUSH", 0, 100, 0, 0},             {"DENSITY", 0, 100, 45, 0},
    {"EVERY", 0, 2, 1, EVERY_NAMES},   {"COLOR", 0, 100, 85, 0},            {"SHOTS", 0, 100, 70, 0},
};
static const int8_t LAYOUT[4][4] = {{PHRASE, FX, LEAD, LEN_RND}, {RES, TONE, PITCH, TAIL}, {CRASH, DRIVE, CRUSH, -1},
                                    {DENSITY, EVERY, COLOR, SHOTS}};
static const char *const PAGES[4] = {"PHRASE", "RISE", "HIT", "SHOTS"};

/* the shots: the eight white keys from the left, the next eight the same an octave up */
enum { S_HIT, S_ZAP, S_METAL, S_LASER, S_ALIEN, S_DATA, S_JET, S_SONAR, NSHOT };
static const char *const SHOT_NAMES[NSHOT] = {"HIT", "ZAP", "METAL", "LASER", "ALIEN", "DATA", "JET", "SONAR"};
static const uint8_t CANDY[6] = {S_METAL, S_LASER, S_ALIEN, S_DATA, S_SONAR, S_ZAP};   /* DENSITY draws from these */
static const uint8_t OFFBEAT[7] = {2, 3, 6, 7, 10, 11, 14};
static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t PENTA[5] = {0, 3, 5, 7, 10};    /* G minor pentatonic: G Bb C D F */

#define HIT_BASE (3.0f * 1536.0f - 5.0f * 128.0f)   /* about G1 (49 Hz) */
#define OCT 1536.0f
#define FLOOR 0.00012f                              /* below -78 dB: stop */
#define RAMP 66.0f                                  /* samples for an envelope to rise in, 1.5 ms */
#define JET_LEN 512u
#define JET_FAR 380.0f                              /* comb delay at the start of a jet, samples */

static int16_t values[NPARAM];
static volatile uint16_t step_now = NO_STEP, current = F_RISE | F_HIT, next = F_RISE | F_HIT;
static volatile uint8_t fire_hit;
static volatile uint16_t key_fire;                   /* bit n: white key n was pressed */
static volatile uint8_t last_shot = 0xFF;
static int lead_steps = 16;
static struct {
    float res, tone, base, boom_decay, crash_decay, crash_amt, drive, roll_decay, kick_decay, zap_drop, zap_decay;
    float metal_decay, metal_bite, laser_drop, laser_decay, sonar_decay, shots, color, crush_q;
    int crush_hold;
} k;
/* an envelope that rises to a peak over a few samples (from wherever it is), then decays */
typedef struct { float env, peak, att; } env_t;
static inline float env_run(env_t *e, float decay)
{
    if (e->att > 0.0f) { e->env += (e->peak - e->env) / e->att; e->att -= 1.0f; }
    else { e->env *= decay; if (e->env < FLOOR) e->env = 0.0f; }
    return e->env;
}
static inline void env_go(env_t *e, float peak) { e->peak = peak; e->att = RAMP; }
static inline int env_on(const env_t *e) { return e->env > 0.0f || e->att > 0.0f; }

static struct {
    float in_step, step_len;
    uint8_t half_fired;
    float boom_phase, saw_a, saw_b, siren_lfo, siren_phase, kick_phase, zap_phase, sub_phase;
    float boom_env, boom_pitch, crash_env, click_env, roll_env, kick_env, kick_pitch, zap_env, zap_pitch, last_noise;
    float zap_peak, zap_att, zap_mod, hit_up, zap_up;
    dv_svf2_t sweep, crash, swell, color;
    dv_rng_t noise;
    /* shots */
    env_t metal; float metal_hz, metal_bite, metal_ph[3]; dv_svf2_t metal_bp;
    env_t laser; float laser_up, laser_chirp, laser_ph, laser_mod, laser_gap, laser_left, laser_gain; int laser_reps;
    env_t alien; float alien_up, alien_t, alien_dt, alien_ph[2], alien_lfo[2]; dv_svf2_t alien_lp;
    float data_up, data_left, data_slot, data_hz, data_ph, data_env, data_gate;
    float jet_p, jet_dp, jet_amp; uint32_t jet_ring, jet_w; float jet_buf[JET_LEN];
    env_t sonar; float sonar_up, sonar_ph, sonar_gap, sonar_left, sonar_gain; int sonar_reps;
    float crush_held; int crush_count;
    /* DENSITY: the shot planned for this bar */
    uint32_t bars; int8_t plan_pos; uint8_t plan_shot, plan_up;
} v;

static uint16_t fixed_mask(void)
{
    uint16_t m = TYPE_MASK[values[FX]];
    return m == VARY ? VARIED[0] : m;
}

static int16_t fx_seen = -1, lead_seen = -1;
static void update(void)
{
    float tail = 300.0f * dv_exp2((float)values[TAIL] * 0.01f * 3.737f);   /* 300 ms .. 4 s */
    k.res = (float)values[RES] * 1.2f;
    k.tone = (float)values[TONE] * 0.01f;
    k.base = HIT_BASE + (float)values[PITCH] * 128.0f;
    k.boom_decay = dv_settle_ms(tail);
    k.crash_decay = dv_settle_ms(tail * 0.6f);
    k.crash_amt = (float)values[CRASH] * 0.01f;
    k.drive = (float)values[DRIVE] * 0.02f;
    k.roll_decay = dv_settle_ms(70.0f);
    k.kick_decay = dv_settle_ms(120.0f);
    k.zap_drop = dv_settle_ms(420.0f);
    k.zap_decay = dv_settle_ms(520.0f);
    k.metal_decay = dv_settle_ms(tail * 0.8f);
    k.metal_bite = dv_settle_ms(260.0f);
    k.laser_drop = dv_settle_ms(110.0f);
    k.laser_decay = dv_settle_ms(170.0f);
    k.sonar_decay = dv_settle_ms(320.0f);
    k.shots = (float)values[SHOTS] * 0.01f;
    k.color = dv_pitch_hz(7300.0f + (float)values[COLOR] * 82.0f);         /* about 300 Hz .. 13 kHz */
    k.crush_q = values[CRUSH] ? dv_exp2(12.0f - (float)values[CRUSH] * 0.09f) : 0.0f;   /* 4096 .. 8 levels */
    k.crush_hold = 1 + values[CRUSH] / 15;                                  /* hold 1 .. 7 samples */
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
    update();
}

static void reset(void) { step_now = NO_STEP; v.bars = 0; v.plan_pos = -1; }

static void hit(float up)
{
    v.boom_phase = 0.25f;   /* top of the sine: a hard edge */
    v.boom_env = v.boom_pitch = v.crash_env = v.click_env = 1.0f;
    v.hit_up = up;
}

/* a shot: up is 0 or an octave */
static void fire(unsigned shot, float up)
{
    last_shot = (uint8_t)shot;
    switch (shot) {
    case S_HIT: hit(up); break;
    case S_ZAP: v.zap_peak = 0.8f; v.zap_att = 88.0f; v.zap_pitch = 1.0f; v.zap_up = up; break;
    case S_METAL:
        v.metal_hz = dv_pitch_hz(k.base + 2.0f * OCT + up);                 /* G3 */
        v.metal_bite = 1.0f;
        env_go(&v.metal, 0.7f);
        break;
    case S_LASER:
        v.laser_up = up; v.laser_chirp = 1.0f; v.laser_gain = 0.5f; v.laser_reps = 3;
        v.laser_gap = v.laser_left = 3.0f * v.step_len;                     /* dotted 1/8 repeats */
        env_go(&v.laser, v.laser_gain);
        break;
    case S_ALIEN:
        v.alien_up = up; v.alien_t = 0.0f; v.alien_dt = 1.0f / (8.0f * v.step_len);   /* half a bar */
        env_go(&v.alien, 0.55f);
        v.alien.att = 1100.0f;                                              /* 25 ms */
        break;
    case S_DATA: v.data_up = up; v.data_left = 4.0f * v.step_len; v.data_slot = 0.0f; break;
    case S_JET: v.jet_p = 0.0f; v.jet_dp = 1.0f / (8.0f * v.step_len); break;   /* two beats */
    case S_SONAR:
        v.sonar_up = up; v.sonar_gain = 0.5f; v.sonar_reps = 4;
        v.sonar_gap = v.sonar_left = 3.0f * v.step_len;
        env_go(&v.sonar, v.sonar_gain);
        break;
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
    case S_HIT: return v.boom_env > 0.05f;
    case S_ZAP: return v.zap_env > 0.05f;
    case S_METAL: return v.metal.env > 0.05f;
    case S_LASER: return v.laser.env > 0.05f || v.laser_reps > 0;
    case S_ALIEN: return env_on(&v.alien);
    case S_DATA: return v.data_left > 0.0f;
    case S_JET: return v.jet_dp > 0.0f;
    default: return v.sonar.env > 0.05f || v.sonar_reps > 0;
    }
}

static uint32_t leds(void)
{
    uint32_t on = 0;
    unsigned s = last_shot;
    if (s < NSHOT && sounding(s)) on |= (1u << WHITE[s]) | (1u << WHITE[s + 8u]);
    return on;
}

/* one hit of the roll grid, for the snare roll and/or the kick roll */
static void roll_hit(void)
{
    if (next & F_ROLL) v.roll_env = 1.0f;
    if (next & F_KICKS) {
        v.kick_phase = 0.25f;
        v.kick_env = v.kick_pitch = 1.0f;
    }
}

static int lead_now(int len) { return lead_steps < len / 2 ? lead_steps : len / 2; }

static void step(unsigned s16, float step_len)
{
    int len = PHRASE_LEN[values[PHRASE]];
    unsigned s = step_now == NO_STEP || step_now + 1u >= (unsigned)len ? 0u : step_now + 1u;
    step_now = (uint16_t)s;
    v.in_step = 0.0f;
    v.step_len = step_len;
    if (s == 0u) {
        /* the phrase line: the FX that ended the old phrase hits now, then the next one is chosen */
        if (next & F_HIT) hit(0.0f);
        if (next & F_ZAP) fire(S_ZAP, 0.0f);
        if (next & F_METAL) fire(S_METAL, 0.0f);
        if (next & F_SUB) v.sub_phase = 0.0f;
        current = next;
        if (TYPE_MASK[values[FX]] == VARY) {
            next = VARIED[dv_rng_u32(&v.noise) % NVARY];
            if (values[LEN_RND]) lead_steps = LEAD_LEN[1u + dv_rng_u32(&v.noise) % 3u];   /* 8, 16 or 32 */
        } else {
            next = TYPE_MASK[values[FX]];
            lead_steps = LEAD_LEN[values[LEAD]];
        }
        v.half_fired = 0;
    } else {
        /* inside the roll window: 1/4 notes, then 1/8, then every step */
        int lead = lead_now(len), into = (int)s - (len - lead);
        if (into >= 0 && (next & (F_ROLL | F_KICKS))) {
            int quarter = lead / 4 ? lead / 4 : 1;
            int every = into < 2 * quarter ? 4 : into < 3 * quarter ? 2 : 1;
            if (into % every == 0) { roll_hit(); v.half_fired = 0; }
        }
    }

    /* DENSITY: at each bar (every 1, 2 or 4), maybe plan one shot on an off-beat */
    if (s16 == 0u) {
        uint32_t every = 1u << values[EVERY];
        v.plan_pos = -1;
        if (v.bars++ % every == 0u && (int)(dv_rng_u32(&v.noise) % 100u) < values[DENSITY]) {
            uint32_t r = dv_rng_u32(&v.noise);
            v.plan_pos = (int8_t)OFFBEAT[r % 7u];
            v.plan_shot = CANDY[(r >> 8) % 6u];
            v.plan_up = (uint8_t)((r >> 16) % 3u == 0u);
        }
    }
    if (v.plan_pos == (int)s16) {
        int lead = lead_now(len);
        v.plan_pos = -1;
        if (!((next & LEAD_FX) && (int)s >= len - lead) && s != 0u)   /* never over a riser or the line */
            fire(v.plan_shot, v.plan_up ? OCT : 0.0f);
    }
}

static inline float turn(float *phase, float hz)
{
    *phase += hz * (1.0f / (float)DV_FS);
    if (*phase >= 1.0f) *phase -= 1.0f;
    return *phase;
}

/* the shots that go through COLOR; each is skipped while silent */
static float shots(float noise, float jet_lead)
{
    float bus = 0.0f;

    /* metal: an FM pair at 1 : 1.414 and a ring partial at 2.756, the bite fading; a resonant band */
    if (env_on(&v.metal)) {
        float e = env_run(&v.metal, k.metal_decay), hz = v.metal_hz;
        v.metal_bite *= k.metal_bite;
        float m = dv_sin(turn(&v.metal_ph[1], hz * 1.414f));
        float x = dv_sin(turn(&v.metal_ph[0], hz) + (0.15f + 0.6f * v.metal_bite) * m) * 0.6f
                + dv_sin(turn(&v.metal_ph[2], hz * 2.756f)) * m * 0.4f;
        dv_svf2_set(&v.metal_bp, hz * 2.0f, 85.0f);
        dv_svf2_lp(&v.metal_bp, x);
        bus += (x * 0.9f + v.metal_bp.band * 0.75f) * e;
    }

    /* laser: a sine chirp from three octaves over G4 down to it, a hair of FM; dub repeats */
    if (env_on(&v.laser) || v.laser_reps > 0) {
        if (v.laser_reps > 0 && (v.laser_left -= 1.0f) <= 0.0f) {
            v.laser_reps--;
            v.laser_left = v.laser_gap;
            v.laser_gain *= 0.55f;
            v.laser_chirp = 1.0f;
            env_go(&v.laser, v.laser_gain);
        }
        float e = env_run(&v.laser, k.laser_decay);
        v.laser_chirp *= k.laser_drop;
        float hz = dv_pitch_hz(dv_clampf(k.base + 3.0f * OCT + v.laser_up + v.laser_chirp * v.laser_chirp * 3.0f * OCT,
                                         0.0f, 14000.0f));
        float m = dv_sin(turn(&v.laser_mod, hz * 2.01f));
        bus += dv_sin(turn(&v.laser_ph, hz) + 0.2f * v.laser_chirp * m) * e * 1.4f;
    }

    /* alien: G4 ring-modulated by a fifth that wobbles, through a talking low-pass, half a bar */
    if (env_on(&v.alien)) {
        v.alien_t += v.alien_dt;
        float e = env_run(&v.alien, v.alien_t < 0.6f ? 1.0f : v.alien_t < 1.0f ? 0.9997f : 0.998f);   /* holds, then fades */
        float w = dv_sin(turn(&v.alien_lfo[0], 5.0f + v.alien_t * 8.0f));
        float talk = dv_sin(turn(&v.alien_lfo[1], 3.3f));
        float hz = dv_pitch_hz(k.base + 3.0f * OCT + v.alien_up + w * 110.0f);
        float x = dv_sin(turn(&v.alien_ph[0], hz)) * dv_sin(turn(&v.alien_ph[1], hz * 1.5f * (1.0f + 0.02f * talk)));
        dv_svf2_set(&v.alien_lp, dv_pitch_hz(10200.0f + 1300.0f * talk), 100.0f);
        bus += dv_svf2_lp(&v.alien_lp, x) * e * 0.65f;
    }

    /* data: bleeps on the 1/64s from G minor pentatonic, some slots empty, crushed */
    if (v.data_left > 0.0f || v.data_env > 0.0001f) {
        if (v.data_left > 0.0f) {
            v.data_left -= 1.0f;
            if ((v.data_slot -= 1.0f) <= 0.0f) {
                uint32_t r = dv_rng_u32(&v.noise);
                v.data_slot = v.step_len * 0.25f;
                v.data_gate = (r % 10u) < 6u ? 1.0f : 0.0f;
                v.data_hz = dv_pitch_hz(k.base + 4.0f * OCT + v.data_up + (float)(PENTA[(r >> 4) % 5u] * 128)
                                        + (float)((r >> 8) % 3u) * OCT);
            }
            if (v.data_slot < v.step_len * 0.08f) v.data_gate = 0.0f;      /* a gap before the next */
        } else {
            v.data_gate = 0.0f;
        }
        v.data_env += (v.data_gate - v.data_env) * 0.03f;                    /* about 0.7 ms edges */
        float x = dv_softclip(dv_sin(turn(&v.data_ph, v.data_hz)) * 1.5f);
        x = (float)(int)(x * 6.0f) * (1.0f / 6.0f);                          /* a few levels: data */
        bus += x * v.data_env * 0.7f;
    }

    /* jet: noise into a comb whose delay shrinks to the period of G5; from a shot, or the lead */
    float jp = -1.0f, amp = 0.0f;
    if (v.jet_dp > 0.0f) {
        v.jet_p += v.jet_dp;
        if (v.jet_p >= 1.0f) { v.jet_p = 1.0f; v.jet_dp = 0.0f; }
        jp = v.jet_p;
        amp = v.jet_dp > 0.0f ? jp * jp : 0.0f;
    }
    if (jet_lead >= 0.0f && jet_lead > jp) { jp = jet_lead; amp = jet_lead * jet_lead; }
    v.jet_amp += (amp - v.jet_amp) * (amp > v.jet_amp ? 0.01f : 0.004f);   /* no hard edges */
    if (v.jet_amp > 0.0001f) v.jet_ring = 4096u;
    if (v.jet_ring) {
        v.jet_ring--;
        float pos = jp >= 0.0f ? jp : 1.0f;
        float d = JET_FAR * dv_exp2(-pos * 2.756f);                          /* 380 .. 56.25 samples */
        float rd = (float)(v.jet_w + JET_LEN) - d;
        uint32_t i0 = (uint32_t)rd;
        float fr = rd - (float)i0;
        float y = v.jet_buf[i0 % JET_LEN] * (1.0f - fr) + v.jet_buf[(i0 + 1u) % JET_LEN] * fr;
        float in = noise * v.jet_amp * 0.3f;
        v.jet_buf[v.jet_w % JET_LEN] = dv_clampf(in + y * 0.86f, -2.0f, 2.0f);
        v.jet_w = (v.jet_w + 1u) % JET_LEN;
        bus += (y + in) * 1.5f;
    }

    /* sonar: a G5 ping with dotted 1/8 repeats, a little darker each time */
    if (env_on(&v.sonar) || v.sonar_reps > 0) {
        if (v.sonar_reps > 0 && (v.sonar_left -= 1.0f) <= 0.0f) {
            v.sonar_reps--;
            v.sonar_left = v.sonar_gap;
            v.sonar_gain *= 0.5f;
            env_go(&v.sonar, v.sonar_gain);
        }
        float e = env_run(&v.sonar, k.sonar_decay);
        float p = turn(&v.sonar_ph, dv_pitch_hz(k.base + 4.0f * OCT + v.sonar_up));
        bus += (dv_sin(p) + dv_sin(p * 2.0f) * 0.25f * v.sonar_gain) * e * 1.4f;
    }

    if (values[COLOR] < 100) {
        dv_svf2_set(&v.color, k.color, 20.0f);
        bus = dv_svf2_lp(&v.color, bus);
    }
    return bus * k.shots;
}

static void render(float *out, unsigned n)
{
    int len = PHRASE_LEN[values[PHRASE]], lead = lead_now(len);
    unsigned s = step_now;
    if (fire_hit) { fire_hit = 0; fire(CANDY[dv_rng_u32(&v.noise) % 6u], 0.0f); }
    uint16_t keys = key_fire;
    if (keys) {
        key_fire = 0;
        for (unsigned i = 0; i < 16u; i++)
            if (keys & (1u << i)) fire(i & 7u, i >= 8u ? OCT : 0.0f);
    }
    for (unsigned i = 0; i < n; i++) {
        float mix = 0.0f, noise = dv_rng_bipolar(&v.noise);
        float frac = v.in_step / v.step_len;
        if (frac > 0.9999f) frac = 0.9999f;
        v.in_step += 1.0f;

        /* progress before the phrase line (lead) and after it (fall), 0..1, -1 outside */
        float lead_p = -1.0f, fall_p = -1.0f;
        if (s != NO_STEP && dv_is_playing()) {
            if ((next & LEAD_FX) && (int)s >= len - lead) lead_p = ((float)((int)s - (len - lead)) + frac) / (float)lead;
            if ((current & FALL_FX) && (int)s < lead) fall_p = 1.0f - ((float)s + frac) / (float)lead;
            if (lead_p >= 0.0f && (next & (F_ROLL | F_KICKS)) && (int)s >= len - 2 && frac >= 0.5f && !v.half_fired) {
                v.half_fired = 1;      /* the last two steps roll in 1/32s */
                roll_hit();
            }
        }
        float rise = lead_p >= 0.0f && (next & (F_RISE | F_ROLL)) ? lead_p : -1.0f;
        float fall = fall_p >= 0.0f && (current & F_DOWN) ? fall_p : -1.0f;

        /* riser / roll / downlifter: noise + saws through a moving low-pass */
        if (rise >= 0.0f || fall >= 0.0f) {
            float p = rise >= 0.0f ? rise : fall, src = noise;
            dv_svf2_set(&v.sweep, dv_pitch_hz(6000.0f + p * 8200.0f), k.res);     /* about 120 Hz .. 5 kHz */
            if (rise >= 0.0f && (next & F_ROLL)) {
                v.roll_env *= k.roll_decay;
                src *= v.roll_env;
            }
            /* two detuned saws an octave and more above the hit, climbing two octaves */
            float hz = dv_pitch_hz(dv_clampf(k.base + 2.0f * 1536.0f + p * 2.0f * 1536.0f, 0.0f, 14000.0f));
            float inc = hz / (float)DV_FS;
            float saws = (dv_saw_blep(turn(&v.saw_a, hz), inc) + dv_saw_blep(turn(&v.saw_b, hz * 1.0078f), inc * 1.0078f)) * 0.5f;
            src = src * (1.0f - k.tone) + saws * k.tone;
            mix += dv_svf2_lp(&v.sweep, src) * p * p * 0.5f;
        } else {
            v.roll_env = 0.0f;
        }

        /* swell: high-passed noise, the corner coming down, level p^3, cut on the 1 */
        if (lead_p >= 0.0f && (next & F_SWELL)) {
            float n2 = dv_rng_bipolar(&v.noise);
            dv_svf2_set(&v.swell, dv_pitch_hz(13800.0f - lead_p * 4300.0f), k.res * 0.5f);   /* 4.5 kHz .. 650 Hz */
            mix += dv_clampf(n2 - dv_svf2_lp(&v.swell, n2), -1.0f, 1.0f) * lead_p * lead_p * lead_p * 0.25f;
        }

        /* siren: a sine around a centre that climbs an octave, wobbling +-1 octave, faster and faster */
        if (lead_p >= 0.0f && (next & F_SIREN)) {
            float wobble = dv_sin(turn(&v.siren_lfo, 1.5f + lead_p * 9.5f));
            float hz = dv_pitch_hz(dv_clampf(k.base + 4.0f * 1536.0f + lead_p * 1536.0f + wobble * 1536.0f, 0.0f, 14000.0f));
            mix += dv_sin(turn(&v.siren_phase, hz)) * (0.183f + lead_p * 0.427f);
        }

        /* kicks: short sine kicks with a fast pitch drop, the base climbing an octave */
        if (v.kick_env > 0.0f) {
            v.kick_pitch *= 0.99482f;                                      /* about 20 ms pitch fall */
            float climb = lead_p >= 0.0f ? lead_p * 1536.0f : 1536.0f;
            float hz = dv_pitch_hz(dv_clampf(k.base + 1536.0f + climb + v.kick_pitch * 3.0f * 1536.0f, 0.0f, 12000.0f));
            v.kick_env *= k.kick_decay;
            if (v.kick_env < FLOOR) v.kick_env = 0.0f;
            mix += dv_sin(turn(&v.kick_phase, hz)) * v.kick_env * (lead_p >= 0.0f ? 0.366f + lead_p * 0.61f : 0.977f);
        }

        /* zap: the dub laser. An FM tone (modulator a fifth and a hair above) that drops from about
           five octaves over the hit to one, quick at first and slower at the end; the FM bite fades as
           it falls, so it starts as a "pew" and ends as a round tone. It rises in, never restarts. */
        if (v.zap_env > 0.0f || v.zap_att > 0.0f) {
            if (v.zap_att > 0.0f) { v.zap_env += (v.zap_peak - v.zap_env) / v.zap_att; v.zap_att -= 1.0f; }
            else v.zap_env *= k.zap_decay;
            v.zap_pitch *= k.zap_drop;
            float hz = dv_pitch_hz(dv_clampf(k.base + 1536.0f + v.zap_up + v.zap_pitch * v.zap_pitch * 4.0f * 1536.0f,
                                             0.0f, 14000.0f));
            float bite = 0.35f * v.zap_pitch;                       /* index, in turns */
            float mod = dv_sin(turn(&v.zap_mod, hz * 1.503f));
            if (v.zap_env < FLOOR && v.zap_att <= 0.0f) v.zap_env = 0.0f;
            mix += dv_sin(turn(&v.zap_phase, hz) + bite * mod) * v.zap_env * 0.45f;
        }

        /* sub: a low sine that glides down an octave over the fall and fades out */
        if (fall_p >= 0.0f && (current & F_SUB)) {
            float hz = dv_pitch_hz(dv_clampf(k.base - (1.0f - fall_p) * 1536.0f, 0.0f, 12000.0f));
            mix += dv_sin(turn(&v.sub_phase, hz)) * fall_p * fall_p * 0.5f * 0.793f;
        }

        /* impact: sub boom with a pitch drop, high-passed noise crash, click */
        if (v.boom_env > 0.0f || v.crash_env > 0.0f) {
            v.boom_pitch *= 0.9985f;                                       /* about 60 ms pitch fall */
            float hz = dv_pitch_hz(dv_clampf(k.base + v.hit_up + v.boom_pitch * 3.0f * 1536.0f, 0.0f, 12000.0f));
            v.boom_env *= k.boom_decay;
            v.crash_env *= k.crash_decay;
            v.click_env *= 0.96597f;                                       /* about 2 ms */
            dv_svf2_set(&v.crash, dv_pitch_hz(11000.0f), 0.0f);            /* about 1.2 kHz high-pass corner */
            float hp = dv_clampf(noise - dv_svf2_lp(&v.crash, noise), -1.0f, 1.0f);
            float x = dv_sin(turn(&v.boom_phase, hz)) * v.boom_env + hp * k.crash_amt * v.crash_env
                    + (noise - v.last_noise) * 0.5f * v.click_env;
            mix += dv_softclip(x + x * k.drive);
            if (v.boom_env < FLOOR) v.boom_env = 0.0f;
            if (v.crash_env < FLOOR) v.crash_env = 0.0f;
        }
        v.last_noise = noise;

        mix += shots(noise, lead_p >= 0.0f && (next & F_JET) ? lead_p : -1.0f);

        /* CRUSH: fewer levels and a held sample rate, on everything */
        if (k.crush_hold > 1 || k.crush_q > 0.0f) {
            if (--v.crush_count <= 0) {
                v.crush_count = k.crush_hold;
                v.crush_held = (float)(int)(mix * k.crush_q) / k.crush_q;
            }
            mix = v.crush_held;
        }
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

/* the next transition, the last shot, the count inside the phrase, and the phrase as a bar */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    char text[48], *p = text;
    int len = PHRASE_LEN[values[PHRASE]], s = step_now == NO_STEP || s16 >= 16u ? 0 : step_now, lead = lead_now(len);
    uint16_t m = next;
    if (m & F_RISE) p = put(p, "UP ");
    if (m & F_ROLL) p = put(p, "ROLL ");
    if (m & F_SWELL) p = put(p, "SWELL ");
    if (m & F_SIREN) p = put(p, "SIREN ");
    if (m & F_KICKS) p = put(p, "KICKS ");
    if (m & F_JET) p = put(p, "JET ");
    if (m & F_HIT) p = put(p, "HIT ");
    if (m & F_ZAP) p = put(p, "ZAP ");
    if (m & F_METAL) p = put(p, "METAL ");
    if (m & F_DOWN) p = put(p, "DOWN ");
    if (m & F_SUB) p = put(p, "SUB ");
    *p = 0;
    dv_text(fb, DV_FONT_SMALL, x, y, 0, text, v.boom_env > 0.3f ? DV_C_TEXT : DV_C_LIME);
    p = put_number(text, s + 1); p = put(p, " / "); p = put_number(p, len); *p = 0;
    dv_text(fb, DV_FONT_MEDIUM, x + w, y + 14, 2, text, DV_C_TEXT);
    unsigned shot = last_shot;
    if (shot < NSHOT)
        dv_text(fb, DV_FONT_SMALL, x, y + 18, 0, SHOT_NAMES[shot], sounding(shot) ? DV_C_LIME : DV_C_FAINT);
    else
        dv_text(fb, DV_FONT_SMALL, x, y + 18, 0, "STEP", DV_C_FAINT);

    int by = y + h - 16, lx = x + (len - lead) * w / len;
    dv_rrect(fb, x, by, w, 10, 4, DV_C_BASE);
    dv_rrect(fb, lx, by, x + w - lx, 10, 4, DV_C_LINE);                    /* the lead before the line */
    if (s16 < 16u) {
        float done = ((float)s + dv_step_phase()) / (float)len;
        uint16_t c = s >= len - lead ? dv_mix565(DV_C_LIME, DV_C_TEXT, 0.5f + 0.5f * dv_sin(dv_ui_time() * 1.2f)) : DV_C_LIME;
        dv_rrect(fb, x, by, 6 + (int)(done * (float)(w - 6)), 10, 4, c);   /* past the line it breathes */
    }
    dv_fill(fb, lx, by - 3, 2, 16, DV_C_DIM);
}

const dv_machine_t DV_PHRASE_BOX = {
    "PHRASE BOX", "PHRASE", 2, NPARAM, 4, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render, action, key,
    visual, leds,
};
