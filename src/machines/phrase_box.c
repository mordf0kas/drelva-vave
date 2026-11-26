/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Phrase Box: an FX box. It counts phrases and plays a transition at every phrase line, the way
 * hypnotic techno marks its 64 and 128 step sections, and between the lines it drops sci-fi shots
 * (metal, whoosh, braam, glitch, drop) on the off-beats. Every shot is also a pad on the keys.
 *
 * Before the phrase line (the last LEAD steps):
 *   Rise   a noise + detuned saw riser, filter opening
 *   Roll   a snare-style noise roll: 1/4, 1/8, 1/16, then 1/32 in the last two steps
 *   Swell  a reverse cymbal: bright noise that grows and stops dead on the downbeat
 *   Siren  a rave siren: a sine wobbling faster and higher
 *   Kicks  a kick roll on the same accelerating grid, its pitch climbing
 *   Jet    noise through a comb whose delay shrinks: a flanged whoosh that lands on G
 * On the downbeat:
 *   Hit    a cinematic impact in four layers: sub boom, a body that drops, a crack, a crash
 *   Zap    a dub laser: two detuned FM tones over a sub that drop four octaves, the bite fading
 *   Metal  a struck plate: noise rung through four inharmonic modes, with an FM edge, long tail
 * After it (the first LEAD steps of the new phrase):
 *   Down   a downlifter: the riser played backwards
 *   Sub    a sub drop: a low sine gliding down an octave and fading
 * FX picks a fixed combination, or VARY picks a new one (and a new length) for every phrase.
 *
 * Shots (DENSITY, the keys, SEQ): Hit, Zap, Metal, Whoosh (a pass-by: noise that flies in and away),
 * Braam (a distorted brass stack, trailer style), Glitch (band-passed noise and bleeps cut on the
 * 1/32s, crushed), Jet, Drop (a downlifter with a sub falling two octaves). Everything goes through
 * a room of its own (TAIL sets how long it rings) and a saturator, like the sample-pack FX it
 * copies. Every envelope rises in and no oscillator restarts, so nothing clicks; the hit's edge is
 * the one hard start. Everything pitched sits on G.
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
enum { S_HIT, S_ZAP, S_METAL, S_WHOOSH, S_BRAAM, S_GLITCH, S_JET, S_DROP, NSHOT };
static const char *const SHOT_NAMES[NSHOT] = {"HIT", "ZAP", "METAL", "WHOOSH", "BRAAM", "GLITCH", "JET", "DROP"};
static const uint8_t CANDY[6] = {S_METAL, S_WHOOSH, S_GLITCH, S_DROP, S_ZAP, S_BRAAM};   /* DENSITY draws from these */
static const float MODES[4] = {1.0f, 2.32f, 4.25f, 6.63f};                            /* a plate's partials */
static const uint8_t OFFBEAT[7] = {2, 3, 6, 7, 10, 11, 14};
static const int8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t PENTA[5] = {0, 3, 5, 7, 10};    /* G minor pentatonic: G Bb C D F */

#define HIT_BASE (3.0f * 1536.0f - 5.0f * 128.0f)   /* about G1 (49 Hz) */
#define OCT 1536.0f
#define FLOOR 0.00012f                              /* below -78 dB: stop */
#define RAMP 66.0f                                  /* samples for an envelope to rise in, 1.5 ms */
#define JET_LEN 512u
#define JET_FAR 380.0f                              /* comb delay at the start of a jet, samples */
/* the room: four combs and two all-passes (Freeverb's lengths), lines in 16 bits to save RAM */
static const uint16_t RV_LEN[6] = {1116, 1188, 1277, 1356, 556, 441};
#define RV_TOTAL (1116 + 1188 + 1277 + 1356 + 556 + 441)
#define RV_SCALE 4096.0f
#define RV_IDLE (5u * 44100u)                       /* five silent seconds and the room sleeps */

static int16_t values[NPARAM];
static volatile uint16_t step_now = NO_STEP, current = F_RISE | F_HIT, next = F_RISE | F_HIT;
static volatile uint8_t fire_hit;
static volatile uint16_t key_fire;                   /* bit n: white key n was pressed */
static volatile uint8_t last_shot = 0xFF;
static int lead_steps = 16;
static struct {
    float res, tone, base, boom_decay, crash_decay, crash_amt, drive, roll_decay, kick_decay, zap_drop, zap_decay;
    float metal_decay, metal_bite, body_decay, crack_decay, shots, color, crush_q, rv_fb, rv_wet, braam_decay;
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
    float zap_peak, zap_att, zap_mod, zap_phase2, zap_sub, hit_up, zap_up;
    float body_phase, body_env, body_pitch, crack_env;
    dv_svf2_t sweep, crash, swell, color, crack;
    dv_rng_t noise;
    /* shots */
    env_t metal; float metal_hz, metal_bite, metal_ph[2]; env_t metal_hit; dv_svf_t mode[4];
    float whoosh_t, whoosh_dt, whoosh_up, whoosh_ph[2]; dv_svf2_t whoosh_bp;
    env_t braam; float braam_t, braam_dt, braam_up, braam_ph[4]; dv_svf2_t braam_lp;
    float glitch_up, glitch_left, glitch_slot, glitch_hz, glitch_ph, glitch_env, glitch_gate, glitch_held;
    int glitch_kind, glitch_hold, glitch_count; dv_svf2_t glitch_bp;
    float jet_p, jet_dp, jet_amp; uint32_t jet_ring, jet_w; float jet_buf[JET_LEN];
    float drop_t, drop_dt, drop_up, drop_ph, drop_env; dv_svf2_t drop_lp;
    float crush_held; int crush_count;
    /* the room */
    uint16_t rv_pos[6]; float rv_damp[4]; uint32_t rv_idle;
    /* DENSITY: the shot planned for this bar */
    uint32_t bars; int8_t plan_pos; uint8_t plan_shot, plan_up;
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
    k.body_decay = dv_settle_ms(260.0f);
    k.crack_decay = dv_settle_ms(70.0f);
    k.braam_decay = dv_settle_ms(700.0f + tail * 0.3f);
    k.rv_fb = 0.76f + (float)values[TAIL] * 0.0018f;                       /* the room: 0.76 .. 0.94 */
    k.rv_wet = 0.22f + (float)values[TAIL] * 0.0028f;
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
    v.body_phase = 0.25f;
    v.boom_env = v.boom_pitch = v.crash_env = v.click_env = v.body_env = v.body_pitch = v.crack_env = 1.0f;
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
        env_go(&v.metal, 0.5f);
        env_go(&v.metal_hit, 1.0f);
        for (int m = 0; m < 4; m++) dv_svf_set(&v.mode[m], v.metal_hz * MODES[m], 0.004f + 0.002f * (float)m);
        break;
    case S_WHOOSH: v.whoosh_up = up; v.whoosh_t = 0.0f; v.whoosh_dt = 1.0f / (6.0f * v.step_len); break;   /* a beat and a half */
    case S_BRAAM:
        v.braam_up = up; v.braam_t = 0.0f; v.braam_dt = 1.0f / (8.0f * v.step_len);   /* half a bar */
        env_go(&v.braam, 1.0f);
        v.braam.att = 1300.0f;                                              /* 30 ms */
        break;
    case S_GLITCH: v.glitch_up = up; v.glitch_left = 4.0f * v.step_len; v.glitch_slot = 0.0f; break;
    case S_JET: v.jet_p = 0.0f; v.jet_dp = 1.0f / (8.0f * v.step_len); break;   /* two beats */
    case S_DROP: v.drop_up = up; v.drop_t = 0.0f; v.drop_dt = 1.0f / (8.0f * v.step_len); break;   /* two beats */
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
    case S_WHOOSH: return v.whoosh_dt > 0.0f;
    case S_BRAAM: return v.braam.env > 0.05f;
    case S_GLITCH: return v.glitch_left > 0.0f;
    case S_JET: return v.jet_dp > 0.0f;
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

static inline float saw(float *phase, float hz)
{
    return dv_saw_blep(turn(phase, hz), hz * (1.0f / (float)DV_FS));
}

/* the room: four damped combs into two all-passes; it sleeps after five silent seconds */
static float room(float in)
{
    if (in > 0.0001f || in < -0.0001f) v.rv_idle = 0;
    else if (v.rv_idle < RV_IDLE) v.rv_idle++;
    else return 0.0f;
    int16_t *line = rv_line;
    float out = 0.0f;
    for (int c = 0; c < 4; c++) {
        int16_t *at = line + v.rv_pos[c];
        float y = (float)*at * (1.0f / RV_SCALE);
        v.rv_damp[c] = y * 0.62f + v.rv_damp[c] * 0.38f;                 /* dark: highs die first */
        *at = (int16_t)(dv_clampf(in + v.rv_damp[c] * k.rv_fb, -7.9f, 7.9f) * RV_SCALE);
        if (++v.rv_pos[c] >= RV_LEN[c]) v.rv_pos[c] = 0;
        out += y;
        line += RV_LEN[c];
    }
    out *= 0.25f;
    for (int a = 4; a < 6; a++) {
        int16_t *at = line + v.rv_pos[a];
        float b = (float)*at * (1.0f / RV_SCALE);
        *at = (int16_t)(dv_clampf(out + b * 0.5f, -7.9f, 7.9f) * RV_SCALE);
        if (++v.rv_pos[a] >= RV_LEN[a]) v.rv_pos[a] = 0;
        out = b - out;
        line += RV_LEN[a];
    }
    return out;
}

/* the shots that go through COLOR; each is skipped while silent */
static float shots(float noise, float jet_lead)
{
    float bus = 0.0f;

    /* metal: a noise strike rung through four inharmonic modes, an FM edge whose bite fades */
    if (env_on(&v.metal) || env_on(&v.metal_hit)) {
        float e = env_run(&v.metal, k.metal_decay), strike = env_run(&v.metal_hit, 0.9975f) * noise;
        v.metal_bite *= k.metal_bite;
        float ring = 0.0f;
        for (int m = 0; m < 4; m++) {
            dv_svf_lp(&v.mode[m], strike);
            ring += v.mode[m].band * (1.0f - 0.18f * (float)m);
        }
        float hz = v.metal_hz, mod = dv_sin(turn(&v.metal_ph[1], hz * 1.414f));
        float fm = dv_sin(turn(&v.metal_ph[0], hz) + (0.15f + 0.6f * v.metal_bite) * mod);
        bus += dv_softclip(ring * 0.3f * (0.3f + e)) + fm * e * 0.45f;
    }

    /* whoosh: noise and a pair of saws through a band that flies up and away, the pitch falling as
       it passes (a doppler) */
    if (v.whoosh_dt > 0.0f) {
        float t = v.whoosh_t += v.whoosh_dt;
        if (t >= 1.0f) { t = 1.0f; v.whoosh_dt = 0.0f; }
        float near = t < 0.55f ? t * (1.0f / 0.55f) : (1.0f - t) * (1.0f / 0.45f), past = t < 0.55f ? 0.0f : (t - 0.55f) * (1.0f / 0.45f);
        float amp = near * near;
        float hz = dv_pitch_hz(k.base + 3.0f * OCT + v.whoosh_up + 0.15f * OCT - past * OCT);
        float src = noise + (saw(&v.whoosh_ph[0], hz) + saw(&v.whoosh_ph[1], hz * 1.009f)) * 0.3f;
        float centre = k.base + v.whoosh_up + OCT * (2.5f + 4.2f * (t < 0.55f ? near : 1.0f - 0.6f * past));
        dv_svf2_set(&v.whoosh_bp, dv_pitch_hz(dv_clampf(centre, 0.0f, 14500.0f)), 70.0f);
        dv_svf2_lp(&v.whoosh_bp, src);
        bus += v.whoosh_bp.band * amp * 1.6f;
    }

    /* braam: a stack of saws (G, a hair above it, G an octave up, its fifth) through a low-pass that
       blares open and closes, driven hard: the trailer horn */
    if (env_on(&v.braam)) {
        float t = v.braam_t += v.braam_dt;
        float e = env_run(&v.braam, t < 0.7f ? 1.0f : k.braam_decay);
        float r = k.base + v.braam_up;
        float x = saw(&v.braam_ph[0], dv_pitch_hz(r)) + saw(&v.braam_ph[1], dv_pitch_hz(r + 10.0f))
                + saw(&v.braam_ph[2], dv_pitch_hz(r + OCT - 6.0f)) + 0.7f * saw(&v.braam_ph[3], dv_pitch_hz(r + OCT + 896.0f));
        float open = t < 0.12f ? t * (1.0f / 0.12f) : 1.0f - (t - 0.12f) * 0.9f;
        if (open < 0.3f) open = 0.3f;
        dv_svf2_set(&v.braam_lp, dv_pitch_hz(r + OCT * (1.8f + 3.4f * open * e)), 55.0f);
        bus += dv_softclip(dv_svf2_lp(&v.braam_lp, x * 0.4f) * 2.5f) * e * 0.7f;
    }

    /* glitch: on every 1/32 a burst of band-passed noise or a bleep from G minor pentatonic, or
       nothing; each slot held at its own crushed rate */
    if (v.glitch_left > 0.0f || v.glitch_env > 0.0001f) {
        if (v.glitch_left > 0.0f) {
            v.glitch_left -= 1.0f;
            if ((v.glitch_slot -= 1.0f) <= 0.0f) {
                uint32_t r = dv_rng_u32(&v.noise);
                v.glitch_slot = v.step_len * 0.5f;
                v.glitch_gate = (r % 10u) < 7u ? 1.0f : 0.0f;
                v.glitch_kind = (int)((r >> 4) & 1u);
                v.glitch_hold = 1 + (int)((r >> 12) % 8u);
                v.glitch_hz = dv_pitch_hz(k.base + 4.0f * OCT + v.glitch_up + (float)(PENTA[(r >> 5) % 5u] * 128)
                                          + (float)((r >> 8) % 2u) * OCT);
                dv_svf2_set(&v.glitch_bp, v.glitch_hz, 100.0f);
            }
            if (v.glitch_slot < v.step_len * 0.08f) v.glitch_gate = 0.0f;   /* a gap before the next */
        } else {
            v.glitch_gate = 0.0f;
        }
        v.glitch_env += (v.glitch_gate - v.glitch_env) * 0.03f;            /* about 0.7 ms edges */
        float tone = dv_softclip(dv_sin(turn(&v.glitch_ph, v.glitch_hz)) * 3.0f);
        dv_svf2_lp(&v.glitch_bp, noise);
        float x = v.glitch_kind ? v.glitch_bp.band * 3.0f : tone * 0.7f;
        if (--v.glitch_count <= 0) { v.glitch_count = v.glitch_hold; v.glitch_held = x; }
        bus += v.glitch_held * v.glitch_env * 0.9f;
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
        bus += dv_softclip((y + in) * 2.2f);
    }

    /* drop: a sub falling two octaves to G1 under noise whose low-pass closes, over two beats */
    if (v.drop_dt > 0.0f) {
        float t = v.drop_t += v.drop_dt;
        if (t >= 1.0f) { t = 1.0f; v.drop_dt = 0.0f; }
        float fade = 1.0f - t, a = t < 0.03f ? t * (1.0f / 0.03f) : fade * dv_sqrt(fade);
        float hz = dv_pitch_hz(k.base + v.drop_up + 2.0f * OCT * fade * fade);
        dv_svf2_set(&v.drop_lp, dv_pitch_hz(k.base + v.drop_up + OCT * (7.4f - 5.4f * t)), 40.0f);
        bus += (dv_sin(turn(&v.drop_ph, hz)) * 0.9f + dv_svf2_lp(&v.drop_lp, noise) * 0.45f) * a;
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
            float two = dv_sin(turn(&v.zap_phase, hz) + bite * mod) + dv_sin(turn(&v.zap_phase2, hz * 1.007f) + bite * mod);
            mix += dv_softclip(two * 0.9f + dv_sin(turn(&v.zap_sub, hz * 0.5f)) * 0.6f) * v.zap_env * 0.85f;
        }

        /* sub: a low sine that glides down an octave over the fall and fades out */
        if (fall_p >= 0.0f && (current & F_SUB)) {
            float hz = dv_pitch_hz(dv_clampf(k.base - (1.0f - fall_p) * 1536.0f, 0.0f, 12000.0f));
            mix += dv_sin(turn(&v.sub_phase, hz)) * fall_p * fall_p * 0.5f * 0.793f;
        }

        /* impact, four layers: a sub boom with a pitch drop, a body an octave up that drops faster, a
           band-passed crack, a high-passed crash; then the click, all driven */
        if (v.boom_env > 0.0f || v.crash_env > 0.0f) {
            v.boom_pitch *= 0.9985f;                                       /* about 60 ms pitch fall */
            v.body_pitch *= 0.9962f;                                       /* about 25 ms */
            float hz = dv_pitch_hz(dv_clampf(k.base + v.hit_up + v.boom_pitch * 3.0f * 1536.0f, 0.0f, 12000.0f));
            float body_hz = dv_pitch_hz(dv_clampf(k.base + OCT + v.hit_up + v.body_pitch * 2.0f * OCT, 0.0f, 12000.0f));
            v.boom_env *= k.boom_decay;
            v.crash_env *= k.crash_decay;
            v.body_env *= k.body_decay;
            v.crack_env *= k.crack_decay;
            v.click_env *= 0.96597f;                                       /* about 2 ms */
            dv_svf2_set(&v.crash, dv_pitch_hz(11000.0f), 0.0f);            /* about 1.2 kHz high-pass corner */
            float hp = dv_clampf(noise - dv_svf2_lp(&v.crash, noise), -1.0f, 1.0f);
            dv_svf2_set(&v.crack, dv_pitch_hz(k.base + 5.6f * OCT + v.hit_up), 60.0f);   /* about 2.4 kHz */
            dv_svf2_lp(&v.crack, noise);
            float x = dv_sin(turn(&v.boom_phase, hz)) * v.boom_env + dv_sin(turn(&v.body_phase, body_hz)) * v.body_env * 0.7f
                    + v.crack.band * v.crack_env * 1.4f + hp * k.crash_amt * v.crash_env * 0.8f
                    + (noise - v.last_noise) * 0.5f * v.click_env;
            mix += dv_softclip((x + x * k.drive) * 1.3f);
            if (v.boom_env < FLOOR) v.boom_env = 0.0f;
            if (v.crash_env < FLOOR) v.crash_env = 0.0f;
        }
        v.last_noise = noise;

        float bus = shots(noise, lead_p >= 0.0f && (next & F_JET) ? lead_p : -1.0f);
        mix += bus;
        mix += room(mix * 0.3f + bus * 0.25f) * k.rv_wet;                  /* everything rings in the room */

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

/* the picture: a radar. The sweep goes round once per phrase (its lead, before the line, shaded), leaving
   a fading wake; each shot that fires bursts as a ring where the sweep is, the BOOM swelling the middle.
   What the next line brings is written over it (UP, HIT, ZAP...), the last shot under it, the step of
   the phrase large at the right. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    char text[48], *p = text;
    int len = PHRASE_LEN[values[PHRASE]], s = step_now == NO_STEP || s16 >= 16u ? 0 : step_now, lead = lead_now(len);
    float cx = (float)x + 70.0f, cy = (float)y + (float)h * 0.55f, R = 56.0f;
    float done = s16 < 16u ? ((float)s + dv_step_phase()) / (float)len : 0.0f, boom = dv_clampf(v.boom_env, 0.0f, 1.0f);
    for (int r = 1; r <= 3; r++) dv_arc(fb, cx, cy, R * (float)r / 3.0f, 1.0f, 0.0f, 1.0f, DV_C_PANEL);
    float la = (float)(len - lead) / (float)len;            /* the lead: the last part of the circle */
    dv_arc(fb, cx, cy, R, 3.0f, la, 1.0f, DV_C_LINE);
    for (int k2 = 0; k2 < 10; k2++) {                       /* the sweep and its wake */
        float a = done - (float)k2 * 0.012f, sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        dv_line_glow(fb, cx, cy, cx + R * sa, cy - R * ca, 2.0f, done >= la ? DV_C_K4 : DV_C_LIME, (1.0f - (float)k2 * 0.1f) * 0.6f);
    }
    unsigned shot = last_shot;
    if (shot < NSHOT && sounding(shot)) {
        float a = done, bx = cx + R * 0.7f * dv_sin(a), by = cy - R * 0.7f * dv_sin(a + 0.25f);
        dv_glow(fb, bx, by, 20.0f, DV_C_K2, 1.0f);
        dv_arc(fb, bx, by, 10.0f, 1.5f, 0.0f, 1.0f, DV_C_TEXT);
    }
    dv_glow(fb, cx, cy, 10.0f + boom * 30.0f, DV_C_LIME, 0.3f + boom);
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
    dv_text(fb, DV_FONT_SMALL, x, y, 0, text, boom > 0.3f ? DV_C_TEXT : DV_C_LIME);
    p = put_number(text, s + 1); *p = 0;
    dv_text(fb, DV_FONT_LARGE, x + w - 2, y + (int)((float)h * 0.3f), 2, text, DV_C_TEXT);
    p = put(text, "OF "); p = put_number(p, len); *p = 0;
    dv_text(fb, DV_FONT_SMALL, x + w - 2, y + (int)((float)h * 0.3f) + 30, 2, text, DV_C_DIM);
    dv_text(fb, DV_FONT_SMALL, x + w - 2, y + h - 16, 2, shot < NSHOT ? SHOT_NAMES[shot] : "STEP",
            shot < NSHOT && sounding(shot) ? DV_C_K2 : DV_C_FAINT);
}

const dv_machine_t DV_PHRASE_BOX = {
    "PHRASE BOX", "PHRASE", 2, NPARAM, 4, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render, action, key,
    visual, leds, 0,
};
