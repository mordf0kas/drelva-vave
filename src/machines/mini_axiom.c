/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Mini Axiom: the Axiom plugin's voice made small. Two wavetable oscillators (A and B) read twelve
 * of Axiom's tables at the same position, POS scans each table's frames and MOVE sweeps POS slowly
 * with the bars. The mix goes through a wave folder, a resonant low-pass with its own envelope and
 * a modal resonator (three modes of a struck bar tuned to the note), like Axiom's voice and Resonator.
 *
 * It plays its own generative line: SEED, HITS and LENGTH make a pattern of notes from SCALE; a
 * LENGTH other than 16 drifts against the bar. EVOLVE lets the line change one step now and then,
 * so it keeps moving without being touched. The envelope starts from where it is and the
 * oscillators are never restarted: no jump at a note. Keys move the root; SEQ makes a new seed.
 *
 * Tables: src/machines/mini_axiom_tables.h, made by tools/gen_wavetables.py from Axiom's. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"
#include "mini_axiom_tables.h"

enum { WAVE_A, WAVE_B, MIX, POS,  FOLD, CUTOFF, RESO, ENV,  SEED, HITS, LENGTH, SCALE,
       MOVE, RATE, EVOLVE, RANGE,  DECAY, ATTACK, GLIDE, RESON, NPARAM };
#define NSCALE 5
#define NRATE 5
static const int8_t SCALES[NSCALE][7] = {
    {0, 2, 3, 5, 7, 8, 10},   /* minor */
    {0, 1, 3, 5, 7, 8, 10},   /* phrygian */
    {0, 2, 3, 5, 7, 9, 10},   /* dorian */
    {0, 3, 5, 7, 10, 12, 15}, /* minor pentatonic (seven steps, the last two an octave up) */
    {0, 7, 12, 7, 0, 12, 19}, /* root, fifth, octave */
};
static const char *const SCALE_NAMES[NSCALE] = {"MINOR", "PHRYG", "DORIAN", "PENTA", "5TH"};
static const uint8_t RATE_BARS[NRATE] = {1, 2, 4, 8, 16};
static const char *const RATE_NAMES[NRATE] = {"1 BAR", "2 BAR", "4 BAR", "8 BAR", "16 BAR"};
static const char *const RANGE_NAMES[3] = {"1 OCT", "2 OCT", "3 OCT"};

static const dv_param_t PARAMS[NPARAM] = {
    {"WAVE A", 0, AX_NTABLE - 1, 3, AX_NAMES}, {"WAVE B", 0, AX_NTABLE - 1, 7, AX_NAMES},
    {"A/B", 0, 100, 35, 0}, {"POS", 0, 100, 20, 0},
    {"FOLD", 0, 100, 15, 0}, {"CUTOFF", 0, 100, 45, 0}, {"RESO", 0, 100, 40, 0}, {"ENV", 0, 100, 50, 0},
    {"SEED", 0, 99, 7, 0}, {"HITS", 1, 16, 7, 0}, {"LENGTH", 3, 16, 13, 0}, {"SCALE", 0, NSCALE - 1, 1, SCALE_NAMES},
    {"MOVE", 0, 100, 45, 0}, {"RATE", 0, NRATE - 1, 2, RATE_NAMES}, {"EVOLVE", 0, 100, 25, 0},
    {"RANGE", 0, 2, 0, RANGE_NAMES},
    {"DECAY", 0, 100, 45, 0}, {"ATTACK", 0, 100, 10, 0}, {"GLIDE", 0, 100, 15, 0}, {"RESON", 0, 100, 30, 0},
};
static const int8_t LAYOUT[5][4] = {
    {WAVE_A, WAVE_B, MIX, POS}, {FOLD, CUTOFF, RESO, ENV}, {SEED, HITS, LENGTH, SCALE},
    {MOVE, RATE, EVOLVE, RANGE}, {DECAY, ATTACK, GLIDE, RESON}};
static const char *const PAGES[5] = {"TABLE", "TONE", "NOTES", "MOVE", "VOICE"};

static int16_t values[NPARAM];
/* the line: 16 steps, a hit and a note (scale step + octave) each; written by update and by EVOLVE */
static volatile uint8_t hit[16], degree[16];
static volatile uint8_t pos_step, bars, new_note;
static volatile float step_samples = (float)DV_FS * 15.0f / 134.0f;   /* one 1/16, from step() */
static volatile int8_t transpose;
static int8_t live_semi;                 /* KEYS: the note played (new_note 2) */
static volatile float shown_pos, shown_env;
static uint16_t seen_seed = 0xFFFF, seen_hits, seen_range, seen_scale;
static dv_rng_t evolve_rng = {0x2C1B3C6Du};

static struct {
    float mix, pos, move, fold_gain, fold_mix, cutoff_units, env_units, res, amp_decay, attack_step,
          filt_decay, glide, reson;
} k;
static struct {
    float phase, units, target_units, env, fenv, lfo;
    int attack;                              /* the envelope is rising */
    dv_svf2_t filter;
    dv_svf_t modes[3];
} v = {0.0f, 4224.0f, 4224.0f, 0.0f, 0.0f, 0.0f, 0, {0.0f, 0.0f, 0.0f, 0.0f}, {{0}}};

static void generate(void)
{
    dv_rng_t r = {0x9E3779B9u ^ (uint32_t)values[SEED] * 2654435761u};
    int notes = 7 * (values[RANGE] + 1);
    for (int i = 0; i < 16; i++) {
        /* HITS spread over 16 steps, the first always on, then shuffled pitches */
        hit[i] = (uint8_t)(((unsigned)i * (unsigned)values[HITS]) % 16u < (unsigned)values[HITS]);
        unsigned d = dv_rng_u32(&r) % (unsigned)notes;
        if (dv_rng_u32(&r) % 3u == 0u) d = 0;                    /* the root comes back often */
        degree[i] = (uint8_t)d;
    }
    seen_seed = (uint16_t)values[SEED];
    seen_hits = (uint16_t)values[HITS];
    seen_range = (uint16_t)values[RANGE];
    seen_scale = (uint16_t)values[SCALE];
}

static void update(void)
{
    k.mix = (float)values[MIX] * 0.01f;
    k.pos = (float)values[POS] * 0.01f;
    k.move = (float)values[MOVE] * 0.005f;
    k.fold_mix = dv_clampf((float)values[FOLD] * 0.04f, 0.0f, 1.0f);   /* the first quarter fades the folder in */
    k.fold_gain = 0.25f + (float)values[FOLD] * 0.0125f;
    k.cutoff_units = 7000.0f + (float)values[CUTOFF] * 62.0f;          /* about 190 Hz .. 3.5 kHz before the envelope */
    k.env_units = (float)values[ENV] * 55.0f;
    k.res = (float)values[RESO] * 1.1f;
    k.amp_decay = dv_settle_ms(60.0f * dv_exp2((float)values[DECAY] * 0.01f * 5.0f));   /* 60 ms .. 1.9 s */
    k.filt_decay = dv_settle_ms(40.0f * dv_exp2((float)values[DECAY] * 0.01f * 4.0f));
    k.attack_step = 1.0f / (0.002f + (float)values[ATTACK] * 0.0012f) / (float)DV_FS;   /* 2 .. 122 ms */
    k.glide = values[GLIDE] ? dv_settle_ms((float)values[GLIDE] * 4.0f) : 0.0f;
    k.reson = (float)values[RESON] * 0.01f;
    if (values[SEED] != seen_seed || values[HITS] != seen_hits || values[RANGE] != seen_range ||
        values[SCALE] != seen_scale)
        generate();
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    transpose = 0;
    update();
}

static void reset(void) { pos_step = (uint8_t)(values[LENGTH] - 1); bars = 0; v.lfo = 0.0f; }
static void action(void) { values[SEED] = (int16_t)((values[SEED] + 37) % 100); generate(); }
static void key(int note) { if (note >= 0) transpose = (int8_t)(note - 7); }

static void step(unsigned s16, float step_len)
{
    step_samples = step_len;
    if ((s16 & 15u) == 0u) {
        bars++;
        /* EVOLVE: at each bar a chance that one step changes its note, or turns on or off */
        if ((int)(dv_rng_u32(&evolve_rng) % 100u) < values[EVOLVE]) {
            unsigned i = dv_rng_u32(&evolve_rng) % (unsigned)values[LENGTH];
            if (dv_rng_u32(&evolve_rng) & 1u) degree[i] = (uint8_t)(dv_rng_u32(&evolve_rng) % (7u * (unsigned)(values[RANGE] + 1)));
            else if (i) hit[i] = (uint8_t)!hit[i];             /* (the first step stays on) */
        }
    }
    pos_step = (uint8_t)((pos_step + 1u) % (unsigned)values[LENGTH]);
    if (hit[pos_step] && !dv_keys_on(&DV_MINI_AXIOM)) new_note = 1;   /* KEYS: the keys play it */
}

/* one sample of table t at the given frame position (0..AX_FRAMES-1), mip m, phase 0..1 */
static inline float read_table(int t, float frame, int m, float phase)
{
    int f0 = (int)frame, f1 = f0 + 1 < AX_FRAMES ? f0 + 1 : f0;
    float ff = frame - (float)f0, p = phase * (float)AX_SIZE;
    int i0 = (int)p, i1 = (i0 + 1) & (AX_SIZE - 1);
    float pf = p - (float)i0;
    const int8_t *a = AX_TABLES[t][f0][m], *b = AX_TABLES[t][f1][m];
    float x0 = (float)a[i0] + ((float)a[i1] - (float)a[i0]) * pf;
    float x1 = (float)b[i0] + ((float)b[i1] - (float)b[i0]) * pf;
    return (x0 + (x1 - x0) * ff) * (1.0f / 127.0f);
}

/* The wave the oscillator reads: A and B mixed at the frame and the mip level, copied out of the
 * tables (in flash) into RAM. Rebuilt every few blocks, or at once when the table, mip or mix changes:
 * reading the tables in flash on every sample stalled the device's cache. */
static float waves[2][AX_SIZE];
static const float *wave = waves[0];
static struct { int ta, tb, mip, at, back; float frame, mix; } build = {-1, -1, -1, AX_SIZE, 1, 0.0f, 0.0f};
/* the next wave is built into the other buffer a slice at a time (32 points a block), so no block
 * carries the whole copy: a whole copy in one block was the device's audio spike */
static void build_slice(unsigned count)
{
    int f0 = (int)build.frame, f1 = f0 + 1 < AX_FRAMES ? f0 + 1 : f0;
    float ff = build.frame - (float)f0;
    const int8_t *a0 = AX_TABLES[build.ta][f0][build.mip], *a1 = AX_TABLES[build.ta][f1][build.mip];
    const int8_t *b0 = AX_TABLES[build.tb][f0][build.mip], *b1 = AX_TABLES[build.tb][f1][build.mip];
    float *dst = waves[build.back];
    for (unsigned c = 0; c < count && build.at < AX_SIZE; c++, build.at++) {
        int i = build.at;
        float a = (float)a0[i] + ((float)a1[i] - (float)a0[i]) * ff;
        float b = (float)b0[i] + ((float)b1[i] - (float)b0[i]) * ff;
        dst[i] = (a + (b - a) * build.mix) * (1.0f / 127.0f);
    }
    if (build.at >= AX_SIZE) { wave = dst; build.back ^= 1; }
}
static void build_start(int ta, int tb, float frame, int mip, float mix)
{
    build.ta = ta; build.tb = tb; build.frame = frame; build.mip = mip; build.mix = mix; build.at = 0;
}

/* KEYS: a note from the keys, struck like a sequenced one (it rings out by itself) */
static void play(int semi, int on)
{
    if (!on) return;
    live_semi = (int8_t)semi;
    new_note = 2;
}

static void render(float *out, unsigned n)
{
    static const float LIMIT[AX_MIPS] = {128.0f, 40.0f, 12.0f, 4.0f};
    static const float MODE_RATIO[3] = {1.0f, 2.756f, 5.404f};    /* a free bar's first three modes */
    static const float MODE_GAIN[3] = {1.0f, 0.55f, 0.3f};
    float root = 3.0f * 1536.0f + (float)(7 + transpose) * 128.0f;  /* G2 */
    if (new_note) {
        int d = degree[pos_step], oct = d / 7;
        v.target_units = new_note == 2 ? 3.0f * 1536.0f + (float)(7 + live_semi) * 128.0f   /* KEYS: over G2 */
                                       : root + (float)(SCALES[values[SCALE]][d % 7] + 12 * oct) * 128.0f;
        new_note = 0;
        if (!k.glide) v.units = v.target_units;
        v.attack = 1;                         /* from wherever the envelope is: no jump */
        v.fenv = 1.0f;
    }
    /* POS and its sweep: one cycle every RATE bars, read once per block */
    float bars_per_cycle = (float)RATE_BARS[values[RATE]];
    float lfo_inc = (float)n / (bars_per_cycle * 16.0f * step_samples);
    v.lfo += lfo_inc;
    if (v.lfo >= 1.0f) v.lfo -= 1.0f;
    float pos = dv_clampf(k.pos + k.move * dv_sin(v.lfo), 0.0f, 1.0f);
    float frame = pos * (float)(AX_FRAMES - 1);
    shown_pos = pos;
    int ta = values[WAVE_A], tb = values[WAVE_B];
    if (k.reson > 0.0f) {                     /* the resonator's modes, tuned once a block */
        float hz0 = dv_pitch_hz(dv_clampf(v.units, 0.0f, 13000.0f));
        for (int r = 0; r < 3; r++) dv_svf_set(&v.modes[r], dv_clampf(hz0 * MODE_RATIO[r], 20.0f, 6500.0f), 0.015f);
    }

    /* pitch, mip level and filter once a block (1.5 ms): the glide and the filter envelope step per
       block, the oscillator still moves every sample */
    float units_start = v.units;
    if (k.glide) {
        float g = dv_exp2((float)n * dv_log2(k.glide));            /* glide^n */
        v.units = v.target_units + (v.units - v.target_units) * g;
    }
    float hz = dv_pitch_hz(dv_clampf(0.5f * (units_start + v.units), 0.0f, 13000.0f)), inc = hz / (float)DV_FS;
    int m = 0;
    while (m < AX_MIPS - 1 && LIMIT[m] * hz > 18000.0f) m++;
    if (build.ta < 0) { build_start(ta, tb, frame, m, k.mix); build_slice(AX_SIZE); }   /* the first, whole */
    else if (build.at >= AX_SIZE && (ta != build.ta || tb != build.tb || m != build.mip || k.mix != build.mix
                                     || frame != build.frame))
        build_start(ta, tb, frame, m, k.mix);
    build_slice(32u);
    dv_svf2_set(&v.filter, dv_pitch_hz(dv_clampf(k.cutoff_units + v.fenv * k.env_units, 0.0f, 15500.0f)), k.res);

    for (unsigned i = 0; i < n; i++) {
        v.phase += inc;
        if (v.phase >= 1.0f) v.phase -= 1.0f;
        float p = v.phase * (float)AX_SIZE;
        int i0 = (int)p, i1 = (i0 + 1) & (AX_SIZE - 1);
        float x = wave[i0] + (wave[i1] - wave[i0]) * (p - (float)i0);
        if (k.fold_mix > 0.0f) x += (dv_sin(x * k.fold_gain) - x) * k.fold_mix;   /* the folder */

        if (v.attack) {
            v.env += k.attack_step;
            if (v.env >= 1.0f) { v.env = 1.0f; v.attack = 0; }
        } else {
            v.env *= k.amp_decay;
        }
        v.fenv *= k.filt_decay;
        float y = dv_svf2_lp(&v.filter, x) * v.env;

        if (k.reson > 0.0f) {                                      /* the modal resonator */
            float body = 0.0f;
            for (int r = 0; r < 3; r++) {
                (void)dv_svf_lp(&v.modes[r], y * 0.05f);
                body += v.modes[r].band * MODE_GAIN[r];
            }
            y += (dv_softclip(body) - y) * k.reson;
        }
        out[i] = dv_softclip(y * 1.3f);
    }
    shown_env = v.env;
}

/* the morphed wave as it is now (it moves with MOVE), and the line: one bar per step, its height
 * the note, the step playing lit */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float pos = shown_pos, frame = pos * (float)(AX_FRAMES - 1), mix = k.mix;
    int ww = 96, mid = y + h / 2, last = mid;
    uint16_t ink = dv_mix565(DV_C_DEEP, DV_C_TEXT, dv_clampf(shown_env, 0.0f, 1.0f));
    dv_rrect(fb, x, y, ww, h, 4, DV_C_BASE);
    for (int c = 0; c < ww - 4; c++) {
        float ph = (float)c / (float)(ww - 4);
        float s = read_table(values[WAVE_A], frame, 1, ph);
        s += (read_table(values[WAVE_B], frame, 1, ph) - s) * mix;
        s += (dv_sin(s * k.fold_gain) - s) * k.fold_mix;
        int py = mid - (int)(s * (float)(h / 2 - 4));
        int top = py < last ? py : last, bot = py < last ? last : py;
        dv_fill(fb, x + 2 + c, top, 2, bot - top + 2, ink);
        last = py;
    }
    dv_fill(fb, x + 2 + (int)(pos * (float)(ww - 8)), y + h - 3, 4, 2, DV_C_LIME);   /* POS */

    int len = values[LENGTH], sx = x + ww + 8, cell = (w - ww - 8) / 16, notes = 7 * (values[RANGE] + 1);
    for (int i = 0; i < 16; i++) {
        int bx = sx + i * cell;
        if (i >= len) { dv_fill(fb, bx + 1, y + h - 2, cell - 3, 1, DV_C_LINE); continue; }
        int now = s16 < 16u && i == pos_step;
        int bh = 6 + degree[i] * (h - 10) / notes;
        uint16_t c = !hit[i] ? DV_C_LINE : now ? dv_mix565(DV_C_LIME, DV_C_TEXT, 1.0f - dv_step_phase()) : DV_C_LIME;
        if (hit[i]) dv_rrect(fb, bx, y + h - bh, cell - 2, bh, 2, c);
        else dv_rrect(fb, bx, y + h - 6, cell - 2, 6, 2, now ? DV_C_DIM : DV_C_LINE);
    }
}

const dv_machine_t DV_MINI_AXIOM = {
    "MINI AXIOM", "AXIOM", 9, NPARAM, 5, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render, action, key, visual, 0, play,
};
