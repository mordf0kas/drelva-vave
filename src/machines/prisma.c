/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Prisma: a macro oscillator. One voice, eight ways to make it (MODEL), each played with the same
 * three knobs: HARM, TIMBRE and MORPH mean what suits the model. A low-pass gate follows: each
 * note opens it and it closes by itself, a VCA, a filter or both (COLOR), the way a vactrol gate
 * sounds. Our own models, written for this instrument:
 *
 *   VA       two saws; HARM detunes the second, TIMBRE turns saw into square, MORPH mixes the second
 *   FOLD     a sine through a wave folder; HARM bends it, TIMBRE folds, MORPH adds the sub octave
 *   FM       two-operator FM; HARM the ratio, TIMBRE the index, MORPH feedback
 *   VOWEL    a buzz through two formants; HARM shifts them, TIMBRE moves A-E-I-O-U, MORPH narrows
 *   PARTIAL  eight harmonics; HARM where the energy sits, TIMBRE odd against even, MORPH how wide
 *   STRING   a plucked string; HARM brightness, TIMBRE how long it rings, MORPH pluck to bow noise
 *   MODAL    a struck object; HARM inharmonic, TIMBRE mallet hardness, MORPH how long it rings
 *   DUST     crackles through a resonance; HARM how many, TIMBRE how high, MORPH how resonant
 *
 * It plays its own generative line, as Mini Axiom does (SEED, HITS, LENGTH, SCALE, EVOLVE). MOVE
 * sweeps TIMBRE with the bars and TMOD lets each note's envelope push it. The oscillators run on
 * through every note and the gate opens from where it is: no jump at a note. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

enum { MODEL, HARM, TIMBRE, MORPH,  SEED, HITS, LENGTH, SCALE,  DECAY, COLOR, RANGE, GLIDE,
       MOVE, RATE, EVOLVE, TMOD, NPARAM };
enum { M_VA, M_FOLD, M_FM, M_VOWEL, M_PARTIAL, M_STRING, M_MODAL, M_DUST, NMODEL };
static const char *const MODEL_NAMES[NMODEL] = {"VA", "FOLD", "FM", "VOWEL", "PARTIAL", "STRING", "MODAL", "DUST"};
#define NSCALE 5
#define NRATE 5
static const int8_t SCALES[NSCALE][7] = {
    {0, 2, 3, 5, 7, 8, 10}, {0, 1, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10}, {0, 3, 5, 7, 10, 12, 15}, {0, 7, 12, 7, 0, 12, 19}};
static const char *const SCALE_NAMES[NSCALE] = {"MINOR", "PHRYG", "DORIAN", "PENTA", "5TH"};
static const uint8_t RATE_BARS[NRATE] = {1, 2, 4, 8, 16};
static const char *const RATE_NAMES[NRATE] = {"1 BAR", "2 BAR", "4 BAR", "8 BAR", "16 BAR"};
static const char *const RANGE_NAMES[3] = {"1 OCT", "2 OCT", "3 OCT"};

static const dv_param_t PARAMS[NPARAM] = {
    {"MODEL", 0, NMODEL - 1, M_MODAL, MODEL_NAMES}, {"HARM", 0, 100, 35, 0}, {"TIMBRE", 0, 100, 45, 0},
    {"MORPH", 0, 100, 55, 0},
    {"SEED", 0, 99, 23, 0}, {"HITS", 1, 16, 5, 0}, {"LENGTH", 3, 16, 11, 0}, {"SCALE", 0, NSCALE - 1, 1, SCALE_NAMES},
    {"DECAY", 0, 100, 50, 0}, {"COLOR", 0, 100, 60, 0}, {"RANGE", 0, 2, 1, RANGE_NAMES}, {"GLIDE", 0, 100, 0, 0},
    {"MOVE", 0, 100, 30, 0}, {"RATE", 0, NRATE - 1, 3, RATE_NAMES}, {"EVOLVE", 0, 100, 25, 0}, {"TMOD", -100, 100, 30, 0},
};
static const int8_t LAYOUT[4][4] = {
    {MODEL, HARM, TIMBRE, MORPH}, {SEED, HITS, LENGTH, SCALE}, {DECAY, COLOR, RANGE, GLIDE}, {MOVE, RATE, EVOLVE, TMOD}};
static const char *const PAGES[4] = {"MODEL", "NOTES", "GATE", "MOVE"};

static int16_t values[NPARAM];
static volatile uint8_t hit[16], degree[16];
static volatile uint8_t pos_step, new_note;
static volatile int8_t transpose;
static int8_t live_semi;                 /* KEYS: the note played (new_note 2) */
static volatile float step_samples = (float)DV_FS * 15.0f / 134.0f;
static uint16_t seen_seed = 0xFFFF, seen_hits, seen_range;
static dv_rng_t evolve_rng = {0x51ED2701u};
#define SCOPE 96
static volatile float scope[SCOPE];        /* the last output, decimated, for the picture */
static volatile float shown_gate;

#define STRING_MAX 1024u                   /* down to 43 Hz */
static struct { float harm, timbre, morph, decay, color, glide, move, tmod; } k;
static struct {
    float phase, phase2, phase3, units, target_units, gate, gate_target, lfo, fb, last;
    float excite;                          /* samples of excitation still to come (STRING, MODAL) */
    unsigned sw;
    dv_svf_t f1, f2, modes[4], lpg, dust;
    dv_rng_t noise;
    int16_t str[STRING_MAX];
    float str_lp;
    unsigned str_w;
    dv_dcblock_t str_dc;
} v = {.units = 4224.0f, .target_units = 4224.0f, .noise = {0x1234567u}};

static void generate(void)
{
    dv_rng_t r = {0x7F4A7C15u ^ (uint32_t)values[SEED] * 2246822519u};
    int notes = 7 * (values[RANGE] + 1);
    for (int i = 0; i < 16; i++) {
        hit[i] = (uint8_t)(((unsigned)i * (unsigned)values[HITS]) % 16u < (unsigned)values[HITS]);
        unsigned d = dv_rng_u32(&r) % (unsigned)notes;
        if (dv_rng_u32(&r) % 3u == 0u) d = 0;
        degree[i] = (uint8_t)d;
    }
    seen_seed = (uint16_t)values[SEED];
    seen_hits = (uint16_t)values[HITS];
    seen_range = (uint16_t)values[RANGE];
}

static void update(void)
{
    k.harm = (float)values[HARM] * 0.01f;
    k.timbre = (float)values[TIMBRE] * 0.01f;
    k.morph = (float)values[MORPH] * 0.01f;
    k.decay = dv_settle_ms(40.0f * dv_exp2((float)values[DECAY] * 0.01f * 5.6f));   /* 40 ms .. 2 s */
    k.color = (float)values[COLOR] * 0.01f;
    k.glide = values[GLIDE] ? dv_settle_ms((float)values[GLIDE] * 4.0f) : 0.0f;
    k.move = (float)values[MOVE] * 0.005f;
    k.tmod = (float)values[TMOD] * 0.006f;
    if (values[SEED] != seen_seed || values[HITS] != seen_hits || values[RANGE] != seen_range) generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    for (unsigned i = 0; i < STRING_MAX; i++) v.str[i] = 0;
    v.str_dc.x1 = v.str_dc.y1 = 0.0f;
    update();
}

static void reset(void) { pos_step = (uint8_t)(values[LENGTH] - 1); v.lfo = 0.0f; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 37) % 100); generate(); }
static void key(int note) { if (note >= 0) transpose = (int8_t)dv_clampf((float)(note - 14), -12.0f, 12.0f); }

static void step(unsigned s16, float step_len)
{
    step_samples = step_len;
    if ((s16 & 15u) == 0u && (int)(dv_rng_u32(&evolve_rng) % 100u) < values[EVOLVE]) {
        unsigned i = dv_rng_u32(&evolve_rng) % (unsigned)values[LENGTH];
        if (dv_rng_u32(&evolve_rng) & 1u) degree[i] = (uint8_t)(dv_rng_u32(&evolve_rng) % (7u * (unsigned)(values[RANGE] + 1)));
        else if (i) hit[i] = (uint8_t)!hit[i];
    }
    pos_step = (uint8_t)(dv_song_step() % (unsigned)values[LENGTH]);   /* from the song position (dv_song_step), never counted here: always on the bar */
    if (hit[pos_step] && !dv_keys_on(&DV_PRISMA)) new_note = 1;   /* KEYS: the keys play it */
}

static inline float tri_fold(float x)               /* a triangle of x: folds back past +-1 */
{
    float t = x * 0.25f + 0.25f;
    t -= (float)(int)t;
    if (t < 0.0f) t += 1.0f;
    return 4.0f * (t < 0.5f ? t : 1.0f - t) - 1.0f;
}

/* KEYS: a note from the keys; the gate opens and closes by itself, like a sequenced one */
static void play(int semi, int on)
{
    if (!on) return;
    live_semi = (int8_t)semi;
    new_note = 2;
}

static void render(float *out, unsigned n)
{
    static const float RATIOS[8] = {0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 5.0f, 7.0f};
    static const float VOWELS[5][2] = {{800, 1150}, {400, 2000}, {300, 2600}, {450, 800}, {330, 700}};   /* A E I O U */
    float root = 3.0f * 1536.0f + (float)(7 + transpose) * 128.0f;   /* G2 */
    int model = values[MODEL];
    if (new_note) {
        int d = degree[pos_step];
        v.target_units = new_note == 2 ? 3.0f * 1536.0f + (float)(7 + live_semi) * 128.0f   /* KEYS: over G2 */
                                       : root + (float)(SCALES[values[SCALE]][d % 7] + 12 * (d / 7)) * 128.0f;
        new_note = 0;
        if (!k.glide) v.units = v.target_units;
        v.gate_target = 1.0f;
        v.excite = 1.0f;
    }
    (void)step_samples;
    v.lfo = dv_song_cycle((unsigned)RATE_BARS[values[RATE]] * 16u);

    float hz0 = dv_pitch_hz(dv_clampf(v.units, 0.0f, 13000.0f));
    float timbre = dv_clampf(k.timbre + k.move * dv_sin(v.lfo) + k.tmod * v.gate, 0.0f, 1.0f);
    float h = k.harm, m = k.morph;
    /* per-block setup of the filters the model uses */
    if (model == M_VOWEL) {
        float vp = timbre * 4.0f;
        int a = (int)vp, b = a < 4 ? a + 1 : 4;
        float f = vp - (float)a, shift = 0.7f + h * 0.8f, damp = 0.35f - m * 0.3f;
        dv_svf_set(&v.f1, dv_clampf((VOWELS[a][0] + (VOWELS[b][0] - VOWELS[a][0]) * f) * shift, 80.0f, 6000.0f), damp);
        dv_svf_set(&v.f2, dv_clampf((VOWELS[a][1] + (VOWELS[b][1] - VOWELS[a][1]) * f) * shift, 200.0f, 7000.0f), damp);
    } else if (model == M_MODAL) {
        float spread = h * 1.6f;
        const float r[4] = {1.0f, 2.0f + spread * 0.6f, 3.0f + spread * 1.9f, 4.2f + spread * 3.3f};
        float damp = 0.025f - m * 0.015f;
        for (int i = 0; i < 4; i++) dv_svf_set(&v.modes[i], dv_clampf(hz0 * r[i], 20.0f, 7500.0f), damp);
    } else if (model == M_DUST) {
        dv_svf_set(&v.dust, dv_clampf(hz0 * (1.0f + timbre * 7.0f), 40.0f, 7500.0f), 0.5f - m * 0.48f);
    }
    /* the gate: a fast rise (no jump), then the decay; its filter opens with it */
    float lpg_hz = 0.0f;

    /* The pitch is worked out at the ends of the block and moved in a straight line between them (the
       device's CPU pays dearly for an exponential per sample); the glide itself is still per sample. */
    float units_end = v.units;
    for (unsigned i = 0; i < n; i++)
        units_end = k.glide ? v.target_units + (units_end - v.target_units) * k.glide : v.target_units;
    float hz_a = dv_pitch_hz(dv_clampf(v.units, 0.0f, 13000.0f)), hz_b = dv_pitch_hz(dv_clampf(units_end, 0.0f, 13000.0f));
    float hz = hz_a, hz_step = (hz_b - hz_a) / (float)n;
    v.units = units_end;
    /* PARTIAL: the eight amplitudes for this block, and their sum */
    float amp[8], amp_norm = 0.0f;
    if (model == M_PARTIAL) {
        float centre = 1.0f + h * 7.0f, width = 0.6f + m * 6.0f, top = hz_b > hz_a ? hz_b : hz_a;
        for (int p = 1; p <= 8; p++) {
            float d = ((float)p - centre) / width, a = 1.0f / (1.0f + d * d);
            if (!(p & 1)) a *= 1.0f - timbre;                        /* TIMBRE thins the even ones */
            if (top * (float)p >= 0.48f * (float)DV_FS) a = 0.0f;     /* none above the Nyquist limit */
            amp[p - 1] = a;
            amp_norm += a;
        }
        amp_norm = amp_norm > 0.0f ? 1.0f / (amp_norm * 0.6f + 0.4f) : 0.0f;
    }
    float string_len = (float)DV_FS / hz_b, excite_step = 1.0f / (string_len * 1.5f);
    if (string_len > (float)(STRING_MAX - 2u)) string_len = (float)(STRING_MAX - 2u);
    float modal_step = 1.0f / (2.0f + (1.0f - timbre) * 400.0f);

    for (unsigned i = 0; i < n; i++) {
        hz += hz_step;
        float inc = hz * (1.0f / (float)DV_FS);
        if (inc > 0.45f) inc = 0.45f;
        v.phase += inc;
        if (v.phase >= 1.0f) v.phase -= 1.0f;
        float x = 0.0f;
        switch (model) {
        case M_VA: {
            float inc2 = inc * (1.0f + h * 0.03f);
            v.phase2 += inc2;
            if (v.phase2 >= 1.0f) v.phase2 -= 1.0f;
            float p2 = v.phase + 0.5f;
            if (p2 >= 1.0f) p2 -= 1.0f;
            float saw = dv_saw_blep(v.phase, inc), square = saw - dv_saw_blep(p2, inc);
            float a = saw + (square * 0.7f - saw) * timbre;
            x = a + (dv_saw_blep(v.phase2, inc2) - a) * m * 0.5f;
            break;
        }
        case M_FOLD: {
            float s = dv_sin(v.phase) + h * 0.45f * dv_sin(v.phase * 2.0f);
            x = tri_fold(s * (1.0f + timbre * 5.0f));
            v.phase3 += inc * 0.5f;
            if (v.phase3 >= 1.0f) v.phase3 -= 1.0f;
            x = x * (1.0f - m * 0.5f) + dv_sin(v.phase3) * m * 0.6f;
            break;
        }
        case M_FM: {
            float ratio = RATIOS[(int)(h * 7.99f)];
            v.phase2 += inc * ratio;
            if (v.phase2 >= 1.0f) v.phase2 -= (float)(int)v.phase2;
            float mod = dv_sin(v.phase2 + v.fb * m * 0.14f);
            v.fb = mod;
            x = dv_sin(v.phase + mod * timbre * timbre * 1.2f);
            break;
        }
        case M_VOWEL: {
            float buzz = dv_saw_blep(v.phase, inc);
            (void)dv_svf_lp(&v.f1, buzz);
            (void)dv_svf_lp(&v.f2, buzz);
            x = dv_softclip((v.f1.band + v.f2.band * 0.7f) * 1.4f);
            break;
        }
        case M_PARTIAL: {
            float sum = 0.0f;
            for (int p = 0; p < 8; p++)
                if (amp[p] > 0.0f) sum += dv_sin(v.phase * (float)(p + 1)) * amp[p];
            x = sum * amp_norm;
            break;
        }
        case M_STRING: {
            float len = string_len;
            float rd = (float)v.str_w - len;
            if (rd < 0.0f) rd += (float)STRING_MAX;
            unsigned r0 = (unsigned)rd, r1 = (r0 + 1u) % STRING_MAX;
            float fr = rd - (float)r0;
            float s0 = (float)v.str[r0] * (1.0f / 24576.0f), s1 = (float)v.str[r1] * (1.0f / 24576.0f);
            float y = s0 + (s1 - s0) * fr;
            v.str_lp = dv_ftz(v.str_lp + (y - v.str_lp) * (0.25f + h * 0.7f));   /* HARM: brightness */
            float in = 0.0f;
            if (v.excite > 0.0f) {                                        /* the pluck: a soft noise burst */
                float noise = dv_rng_bipolar(&v.noise);
                in = noise * v.excite * (1.0f - m * 0.6f);
                v.excite -= excite_step;
            }
            in += dv_rng_bipolar(&v.noise) * m * m * 0.02f;               /* MORPH: bowed, a breath of noise */
            float sfb = dv_softclip(dv_dcblock(&v.str_dc, in + v.str_lp * (0.97f + timbre * 0.0295f)));
            v.str[v.str_w] = (int16_t)(dv_clampf(sfb, -1.2f, 1.2f) * 24576.0f);
            v.str_w = (v.str_w + 1u) % STRING_MAX;
            x = dv_softclip(y * 2.5f);
            break;
        }
        case M_MODAL: {
            float in = 0.0f;
            if (v.excite > 0.0f) {                                        /* the mallet: zero-mean noise */
                in = v.excite * dv_rng_bipolar(&v.noise) * 0.45f;
                v.excite -= modal_step;
            }
            float sum = 0.0f;
            static const float G[4] = {1.0f, 0.7f, 0.5f, 0.35f};
            for (int r = 0; r < 4; r++) {
                (void)dv_svf_lp(&v.modes[r], in);
                v.modes[r].low = dv_ftz(dv_clampf(v.modes[r].low, -2.5f, 2.5f));
                v.modes[r].band = dv_ftz(dv_clampf(v.modes[r].band, -2.5f, 2.5f));
                sum += v.modes[r].band * G[r];
            }
            x = dv_softclip(sum * 2.0f);
            break;
        }
        default: {                                                        /* DUST */
            float density = 0.0002f + h * h * 0.02f, in = 0.0f;
            if ((float)(dv_rng_u32(&v.noise) >> 8) * (1.0f / 16777216.0f) < density)
                in = dv_rng_bipolar(&v.noise);
            (void)dv_svf_lp(&v.dust, in);
            x = dv_softclip(v.dust.band * 7.0f);
            break;
        }
        }
        /* the low-pass gate */
        if (v.gate_target > 0.0f) {                                       /* up in about 1.5 ms, from where it is */
            v.gate += (1.0f - v.gate) * 0.06f;
            if (v.gate > 0.98f) v.gate_target = 0.0f;
        } else {
            v.gate *= k.decay;
        }
        if ((i & 7u) == 0u) {
            lpg_hz = 60.0f * dv_exp2(v.gate * 8.0f);
            dv_svf_set(&v.lpg, dv_clampf(lpg_hz, 40.0f, 7500.0f), 0.9f);
        }
        float filtered = dv_svf_lp(&v.lpg, x);
        float y = (x * v.gate) + (filtered * dv_clampf(v.gate * 3.0f, 0.0f, 1.0f) - x * v.gate) * k.color;
        out[i] = dv_softclip(y * 0.9f);
        if ((v.sw++ & 3u) == 0u) {
            unsigned at = (v.sw >> 2) % SCOPE;
            scope[at] = out[i];
        }
    }
    shown_gate = v.gate;
}

/* the picture: the sound as it is, wrapped round a circle (a polar scope: the wave pushes the ring out and
   in), glowing while the gate is open, the model's name inside; the line around it as sixteen points,
   each as far out as its note is high, the step playing white */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cx = (float)x + (float)w * 0.5f, cy = (float)y + (float)h * 0.5f, gate = dv_clampf(shown_gate, 0.0f, 1.0f);
    int start = (int)((v.sw >> 2) % SCOPE);
    float peak = 0.02f;
    for (int c = 0; c < SCOPE; c++) { float a = scope[c] < 0.0f ? -scope[c] : scope[c]; if (a > peak) peak = a; }
    float lx = 0.0f, ly = 0.0f;
    for (int c = 0; c <= SCOPE; c++) {
        float sv = dv_clampf(scope[(start + c) % SCOPE] / peak, -1.0f, 1.0f), a = (float)c / (float)SCOPE;
        float r = 34.0f + sv * (8.0f + gate * 14.0f), px = cx + r * dv_sin(a), py = cy - r * dv_sin(a + 0.25f);
        if (c) dv_line_glow(fb, lx, ly, px, py, 1.5f, DV_C_K2, 0.35f + gate * 0.65f);
        lx = px; ly = py;
    }
    dv_glow(fb, cx, cy, 30.0f, DV_C_K3, 0.15f + gate * 0.4f);
    dv_text(fb, DV_FONT_SMALL, (int)cx, (int)cy - 7, 1, MODEL_NAMES[values[MODEL]], DV_C_TEXT);
    int len = values[LENGTH], notes = 7 * (values[RANGE] + 1);
    for (int i = 0; i < 16; i++) {
        float a = (float)i / 16.0f, r = 54.0f + (float)degree[i] * 12.0f / (float)notes;
        float px = cx + r * dv_sin(a), py = cy - r * dv_sin(a + 0.25f);
        int now = s16 < 16u && i == pos_step;
        if (i >= len) { dv_disc(fb, px, py, 0.8f, DV_C_LINE); continue; }
        if (now && hit[i]) dv_glow(fb, px, py, 12.0f, DV_C_LIME, 1.0f - dv_step_phase() * 0.5f);
        dv_disc(fb, px, py, hit[i] ? 2.8f : 1.2f, now ? DV_C_TEXT : hit[i] ? DV_C_LIME : DV_C_LINE);
    }
}

const dv_machine_t DV_PRISMA = {
    "PRISMA", "PRISMA", 10, NPARAM, 4, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render, action, key, visual, 0, play,
};
