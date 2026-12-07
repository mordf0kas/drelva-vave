/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Bleeps: techno bleeps, from the Drelvarom program of the same name. A pure sine with a short pitch
 * envelope (it drops onto the note from up to two octaves above), a soft low-pass and an exponential
 * decay, into its own clock-synced echo with a dark feedback path.
 *
 * It is played by an eight-stage sequencer in the manner of the ML-185: each stage has a PITCH, a
 * LENGTH in pulses (1 to 8) and a GATE mode (REST, SINGLE: one note on the first pulse, MULTI: a note
 * on every pulse, HOLD: one long note). STAGES sets how many play. SEQ rolls a new pattern from SEED in
 * a dark scale: sparse, with some repeats and holds; accented notes ring longer and louder.
 * The keyboard edits the stages on every page: the first eight white keys pick the stage (STEP, shown on
 * the STEP page); the black keys set its gate, REST, SINGLE, MULTI or HOLD, and the fifth one switches
 * its ACCENT. The white keys light the stages that sound, the stage playing blinks through; the black
 * keys light the chosen stage's gate and accent. ROOT moves the key.
 *
 * So that the figure never plays the same twice, it moves on two slow cycles counted in bars (page
 * MOVE): TONE and DECAY breathe over sixteen bars and the echo's feedback swells over eight (MOVE: how
 * far), and on every pass through the stages a few notes (VARY: how many) jump an octave or play as
 * a ghost, softer; never the first one, and none drops out. The stored pattern does not change.
 *
 * Not like the original in one thing: the sine is never restarted and every note rises over about a
 * millisecond from where the last one is, so a note that starts while another still rings does not
 * click. Memory: the echo is 4 KB (16-bit, a quarter of the sample rate). */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTAGE 8
#define ECHO_LEN 4096u                         /* at 1/6 of the sample rate (7350 Hz): ~557 ms max */
#define ECHO_DECIM 6u
enum { STAGES, SCALE, OCTS, SEED, PENV, PDEC, DECAY, TONE, ECHO, TIME, FDBK, ROOT, STEP,
       S_PITCH, S_LEN = S_PITCH + NSTAGE, S_GATE = S_LEN + NSTAGE, S_ACC = S_GATE + NSTAGE, MOVE = S_ACC + NSTAGE, VARY,
       NPARAM };
enum { REST, SINGLE, MULTI, HOLD };
static const char *const SCALES[4] = {"PHRYG", "MINOR", "FIFTHS", "ROOTS"};
static const char *const TIMES[4] = {"1/16", "1/8", "3/16", "1/4"};
static const char *const GATES[4] = {"REST", "SINGLE", "MULTI", "HOLD"};
static const char *const ON_OFF[2] = {"OFF", "ON"};
#define EIGHT(...) {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}
static const dv_param_t PARAMS[NPARAM] = {
    {"STAGES", 1, 8, 7, 0},  {"SCALE", 0, 3, 0, SCALES}, {"OCTS", 1, 2, 2, 0},   {"SEED", 0, 127, 11, 0},
    {"P.ENV", 0, 24, 12, 0}, {"P.DEC", 0, 100, 25, 0},   {"DECAY", 0, 100, 30, 0}, {"TONE", 0, 100, 60, 0},
    {"ECHO", 0, 100, 45, 0}, {"TIME", 0, 3, 2, TIMES},   {"FEEDBK", 0, 100, 55, 0}, {"ROOT", -12, 12, 7, 0},
    {"STEP", 1, 8, 1, 0},
    EIGHT("PITCH", -12, 19, 0, 0),
    EIGHT("LENGTH", 1, 8, 1, 0),
    EIGHT("GATE", 0, 3, 1, GATES),
    EIGHT("ACCENT", 0, 1, 0, ON_OFF),
    {"MOVE", 0, 100, 50, 0}, {"VARY", 0, 100, 25, 0},
};
enum { PAGE_VOICE, PAGE_SEQ, PAGE_ECHO, PAGE_MOVE, PAGE_STEP, NPAGE };
static int8_t LAYOUT[NPAGE][4] = {
    {TONE, DECAY, PENV, ECHO}, {STAGES, SCALE, OCTS, SEED}, {TIME, FDBK, PDEC, ROOT}, {MOVE, VARY, -1, -1},
    {STEP, S_PITCH, S_LEN, S_GATE}};
static const char *const PAGES[NPAGE] = {"VOICE", "SEQ", "ECHO+", "MOVE", "STEP"};

static int16_t values[NPARAM];
static volatile uint8_t stage_now, pulse_now, running;
static volatile int8_t transpose;
static uint8_t held;                            /* KEYS: a key (or the lane) holds the note (audio) */
static int16_t echo[ECHO_LEN];
static struct { float decay_ms, penv_decay, penv_amount, cutoff, echo, feedback, move; } k;
static struct {
    float phase, env, target, penv, pitch, gate_left, attack_left;
    float read_lp, fb_lp, acc;
    uint32_t write, delay;
    uint8_t quarter;
    dv_svf2_t tone;
    uint32_t steps, passes;          /* since the start, for the slow cycles and the variations */
    float decay, fb_move;            /* DECAY and the feedback as they move */
    int8_t shift[NSTAGE];            /* this pass: +-12 an octave, 1 a ghost (softer) */
} v;
static float shown[32];                         /* the last notes' levels, for the picture */

/* a new pattern from the seed in a dark scale: sparse, with some repeats and holds */
static void generate(void)
{
    /* weighted: the root three times in eight, so a figure circles the key instead of settling on the
       fifth (seed 11 sat on D under a G kick) */
    static const int8_t scales[4][8] = {
        {0, 0, 0, 1, 3, 7, 10, 12},     /* phrygian */
        {0, 0, 0, 3, 5, 7, 10, 12},     /* natural minor */
        {0, 0, 0, 7, 7, 12, -5, 12},    /* root and fifths */
        {0, 0, 0, 12, 12, -12, 0, 24},  /* root and octaves */
    };
    dv_rng_t rng = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    int octs = values[SCALE] >= 2 ? 1 : values[OCTS];        /* the fifths and octaves already span two */
    for (int i = 0; i < NSTAGE; i++) {
        uint32_t r = dv_rng_u32(&rng);
        int pitch = scales[values[SCALE]][r % 8u];
        if (pitch > 0 && pitch < 12) pitch += 12 * (int)((r >> 8) % (uint32_t)octs);   /* the root stays home */
        int g = (int)((r >> 16) % 100u), l = (int)((r >> 24) % 100u);
        values[S_PITCH + i] = (int16_t)(pitch > 19 ? pitch - 12 : pitch);
        values[S_GATE + i] = (int16_t)(g < 22 ? REST : g < 40 ? MULTI : g < 48 ? HOLD : SINGLE);
        values[S_LEN + i] = (int16_t)(l < 45 ? 1 : l < 75 ? 2 : 3 + (int)(r & 1u));
        values[S_ACC + i] = (int16_t)(dv_rng_u32(&rng) % 100u < 30u);
    }
    values[S_PITCH] = 0;                        /* starts on the root, and sounds */
    if (values[S_GATE] == REST) values[S_GATE] = SINGLE;
}

static void update(void)
{
    int stage = values[STEP] - 1;
    LAYOUT[PAGE_STEP][1] = (int8_t)(S_PITCH + stage);
    LAYOUT[PAGE_STEP][2] = (int8_t)(S_LEN + stage);
    LAYOUT[PAGE_STEP][3] = (int8_t)(S_GATE + stage);
    float decay_ms = 20.0f * dv_exp2((float)values[DECAY] * 0.0563f);      /* 20 ms .. 900 ms */
    float pdec_ms = 2.0f * dv_exp2((float)values[PDEC] * 0.0623f);         /* 2 ms .. 150 ms */
    k.decay_ms = decay_ms;
    v.decay = dv_settle_ms(decay_ms);
    k.penv_decay = dv_settle_ms(pdec_ms);
    k.penv_amount = (float)values[PENV];                                    /* semitones above the note */
    k.cutoff = 260.0f * dv_exp2((float)values[TONE] * 0.0426f);            /* about 260 Hz .. 5 kHz */
    k.echo = (float)values[ECHO] * 0.01f;
    k.feedback = (float)values[FDBK] * (1.0f / 110.0f);
    k.move = (float)values[MOVE] * 0.01f;
    dv_svf2_set(&v.tone, k.cutoff, 10.0f);
}

static void reset(void)
{
    running = 0;
    v.steps = v.passes = 0;
    for (int i = 0; i < NSTAGE; i++) v.shift[i] = 0;
}

/* a new pass: a few stages (never the first) jump an octave or turn ghost, from SEED and the pass */
static void vary(void)
{
    dv_rng_t rng = {0x85EBCA6Bu ^ (v.passes++ * 2246822519u) ^ ((uint32_t)values[SEED] << 20)};
    v.shift[0] = 0;
    for (int i = 1; i < NSTAGE; i++) {
        uint32_t r = dv_rng_u32(&rng);
        int p = values[S_PITCH + i], jump = p <= 7 ? 12 : p >= 12 ? -12 : 1;
        v.shift[i] = (int8_t)((int)(r % 100u) >= values[VARY] ? 0 : (r >> 8) % 3u ? jump : 1);
    }
}

static void init(void)
{
    held = 0;
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    for (unsigned i = 0; i < ECHO_LEN; i++) echo[i] = 0;
    v.read_lp = v.fb_lp = v.acc = 0.0f;
    v.quarter = 0;
    v.write = 0;
    v.delay = (uint32_t)((float)DV_FS * 15.0f / 134.0f * 3.0f / (float)ECHO_DECIM);
    generate();
    update();
    dv_svf2_set(&v.tone, k.cutoff, 10.0f);
    reset();
}

static void action(void)
{
    values[SEED] = (int16_t)((values[SEED] + 1) & 127);
    generate();
}

static const int8_t WHITE[NSTAGE] = {0, 2, 4, 6, 7, 9, 11, 12};
static const int8_t BLACK[5] = {1, 3, 5, 8, 10};          /* REST, SINGLE, MULTI, HOLD, ACCENT */

static void key(int note)
{
    if (note < 0) return;
    int stage = values[STEP] - 1;
    for (int i = 0; i < NSTAGE; i++)
        if (WHITE[i] == note) { values[STEP] = (int16_t)(i + 1); update(); }
    for (int g = 0; g < 4; g++)
        if (BLACK[g] == note) values[S_GATE + stage] = (int16_t)g;
    if (BLACK[4] == note) values[S_ACC + stage] = (int16_t)!values[S_ACC + stage];
}

static uint32_t leds(void)
{
    int stage = values[STEP] - 1, now = dv_is_playing() && running ? stage_now : -1;
    uint32_t on = 1u << BLACK[values[S_GATE + stage]];
    if (values[S_ACC + stage]) on |= 1u << BLACK[4];
    for (int i = 0; i < NSTAGE; i++)
        if ((i < values[STAGES] && values[S_GATE + i] != REST) != (now == i)) on |= 1u << WHITE[i];
    return on;
}

static void trigger(int stage, float pulse_len, int pulses, int mode)
{
    int acc = values[S_ACC + stage] != 0;
    v.target = (acc ? 0.75f : 0.55f) * (v.shift[stage] == 1 ? 0.5f : 1.0f);
    v.attack_left = 44.0f;                      /* about 1 ms up from wherever the level is */
    v.penv = 1.0f;
    v.pitch = (float)(values[ROOT] + values[S_PITCH + stage] + transpose + (v.shift[stage] != 1 ? v.shift[stage] : 0));
    v.gate_left = mode == HOLD ? pulse_len * (float)pulses : pulse_len * 0.5f;
    for (int i = 31; i > 0; i--) shown[i] = shown[i - 1];
    shown[0] = acc ? 1.0f : 0.7f;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    /* the echo follows the clock: 1/16, 1/8, 3/16 or 1/4, at 1/6 of the sample rate */
    static const uint8_t steps[4] = {1, 2, 3, 4};
    uint32_t d = (uint32_t)(step_len * (float)steps[values[TIME]] / (float)ECHO_DECIM);
    v.delay = d < 1u ? 1u : d > ECHO_LEN - 1u ? ECHO_LEN - 1u : d;

    /* the slow cycles: TONE and DECAY over sixteen bars, the feedback over eight (from song position) */
    uint32_t song = dv_song_step();
    float t16 = (float)(song & 255u) * (1.0f / 256.0f), t8 = (float)(song & 127u) * (1.0f / 128.0f);
    float tone_oct = k.move * 1.1f * dv_sin(t16), decay_oct = k.move * 0.9f * dv_sin(t16 + 0.3f);
    dv_svf2_set(&v.tone, k.cutoff * dv_exp2(tone_oct), 10.0f);
    v.decay = dv_settle_ms(k.decay_ms * dv_exp2(decay_oct));
    v.fb_move = k.move * 0.22f * (0.5f - 0.5f * dv_sin(t8 + 0.25f));
    if (dv_keys_on(&DV_BLEEPS)) {                  /* KEYS: the keys play it */
        for (int i = 0; i < 32; i++) shown[i] *= 0.9f;
        return;
    }

    /* the stage and its pulse from the song position (never counted here): the stages' pulses add up to
       a cycle that starts at the song start, so a new pattern (SEQ) or an edit plays where it would have */
    uint32_t total = 0;
    for (int i = 0; i < values[STAGES]; i++) total += (uint32_t)values[S_LEN + i];
    if (!total) return;
    uint32_t left = song % total;
    int stage = 0;
    while (left >= (uint32_t)values[S_LEN + stage]) left -= (uint32_t)values[S_LEN + stage++];
    int pulse = (int)left;
    if (!running || (stage == 0 && pulse == 0)) {   /* each cycle varies, numbered by the song */
        running = 1;
        v.passes = song / total;
        vary();
    }
    stage_now = (uint8_t)stage;
    pulse_now = (uint8_t)pulse;
    int mode = values[S_GATE + stage];
    if ((mode == MULTI || (pulse == 0 && (mode == SINGLE || mode == HOLD))))
        trigger(stage, step_len, values[S_LEN + stage], mode);
    for (int i = 0; i < 32; i++) shown[i] *= 0.9f;
}

/* KEYS: a note from the keys, the same bleep; it holds while the key is down */
static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (!on) return;
    v.target = 0.6f;
    v.attack_left = 44.0f;
    v.penv = 1.0f;
    v.pitch = (float)(values[ROOT] + semi);        /* over C4: ROOT 7, G4 */
    v.gate_left = 0.0f;
    for (int i = 31; i > 0; i--) shown[i] = shown[i - 1];
    shown[0] = 0.8f;
}

static void render(float *out, unsigned n)
{
    float inv_fs = 1.0f / (float)DV_FS;
    for (unsigned i = 0; i < n; i++) {
        /* level: up over ~1 ms from wherever it is, then an exponential decay (HOLD keeps it up) */
        if (v.attack_left > 0.0f) {
            v.env += (v.target - v.env) / v.attack_left;
            v.attack_left -= 1.0f;
        } else if (!(v.gate_left > 0.0f && values[S_GATE + stage_now] == HOLD) && !held) {
            v.env *= v.decay;
        }
        if (v.gate_left > 0.0f) v.gate_left -= 1.0f;
        v.penv *= k.penv_decay;
        float hz = 261.63f * dv_exp2((v.pitch + v.penv * k.penv_amount) * (1.0f / 12.0f));
        v.phase += hz * inv_fs;
        if (v.phase >= 1.0f) v.phase -= 1.0f;
        float voice = dv_svf2_lp(&v.tone, dv_sin(v.phase) * v.env);

        /* the echo: ECHO_DECIM samples averaged in, a smoothed read, a dark one-pole in the feedback */
        float raw = (float)echo[(v.write + ECHO_LEN - v.delay) & (ECHO_LEN - 1u)] * (1.0f / 32767.0f);
        v.read_lp = dv_ftz(v.read_lp + (raw - v.read_lp) * 0.25f);
        v.fb_lp = dv_ftz(v.fb_lp + (v.read_lp - v.fb_lp) * 0.27f);
        v.acc += voice + v.fb_lp * dv_clampf(k.feedback + v.fb_move, 0.0f, 0.92f);
        if (++v.quarter >= ECHO_DECIM) {
            v.quarter = 0;
            echo[v.write] = (int16_t)(dv_softclip(v.acc * (1.0f / (float)ECHO_DECIM)) * 32767.0f);
            v.acc = 0.0f;
            v.write = (v.write + 1u) & (ECHO_LEN - 1u);
        }
        out[i] = dv_softclip(voice + v.read_lp * k.echo);
    }
    v.env = dv_ftz(v.env);
}

/* the picture: the stages as rays from the middle, as long as their pitch, the stage playing bright (a
   rest: a dim ray); every note fires a spark that drifts outward along a spiral with its echoes, so the
   last notes trail away like the delay */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, t = dv_ui_time();
    int stages = values[STAGES], live_stage = s16 < 16u && running ? stage_now : -1;
    for (int i = 0; i < stages; i++) {
        float a = (float)i / (float)stages + t * 0.01f, sa = dv_sin(a), ca = dv_sin(a + 0.25f);
        float len = 16.0f + (float)(values[S_PITCH + i] + 12) * 1.35f;
        int rest = values[S_GATE + i] == REST, now = i == live_stage;
        uint16_t c = rest ? DV_C_LINE : now ? DV_C_TEXT : values[S_ACC + i] ? DV_C_LIME : DV_C_DEEP;
        dv_line(fb, cx + 8.0f * sa, cy - 8.0f * ca, cx + len * sa, cy - len * ca, now ? 3.0f : 2.0f, c);
        for (int p = 0; p < values[S_LEN + i]; p++)        /* its pulses as beads on the ray */
            dv_disc(fb, cx + (len + 4.0f + (float)p * 3.0f) * sa, cy - (len + 4.0f + (float)p * 3.0f) * ca, 1.2f,
                    now && p == pulse_now ? DV_C_TEXT : DV_C_LINE);
        if (now) dv_glow(fb, cx + len * sa, cy - len * ca, 12.0f, DV_C_LIME, 0.9f);
    }
    for (int i = 0; i < 32; i++) {                         /* the sparks and their echoes */
        float e = shown[i];
        if (e < 0.04f) continue;
        float a = (float)i * 0.071f - t * 0.05f, r = 20.0f + (float)i * 2.6f;
        float px = cx + r * dv_sin(a), py = cy - r * 0.62f * dv_sin(a + 0.25f);
        dv_glow(fb, px, py, 6.0f + e * 6.0f, i ? DV_C_K2 : DV_C_TEXT, e);
        dv_disc(fb, px, py, 1.0f + e * 1.5f, DV_C_TEXT);
    }
    dv_glow(fb, cx, cy, 10.0f, DV_C_LIME, 0.3f + shown[0] * 0.6f);
}

const dv_machine_t DV_BLEEPS = {
    "BLEEPS", "BLEEPS", 11, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
