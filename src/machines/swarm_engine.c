/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Swarm Engine: a chord of four drone voices, each a centre oscillator plus three detuned ones
 * (16 oscillators), that never stands still. Rebuilt 2026-11-25 (Diogo: "muito podre, sempre o
 * mesmo som"): the old one was one fixed chord with one slow filter sweep.
 *
 * What moves, and why it stays hypnotic rather than random:
 * - The swarm flocks (DRIFT). Each voice breathes on its own slow cycle, 3, 5, 7 and 11 beats long,
 *   so the balance of the chord turns over and only lines up again after 1155 beats; each
 *   oscillator's detune wanders to a new place every bar, so the beating changes. Every cycle is
 *   counted in beats, so the movement stays in time with the track.
 * - The chord travels (CHANGE, PATH). Every 1, 2, 4 or 8 bars the root steps along a four-chord
 *   path and the voices glide there (GLIDE), the swarm migrating rather than jumping.
 * - The swarm pulses (PULSE, HITS, DECAY). A sixteen-step pattern opens the level and the filter;
 *   PULSE 0 is a pure drone, 100 fully chopped. DRIFT also bends the pattern a little each bar
 *   (a step added or dropped, on an eight-bar cycle), never the downbeat.
 * - The filter (TONE, RESO) sweeps over eight bars (MOVE) and opens with each pulse.
 *
 * Waves: band-limited saw, pulse, XOR-folded saw (metallic) and an XOR swarm between neighbouring
 * oscillators (1-bit ring mod). The keyboard is the pulse's step editor on every page, as on Perc
 * Box: the sixteen white keys switch the steps, the first black key CLEARs them. HITS and SEED
 * rewrite the steps only when they are turned (GEN remembers what the steps came from), so presets
 * keep edits. SEQ rolls a new seed: a new pattern. PLAY always starts on the home chord.
 *
 * Ported from the Drelvarom program; there the four voices have an output each, here they
 * are summed into the track's channel. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTEP 16
enum {
    TUNE, SPREAD, CHORD, WAVE, DRIFT, CHANGE, PATH, GLIDE, PULSE, HITS, DECAY, SEED, TONE, RESO, MOVE, FOLD,
    GEN,                            /* the HITS and SEED the steps were written from */
    S_STEP, NPARAM = S_STEP + NSTEP
};
enum { NCHORD = 6, NPATH = 4 };
static const char *const CHORDS[NCHORD] = {"ROOT", "5TH", "MIN7", "SUS", "MIN9", "CLUSTR"};
static const char *const WAVES[4] = {"SAW", "PULSE", "FOLD", "XOR"};
static const char *const CHANGES[5] = {"OFF", "1 BAR", "2 BAR", "4 BAR", "8 BAR"};
static const char *const PATHS[NPATH] = {"MINOR", "DORIAN", "PEDAL", "WIDE"};
#define SIXTEEN(...) {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, \
    {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, \
    {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}
static const dv_param_t PARAMS[NPARAM] = {
    {"TUNE", -24, 24, 7, 0},  {"SPREAD", 0, 100, 30, 0}, {"CHORD", 0, NCHORD - 1, 2, CHORDS}, {"WAVE", 0, 3, 0, WAVES},
    {"DRIFT", 0, 100, 55, 0}, {"CHANGE", 0, 4, 3, CHANGES}, {"PATH", 0, NPATH - 1, 0, PATHS}, {"GLIDE", 0, 100, 45, 0},
    {"PULSE", 0, 100, 45, 0}, {"HITS", 1, NSTEP, 5, 0}, {"DECAY", 0, 100, 40, 0},    {"SEED", 0, 127, 9, 0},
    {"TONE", 0, 100, 48, 0},  {"RESO", 0, 100, 30, 0},  {"MOVE", 0, 100, 40, 0},     {"FOLD", 0, 100, 40, 0},
    {"GEN", -1, 32767, -1, 0},
    SIXTEEN("STEP", 0, 1, 0, 0),
};
static const int8_t LAYOUT[4][4] = {
    {TONE, RESO, CHORD, PULSE}, {TUNE, SPREAD, WAVE, FOLD}, {DRIFT, CHANGE, PATH, GLIDE}, {HITS, DECAY, SEED, MOVE}};
static const char *const PAGES[4] = {"SOUND", "SWARM", "MOVE", "PULSE"};

/* the four voices of each chord, in pitch units (1536 an octave, 128 a semitone) */
static const int16_t CHORD_OF[NCHORD][4] = {
    {0, 0, 12 * 128, 12 * 128},              /* root and octave, doubled: the widest beating */
    {0, 7 * 128, 12 * 128, 19 * 128},        /* fifths */
    {0, 7 * 128, 10 * 128, 15 * 128},        /* minor seventh, open: root, fifth, flat seventh, minor tenth */
    {0, 5 * 128, 7 * 128, 12 * 128},         /* suspended */
    {0, 10 * 128, 14 * 128, 15 * 128},       /* minor ninth: the seventh, ninth and tenth rub */
    {0, 70, 150, 230}};                      /* a cluster inside a semitone */
/* the root's path, in semitones, one chord per CHANGE. Chosen so a minor seventh on every root stays in
 * the key over a kick on the root: MINOR i iv i v (Gm7 Cm7 Gm7 Dm7 in G), DORIAN i ii i v (Am7),
 * PEDAL mostly home, WIDE i v iv v-below. (The first set walked to F minor: an A flat on a G kick.) */
static const int8_t PATH_OF[NPATH][4] = {{0, 5, 0, 7}, {0, 2, 0, 7}, {0, 0, 0, 5}, {0, 7, 5, -5}};
static const int16_t DETUNE[4] = {0, 26, -38, 64};   /* at SPREAD 100: up to half a semitone */
static const float BREATH_BEATS[4] = {3.0f, 5.0f, 7.0f, 11.0f};

static int16_t values[NPARAM];
static uint32_t phase[4][4], inc[4][4];
static volatile int8_t transpose;
static volatile uint8_t step_now, playing_steps;
static uint8_t bar_steps;            /* sixteenths into the bar (audio) */
static uint32_t bars;                /* bars since start (audio) */
static uint16_t mutated;             /* this bar's steps after DRIFT bent them (audio, shown) */
static dv_rng_t walk_rng = {0x2545F491u};

static struct {
    float drift, glide_log2, decay, pulse, cutoff_oct, res, move, spread;
} k;
static struct {
    float units[4][4];               /* where each oscillator is (gliding), pitch units */
    float wander[4][4], wander_to[4][4];
    float breath[4];                 /* the voices' breathing phases, in turns */
    float breath_inc;                /* per sample: one beat */
    float gain[4];                   /* the voice gains now (ramped) */
    float env, sweep, sweep_inc, run;
    int chord_step;                  /* where on PATH */
    dv_svf2_t tone;
} v;
static volatile float shown_env, shown_gain[4], shown_phase[4][4];
static uint16_t bend_steps(uint32_t bar);

/* the steps from HITS and SEED: hits spread evenly (Euclid), turned by the seed so they mostly land
 * off the beat, the first hit of the bar kept on a step the kick does not own */
static void write_steps(void)
{
    int gen = values[HITS] * 128 + values[SEED];
    if (gen == values[GEN]) return;
    values[GEN] = (int16_t)gen;
    static const int8_t turn[8] = {2, 3, 1, 6, 2, 5, 3, 7};
    int hits = values[HITS], rot = turn[values[SEED] & 7] + (values[SEED] >> 3) % 3;
    for (int i = 0; i < NSTEP; i++) values[S_STEP + i] = 0;
    for (int i = 0; i < NSTEP; i++)
        if ((i * hits) % NSTEP < hits) values[S_STEP + (i + rot) % NSTEP] = 1;
}

static void update(void)
{
    write_steps();
    k.drift = (float)values[DRIFT] * 0.01f;
    k.spread = (float)values[SPREAD] * 0.01f;
    k.glide_log2 = dv_log2(dv_settle_ms(20.0f * dv_exp2((float)values[GLIDE] * 0.0765f)));   /* settles in 20 ms .. 4 s */
    k.decay = dv_settle_ms(30.0f * dv_exp2((float)values[DECAY] * 0.0565f));      /* 30 ms .. 1.5 s */
    k.pulse = (float)values[PULSE] * 0.01f;
    k.cutoff_oct = (float)values[TONE] * 0.075f;                                   /* 80 Hz .. 14 kHz */
    k.res = (float)values[RESO] * 1.1f;
    k.move = (float)values[MOVE] * 0.025f;                                         /* up to 2.5 octaves */
    mutated = bend_steps(dv_song_step() / NSTEP);
}

static float target_units(int voice, int osc)
{
    int root = values[CHANGE] ? PATH_OF[values[PATH]][v.chord_step & 3] : 0;
    return 3.0f * 1536.0f + (float)(values[TUNE] + transpose + root) * 128.0f + (float)CHORD_OF[values[CHORD]][voice]
         + (float)DETUNE[osc] * k.spread + v.wander[voice][osc];
}

int dv_swarm_chord(void) { return values[CHANGE] ? PATH_OF[values[PATH]][v.chord_step & 3] : 0; }

static void reset(void)
{
    bar_steps = 0;
    bars = 0;
    v.chord_step = 0;                  /* every start is on the home chord */
    v.run = 0.0f;
}

static void init(void)
{
    dv_rng_t rng = {0x7F4A7C15u};
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    for (int a = 0; a < 4; a++) {
        for (int o = 0; o < 4; o++) phase[a][o] = dv_rng_u32(&rng);
        v.breath[a] = (float)a * 0.23f;
        v.gain[a] = 1.0f;
    }
    transpose = 0;
    update();
    reset();
    for (int a = 0; a < 4; a++)
        for (int o = 0; o < 4; o++) v.units[a][o] = target_units(a, o);
}

static void action(void)
{
    values[SEED] = (int16_t)((values[SEED] + 1) & 127);
    update();
}

static const int8_t WHITE[NSTEP] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static void key(int note)
{
    if (note < 0) return;
    for (int i = 0; i < NSTEP; i++)
        if (WHITE[i] == note) values[S_STEP + i] = (int16_t)!values[S_STEP + i];
    if (note == 1)
        for (int i = 0; i < NSTEP; i++) values[S_STEP + i] = 0;
    mutated = bend_steps(dv_song_step() / NSTEP);
}

static uint32_t leds(void)
{
    uint32_t on = 0;
    int now = dv_is_playing() && playing_steps ? step_now : -1;
    for (int i = 0; i < NSTEP; i++)
        if ((values[S_STEP + i] != 0) != (now == i)) on |= 1u << WHITE[i];
    return on;
}

/* this bar's pattern: the steps, bent by DRIFT on an eight-bar cycle (a step added or dropped, never
 * step 1); the same eight bars come round again, so it breathes without wandering off */
static uint16_t bend_steps(uint32_t bar)
{
    uint16_t m = 0;
    for (int i = 0; i < NSTEP; i++) if (values[S_STEP + i]) m |= (uint16_t)(1u << i);
    dv_rng_t r = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u) ^ ((bar & 7u) * 0x85EBCA6Bu)};
    int flips = (int)(k.drift * 2.4f);                 /* 0 .. 2 a bar */
    for (int f = 0; f < flips; f++) {
        uint32_t x = dv_rng_u32(&r);
        int at = 1 + (int)(x % (NSTEP - 1u));
        if ((x >> 16) % 100u < 60u) m ^= (uint16_t)(1u << at);
    }
    return m;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    static const uint8_t every[5] = {0, 1, 2, 4, 8};
    v.sweep_inc = 1.0f / (128.0f * step_len);         /* one turn in eight bars */
    v.breath_inc = 1.0f / (4.0f * step_len);           /* a beat */
    playing_steps = 1;
    bar_steps = (uint8_t)(dv_song_step() % NSTEP);     /* the bar and the step: the song's (dv_song_step) */
    bars = dv_song_step() / NSTEP;
    v.chord_step = values[CHANGE] ? (int)(bars / every[values[CHANGE]]) : 0;
    if (bar_steps == 0) {
        /* the oscillators wander somewhere new each bar */
        for (int a = 0; a < 4; a++)
            for (int o = 1; o < 4; o++) v.wander_to[a][o] = dv_rng_bipolar(&walk_rng) * 48.0f * k.drift;
        mutated = bend_steps(bars);
    }
    step_now = bar_steps;
    if (mutated & (1u << bar_steps)) v.run = bar_steps == 0 ? 1.0f : 0.8f;   /* a pulse: opens on the next samples */
}

static void render(float *out, unsigned n)
{
    int wave = values[WAVE];
    float fold_amt = (float)values[FOLD] * 0.01f;
    float playing = dv_is_playing() ? 1.0f : 0.0f;

    /* once a call: pitches glide and wander, the voices breathe */
    float glide = 1.0f - dv_exp2((float)n * k.glide_log2), walk = (float)n * (1.0f / 16000.0f);
    for (int a = 0; a < 4; a++) {
        for (int o = 0; o < 4; o++) {
            v.wander[a][o] += (v.wander_to[a][o] - v.wander[a][o]) * walk;
            v.units[a][o] += (target_units(a, o) - v.units[a][o]) * glide;
            inc[a][o] = (uint32_t)(dv_pitch_hz(dv_clampf(v.units[a][o], 0.0f, 14000.0f)) * (4294967296.0f / (float)DV_FS));
        }
        v.breath[a] = dv_song_cycle((unsigned)(BREATH_BEATS[a] * 4.0f)) + (float)a * 0.23f;   /* on the beat */
        if (v.breath[a] >= 1.0f) v.breath[a] -= 1.0f;
    }
    float gain_to[4], gain_step[4];
    for (int a = 0; a < 4; a++) {
        gain_to[a] = (1.0f - 0.75f * k.drift * (0.5f + 0.5f * dv_sin(v.breath[a]))) * playing;
        gain_step[a] = (gain_to[a] - v.gain[a]) / (float)n;
    }
    v.sweep = dv_song_cycle(128u);                     /* eight bars, from the song start */
    float sweep = dv_sin(v.sweep) * k.move;

    uint32_t *ph = &phase[0][0];
    const uint32_t *in = &inc[0][0];
    for (unsigned i = 0; i < n; i++) {
        /* the pulse: rises over ~2 ms towards the hit, then decays */
        if (v.run > 0.0f) {
            v.env += (v.run - v.env) * 0.03f;
            if (v.env >= v.run * 0.97f) v.run = 0.0f;
        } else {
            v.env *= k.decay;
        }
        if ((i & 15u) == 0u) {               /* the filter every 16 samples: knob, sweep, pulse */
            float oct = k.cutoff_oct + sweep + v.env * k.pulse * 2.6f;
            dv_svf2_set(&v.tone, 80.0f * dv_exp2(dv_clampf(oct, 0.0f, 7.5f)), k.res);
        }
        float voice[4];
        for (int a = 0; a < 4; a++) v.gain[a] += gain_step[a];
        if (wave == 0) {
            for (int a = 0; a < 4; a++) {
                int32_t acc = 0;
                float blep = 0.0f;
                for (int o = 0; o < 4; o++) {
                    int j = a * 4 + o;
                    uint32_t before = ph[j], p = ph[j] = before + in[j];
                    acc += (int32_t)(p >> 5) - 0x4000000;          /* the ramp, -1..1 in Q26 */
                    if (p < before) {                              /* just wrapped: smooth the step after */
                        float t = (float)p / (float)in[j];
                        blep -= t + t - t * t - 1.0f;
                    } else if (p + in[j] < p) {                    /* wraps next: smooth the step before */
                        float t = -(float)(0u - p) / (float)in[j];
                        blep -= t * t + t + t + 1.0f;
                    }
                }
                voice[a] = (float)acc * (1.0f / 67108864.0f) + blep;
            }
        } else if (wave == 1) {
            for (int a = 0; a < 4; a++) {
                float acc = 0.0f;
                for (int o = 0; o < 4; o++) {
                    int j = a * 4 + o;
                    uint32_t p = (ph[j] += in[j]);
                    acc += dv_pulse_blep((float)p * (1.0f / 4294967296.0f), (float)in[j] * (1.0f / 4294967296.0f), 0.5f);
                }
                voice[a] = acc * 0.73f;
            }
        } else if (wave == 2) {
            for (int a = 0; a < 4; a++) {
                float acc = 0.0f;
                for (int o = 0; o < 4; o++) {
                    int j = a * 4 + o;
                    float pf = (float)(ph[j] += in[j]) * (1.0f / 4294967296.0f);
                    acc += dv_sin(pf + (0.25f + fold_amt * 0.55f) * dv_sin(pf * 2.0f));
                }
                voice[a] = acc * 0.85f;
            }
        } else {
            for (int o = 0; o < 16; o++) ph[o] += in[o];
            for (int a = 0; a < 4; a++) {
                float acc = 0.0f;
                for (int o = 0; o < 4; o++) {
                    float p0 = (float)phase[a][o] * (1.0f / 4294967296.0f);
                    float p1 = (float)phase[a][(o + 1) & 3] * (1.0f / 4294967296.0f);
                    acc += dv_sin(p0 + (0.2f + 0.45f * fold_amt) * dv_sin(p1));
                }
                voice[a] = acc * 0.85f;
            }
        }
        if (fold_amt > 0.02f && wave < 2) {
            for (int a = 0; a < 4; a++) {
                float x = voice[a] * (1.0f + fold_amt * 1.1f);
                voice[a] = dv_softclip(x - 0.28f * fold_amt * dv_sin(x * 0.6f));
            }
        }
        float sum = voice[0] * v.gain[0] + voice[1] * v.gain[1] + voice[2] * v.gain[2] + voice[3] * v.gain[3];
        float level = 1.0f - k.pulse * (1.0f - v.env);       /* PULSE 0: the drone; 100: only the pulses */
        out[i] = dv_softclip(dv_svf2_lp(&v.tone, sum * 0.15f) * 1.6f * level);   /* headroom below the clip */
    }
    shown_env = v.env;
    for (int a = 0; a < 4; a++) {
        shown_gain[a] = v.gain[a];
        for (int o = 0; o < 4; o++) shown_phase[a][o] = (float)phase[a][o] * (1.0f / 4294967296.0f);
    }
}

/* the picture: the swarm itself. Each of the four voices is a flock of oscillators circling the middle
   on its own tilted orbit, the orbit breathing with the voice's level; every pulse throws the flocks
   out and lights them. The sixteen steps ring the swarm, the bent ones (DRIFT) dimmer, the one playing
   white. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    const uint16_t col[4] = {DV_C_LIME, DV_C_K2, DV_C_K3, DV_C_TEXT};
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f - 4.0f, t = dv_ui_time();
    float pulse = dv_clampf(shown_env * k.pulse * 1.5f, 0.0f, 1.0f);
    for (int a = 0; a < 4; a++) {
        float g = dv_clampf(shown_gain[a], 0.0f, 1.0f), tilt = (float)a * 0.125f + t * 0.004f;
        float rx = 34.0f + (float)a * 15.0f + pulse * 12.0f, ry = rx * (0.36f + 0.1f * (float)a);
        for (int o = 0; o < 4; o++) {
            float ph = shown_phase[a][o];
            for (int tr = 0; tr < 4; tr++) {                /* each oscillator with a short trail */
                float q = ph - (float)tr * 0.02f;
                float ex = rx * dv_sin(q), ey = ry * dv_sin(q + 0.25f);
                float px = cx + ex * dv_sin(tilt + 0.25f) - ey * dv_sin(tilt), py = cy + ex * dv_sin(tilt) + ey * dv_sin(tilt + 0.25f);
                if (!tr) { dv_glow(fb, px, py, 10.0f + pulse * 8.0f, col[a], (0.35f + 0.7f * g) * (0.6f + pulse)); dv_disc(fb, px, py, 2.2f, DV_C_TEXT); }
                else dv_disc(fb, px, py, 2.0f - (float)tr * 0.35f, dv_mix565(DV_C_BASE, col[a], (0.5f - (float)tr * 0.12f) * (0.4f + g)));
            }
        }
    }
    dv_glow(fb, cx, cy, 12.0f + pulse * 16.0f, DV_C_LIME, 0.2f + pulse * 0.8f);
    for (int i = 0; i < NSTEP; i++) {
        float f = ((float)i + 0.5f) / (float)NSTEP, px = (float)x + 8.0f + f * (float)(w - 16), py = (float)(y + h - 6);
        int on = (mutated >> i) & 1, set = values[S_STEP + i] != 0, now = s16 < 16u && playing_steps && i == step_now;
        if (now && on) dv_glow(fb, px, py, 9.0f, DV_C_LIME, 1.0f);
        dv_disc(fb, px, py, on ? 2.4f : 1.2f, now ? DV_C_TEXT : on ? (set ? DV_C_LIME : DV_C_DEEP) : set ? DV_C_DIM : DV_C_LINE);
    }
}

const dv_machine_t DV_SWARM_ENGINE = {
    "SWARM ENGINE", "SWARM", 5, NPARAM, 4, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, 0,
};
