/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Elastico: the elastic voice of Parkoid without its click, for hypnotic lines.
 *
 * The voice is a two-operator FM pair (a sine with a little feedback phase-modulating a sine)
 * into a wavefolder and a resonant low-pass. What makes it elastic is a spring: every note
 * plucks it, and the spring's swing bends the pitch (STRETCH), and with FLEX also the FM
 * amount and the filter, so the tone stretches and snaps back with the pitch. SPEED is how
 * fast the spring swings, DAMP how soon it comes to rest.
 *
 * Why it does not click, where Parkoid does: Parkoid starts each note with the pitch already
 * thrown to the top of its sweep, an instant jump. Here the spring starts at rest and is given
 * a push, so the pitch leaves the note smoothly and swings out and back. The amplitude also
 * rises over SOFT milliseconds from wherever it was, the oscillators are never restarted, and
 * a change of note always takes a few milliseconds.
 *
 * DRIFT moves the FM amount and the filter very slowly, over RATE bars, so a short figure
 * keeps changing colour: the hypnotic part.
 *
 * The sequencer is two notes on sixteen steps (Diogo, 2026-11-24: the ML-185 stages were too
 * much; "uma, duas notas"). Each step is off, NOTE 1 (the root, moved by TUNE) or NOTE 2 (the
 * root plus INTERVAL), with or without ACCENT. The keyboard is the step editor on every page,
 * as on Perc Box: the sixteen white keys are the steps, the first black keys pick what a white
 * key switches (NOTE 1, NOTE 2, ACCENT) and the fourth CLEARs that layer. LENGTH sets how many
 * steps play, DIV the clock division, GATE the note length. SEQ rolls a new two-note figure
 * from the seed. The steps are parameters, so presets keep them. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSTEP 16
#define NRATIO 8
enum {
    STRETCH, TENSION, DAMP, FLEX, RATIO, INDEX, FOLD, CUTOFF, SOFT, DECAY, RES, GLIDE, DRIFT, RATE, TUNE,
    INTERVAL, LENGTH, DIV, GATE_LEN, SEED, S_STEP, NPARAM = S_STEP + NSTEP
};
enum { NOTE1 = 1, NOTE2 = 2, ACCENT = 4 };           /* the bits of a step */
enum { PAGE_PLAY, PAGE_TONE, PAGE_SHAPE, PAGE_MOVE, PAGE_NOTES, NPAGE };

static const char *const RATIOS[NRATIO] = {"0.5", "1", "1.5", "2", "3", "3.5", "5", "7"};
static const float RATIO_OF[NRATIO] = {0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 3.5f, 5.0f, 7.0f};
static const char *const RATES[4] = {"4 BAR", "8 BAR", "16 BAR", "32 BAR"};
static const char *const DIVS[3] = {"1/16", "1/8", "1/4"};
#define SIXTEEN(...) {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, \
    {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}, \
    {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}
static const dv_param_t PARAMS[NPARAM] = {
    {"STRETCH", -24, 24, 9, 0}, {"SPEED", 0, 100, 45, 0}, {"DAMP", 0, 100, 40, 0},  {"FLEX", 0, 100, 55, 0},
    {"RATIO", 0, NRATIO - 1, 3, RATIOS}, {"INDEX", 0, 100, 38, 0}, {"FOLD", 0, 100, 0, 0}, {"CUTOFF", 0, 100, 52, 0},
    {"SOFT", 0, 100, 30, 0},    {"DECAY", 0, 100, 42, 0},   {"RESO", 0, 100, 35, 0},  {"GLIDE", 0, 100, 25, 0},
    {"DRIFT", 0, 100, 45, 0},   {"RATE", 0, 3, 1, RATES},   {"TUNE", -24, 24, 7, 0},
    {"INTERVAL", -12, 24, 12, 0}, {"LENGTH", 1, NSTEP, NSTEP, 0}, {"DIV", 0, 2, 0, DIVS}, {"GATE", 10, 95, 60, 0},
    {"SEED", 0, 127, 3, 0},
    SIXTEEN("STEP", 0, 7, 0, 0),                       /* "STEP": hidden from the LFO targets */
};
static const int8_t LAYOUT[NPAGE][4] = {
    {STRETCH, TENSION, DAMP, FLEX},
    {RATIO, INDEX, FOLD, CUTOFF},
    {SOFT, DECAY, RES, GLIDE},
    {DRIFT, RATE, TUNE, -1},
    {INTERVAL, LENGTH, DIV, GATE_LEN},
};
static const char *const PAGES[NPAGE] = {"ELASTIC", "TONE", "SHAPE", "MOVE", "NOTES"};
/* the figure Elastico starts with: the root pushing on the off-beats, the second note once */
static const uint8_t FIRST_FIGURE[NSTEP] = {NOTE1 | ACCENT, 0, 0, NOTE1, 0, 0, NOTE1, 0,
                                             NOTE1, 0, NOTE2, 0, 0, NOTE1, 0, 0};

static int16_t values[NPARAM];
static volatile uint8_t step_now, running;
static uint8_t held;                /* KEYS: a key (or the lane) holds the note (audio) */
static uint8_t layer;               /* what a white key switches: 0 NOTE 1, 1 NOTE 2, 2 ACCENT */

/* coefficients from the parameters */
static struct {
    float stretch, omega, friction, flex, ratio, index, fold, fold_gain, cutoff_oct, res;
    float attack, decay, glide, drift, drift_steps;
} k;
/* voice state, audio only */
static struct {
    float spring, speed;            /* the spring: where it is (about -1..1) and its speed in the same units */
    float carrier, modulator, last_mod, pitch, note, env, drift_phase, drift_inc, hz;
    float gate_left;                /* samples the gate stays high */
    uint8_t rising, gate;
    dv_svf2_t filter;
} v;
static volatile float shown_spring;

/* SEQ: a new two-note figure from the seed. Mostly the root, five to seven hits in the bar, the
 * second note on one or two of them (never the first step), one accent on the downbeat and maybe
 * one more. It writes the steps, so they can be edited afterwards. */
static void roll(void)
{
    dv_rng_t rng = {0x9E3779B9u ^ ((uint32_t)values[SEED] * 2654435761u)};
    int hits = 5 + (int)(dv_rng_u32(&rng) % 3u), seconds = 1 + (int)(dv_rng_u32(&rng) % 2u);
    for (int i = 0; i < NSTEP; i++) values[S_STEP + i] = 0;
    values[S_STEP] = NOTE1 | ACCENT;
    for (int placed = 1, tries = 0; placed < hits && tries < 200; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSTEP - 1u));
        if (values[S_STEP + at] || values[S_STEP + at - 1]) continue;   /* no two in a row: room to swing */
        values[S_STEP + at] = NOTE1;
        placed++;
    }
    for (int placed = 0, tries = 0; placed < seconds && tries < 200; tries++) {
        int at = 1 + (int)(dv_rng_u32(&rng) % (NSTEP - 1u));
        if (values[S_STEP + at] != NOTE1) continue;
        values[S_STEP + at] = NOTE2;
        placed++;
    }
    if (dv_rng_u32(&rng) & 1u)
        for (int i = NSTEP / 2; i < NSTEP; i++)
            if (values[S_STEP + i]) { values[S_STEP + i] |= ACCENT; break; }
}

static void update(void)
{
    float hz = 1.5f * dv_exp2((float)values[TENSION] * 0.04f);        /* the spring swings at 1.5 .. 24 Hz */
    float zeta = 0.04f + (float)values[DAMP] * (float)values[DAMP] * 0.00007f;   /* rings long .. settles at once */
    k.stretch = (float)values[STRETCH];
    k.omega = 6.2831853f * hz / (float)DV_FS;                         /* radians per sample */
    k.friction = 2.0f * zeta * k.omega;
    k.flex = (float)values[FLEX] * 0.01f;
    k.ratio = RATIO_OF[values[RATIO]];
    k.index = (float)values[INDEX] * 0.04f / 6.2831853f;              /* up to 4 radians, in turns */
    k.fold = (float)values[FOLD] * 0.01f;
    k.fold_gain = 0.159f * (1.0f + (float)values[FOLD] * 0.04f);      /* sin(a * gain), gain 1..5, in turns */
    k.cutoff_oct = (float)values[CUTOFF] * 0.05f;                     /* 160 Hz .. 5 kHz */
    k.res = (float)values[RES] * 1.15f;
    k.attack = 1.0f - dv_decay_ms(0.4f + (float)values[SOFT] * (float)values[SOFT] * 0.006f);   /* 0.4 .. 60 ms */
    k.decay = dv_settle_ms(40.0f * dv_exp2((float)values[DECAY] * 0.056f));                     /* 40 ms .. 1.9 s */
    k.glide = 1.0f - dv_decay_ms(1.5f + (float)values[GLIDE] * (float)values[GLIDE] * 0.03f);   /* never instant */
    k.drift = (float)values[DRIFT] * 0.01f;
    k.drift_steps = 64.0f * (float)(1 << values[RATE]);               /* 16 steps to the bar */
}

static void reset(void)
{
    running = 0;                    /* the next pulse is step 1 */
    v.drift_phase = 0.0f;
}

static void init(void)
{
    for (int i = 0; i < NPARAM; i++) values[i] = PARAMS[i].def;
    for (int i = 0; i < NSTEP; i++) values[S_STEP + i] = FIRST_FIGURE[i];
    layer = 0;
    held = 0;
    v.pitch = (float)values[TUNE];
    update();
    reset();
}

static void action(void)
{
    values[SEED] = (int16_t)((values[SEED] + 1) & 127);
    roll();
}

/* the keys are the step editor on every page (as Perc Box): white = the sixteen steps, the first three
 * black keys pick NOTE 1, NOTE 2 or ACCENT, the fourth clears that layer */
static const int8_t WHITE[NSTEP] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const int8_t BLACK[4] = {1, 3, 5, 8};
static void key(int note)
{
    if (note < 0) return;
    for (int i = 0; i < NSTEP; i++)
        if (WHITE[i] == note) {
            int s = values[S_STEP + i];
            if (layer == 2) s ^= ACCENT;
            else {
                int bit = layer ? NOTE2 : NOTE1;
                s = (s & bit) ? s & ~(NOTE1 | NOTE2 | ACCENT) : (s & ~(NOTE1 | NOTE2)) | bit;   /* one note a step */
            }
            values[S_STEP + i] = (int16_t)s;
        }
    for (int i = 0; i < 3; i++)
        if (BLACK[i] == note) layer = (uint8_t)i;
    if (BLACK[3] == note)
        for (int i = 0; i < NSTEP; i++)
            values[S_STEP + i] = (int16_t)(layer == 2 ? values[S_STEP + i] & ~ACCENT
                                         : values[S_STEP + i] & (layer ? NOTE2 : NOTE1) ? 0 : values[S_STEP + i]);
}

static uint32_t leds(void)
{
    static const int bits[3] = {NOTE1, NOTE2, ACCENT};
    uint32_t on = 1u << BLACK[layer];
    int now = dv_is_playing() && running ? step_now : -1;
    for (int i = 0; i < NSTEP; i++)
        if (((values[S_STEP + i] & bits[layer]) != 0) != (now == i)) on |= 1u << WHITE[i];
    return on;
}

static void step(unsigned s16, float step_len)
{
    (void)s16;
    v.drift_inc = 1.0f / (k.drift_steps * step_len);
    if (dv_keys_on(&DV_ELASTICO)) return;          /* KEYS: the keys play it */
    /* the step from the song position, never counted here: a new figure, KEYS or a load keeps the bar */
    uint32_t song = dv_song_step(), div = 1u << values[DIV];
    if (song % div) return;
    running = 1;
    int now = (int)((song / div) % (uint32_t)values[LENGTH]), s = values[S_STEP + now];
    step_now = (uint8_t)now;
    if (!(s & (NOTE1 | NOTE2))) return;            /* an empty step: the last note rings on its gate */
    v.note = (float)((s & NOTE2) ? values[INTERVAL] : 0);
    /* pluck the spring: a push, not a jump; an accent pushes harder */
    v.speed += (s & ACCENT) ? 1.0f : 0.62f;
    v.rising = 1;
    v.gate_left = step_len * (float)div * (float)values[GATE_LEN] * 0.01f;
}

/* KEYS: a note from the keys, plucked like a sequenced one; it holds until let go */
static void play(int semi, int on)
{
    held = (uint8_t)(on != 0);
    if (!on) { v.gate_left = 0.0f; return; }
    v.note = (float)semi;                          /* over TUNE: G3 by default */
    v.speed += 0.62f;
    v.rising = 1;
    v.gate_left = 1e9f;
}

static void render(float *out, unsigned n)
{
    float inv_fs = 1.0f / (float)DV_FS;
    if (!dv_is_playing() && !held) v.gate_left = 0.0f;
    /* DRIFT: a very slow triangle on the FM amount and the filter */
    v.drift_phase = dv_song_cycle((unsigned)k.drift_steps);   /* from the song start: never off the bar */
    float drift = (v.drift_phase < 0.5f ? 4.0f * v.drift_phase - 1.0f : 3.0f - 4.0f * v.drift_phase) * k.drift;
    for (unsigned i = 0; i < n; i++) {
        int gate = v.gate_left > 0.0f;
        if (gate) v.gate_left -= 1.0f;

        /* the spring (bounded against runaway resonance at DAMP 0) */
        v.speed = dv_clampf(v.speed - (k.omega * v.spring + k.friction * v.speed), -2.5f, 2.5f);
        v.spring = dv_clampf(v.spring + k.omega * v.speed, -2.5f, 2.5f);
        float bend = v.spring, reach = bend < 0.0f ? -bend : bend;

        /* pitch in semitones above C3: the note (always gliding a little) and the spring */
        v.pitch += (v.note + (float)values[TUNE] - v.pitch) * k.glide;
        /* the pitch and the filter are worked out every 8 samples (0.2 ms): the two exponentials a
           sample were a fifth of the device's audio time */
        if ((i & 7u) == 0u) {
            v.hz = 130.81f * dv_exp2((v.pitch + bend * k.stretch) * (1.0f / 12.0f));
            if (v.hz > 9000.0f) v.hz = 9000.0f;
        }
        float hz = v.hz;

        /* amplitude: rises over SOFT from wherever it is, holds while the gate is up, then falls */
        if (v.rising) {
            v.env += (1.05f - v.env) * k.attack;
            if (v.env >= 1.0f) { v.env = 1.0f; v.rising = 0; }
        } else {
            v.env = gate ? 0.7f + (v.env - 0.7f) * k.decay : v.env * k.decay;
        }

        /* FM pair: modulator capped cleanly below Nyquist */
        float mod_inc = hz * k.ratio * inv_fs;
        if (mod_inc > 0.45f) mod_inc = 0.45f;
        v.carrier += hz * inv_fs;
        v.modulator += mod_inc;
        if (v.carrier >= 1.0f) v.carrier -= 1.0f;
        if (v.modulator >= 1.0f) v.modulator -= 1.0f;
        float mod = dv_sin(v.modulator + v.last_mod * 0.04f + 1.0f);
        v.last_mod = mod;
        float index = k.index * (0.55f + 0.25f * v.env + reach * k.flex * 1.2f + drift * 0.45f);
        if (index < 0.0f) index = 0.0f;
        float x = dv_sin(v.carrier + mod * index + 2.0f);

        /* wavefolder: sin(x * gain), mixed in by FOLD */
        if (k.fold > 0.0f) x += (dv_sin(x * k.fold_gain + 2.0f) - x) * k.fold;

        /* low-pass: knob, the spring and the drift; it closes a little as the note dies */
        if ((i & 7u) == 0u) {
            float octaves = k.cutoff_oct + reach * k.flex * 2.2f + drift * 1.2f + (v.env - 0.5f) * 0.8f;
            dv_svf2_set(&v.filter, 160.0f * dv_exp2(dv_clampf(octaves, 0.0f, 6.0f)), k.res);
        }
        out[i] = dv_softclip(dv_svf2_lp(&v.filter, x) * v.env * 1.2f);
    }
    shown_spring = v.spring;
}

/* the picture: a string across the screen with the sixteen steps as beads on it; NOTE 1 beads ride low,
   NOTE 2 high, accents white. Each note plucks the string: it bends with the spring (STRETCH, SPEED,
   DAMP), and two ghost strings trail its swing. Past LENGTH the string is slack and dim. */
static void visual(uint16_t *fb, int x, int y, int w, int h, unsigned s16)
{
    float cy = (float)y + (float)h * 0.5f, sp = dv_clampf(shown_spring * k.stretch * 0.25f, -1.6f, 1.6f), t = dv_ui_time();
    int len = values[LENGTH], now_i = s16 < 16u && running ? step_now : -1;
    float col = (float)w / (float)NSTEP;
    for (int g = 2; g >= 0; g--) {                         /* the string and its ghosts */
        float amp = sp * (g == 0 ? 26.0f : g == 1 ? -14.0f : 7.0f), px = (float)x, py = cy;
        for (int i = 1; i <= 36; i++) {
            float f = (float)i / 36.0f, xx = (float)x + f * (float)w;
            float yy = cy + amp * dv_sin(f * 0.5f) + dv_sin(f * 2.0f + t * 0.15f) * 1.2f;
            if (g == 0) dv_line(fb, px, py, xx, yy, 1.5f, f * (float)NSTEP > (float)len ? DV_C_LINE : DV_C_DEEP);
            else dv_line_glow(fb, px, py, xx, yy, 1.0f, DV_C_K2, 0.25f / (float)g);
            px = xx; py = yy;
        }
    }
    for (int i = 0; i < NSTEP; i++) {
        float f = ((float)i + 0.5f) / (float)NSTEP, bx = (float)x + f * (float)w;
        float by = cy + sp * 26.0f * dv_sin(f * 0.5f);
        int s = values[S_STEP + i], live = i < len, now = i == now_i;
        if (s & (NOTE1 | NOTE2)) {
            float lift = (s & NOTE2) ? -22.0f : 22.0f;
            uint16_t c = !live ? DV_C_LINE : (s & ACCENT) ? DV_C_TEXT : (s & NOTE2) ? DV_C_K2 : DV_C_LIME;
            dv_line(fb, bx, by, bx, by + lift, 1.0f, DV_C_LINE);
            if (now) dv_glow(fb, bx, by + lift, 16.0f, c, 1.0f);
            dv_disc(fb, bx, by + lift, now ? 5.0f : 3.5f, now ? DV_C_TEXT : c);
        }
        dv_disc(fb, bx, by, now ? 2.5f : 1.3f, now ? DV_C_TEXT : live ? DV_C_DIM : DV_C_LINE);
        (void)col;
    }
}

const dv_machine_t DV_ELASTICO = {
    "ELASTICO", "ELAST", 8, NPARAM, NPAGE, PARAMS, PAGES, LAYOUT, values, init, update, reset, step, render,
    action, key, visual, leds, play,
};
