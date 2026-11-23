/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Ecossistema: the second OS. One small sea, six species in a food chain, each on its own track
 * (and its own USB channel). Nobody plays the notes: the creatures do. Each creature has a genome
 * (a degree of the scale, an octave, how often it sings and where in the bar, a timbre) and sings
 * on its own grid while it has the energy. Light feeds the plankton; each species hunts the one
 * below it. Creatures age, starve or are eaten, and the well fed have young whose genome mutates a
 * little: the music is what survives.
 *
 *   PLANKTON  sunlight        high FM blips, quick
 *   CORAL     plankton        plucked strings (Karplus-Strong)
 *   JELLY     coral           soft FM bells, slow attack
 *   EEL       jelly           a gliding saw through a resonant low-pass
 *   SHARK     eel             two detuned saws, dark and short
 *   WHALE     shark           a slow vowel pad
 *
 * The WORLD page (SUN, MUTATE, SCALE, SEED) is the same on every species: turning it on one turns
 * it on all. The keys move the root. SEQ brings newcomers of this track's species from elsewhere.
 * A species that dies out comes back now and then on its own, so the sea never stays empty.
 *
 * The world moves once per 1/16, in the audio context: a fixed pool, bounded loops, a seeded RNG. */
#include "../dv.h"
#include "../dv_dsp.h"
#include "../dv_gfx.h"

#define NSPEC 6u
#define SLOTS 4u                                 /* creatures per species at most */
#define KS_LEN 1024u                             /* Karplus line: down to about 43 Hz */

enum { W_SUN, W_MUTATE, W_SCALE, W_SEED, L_BIRTH, L_LIFE, L_HUNGER, L_MAX, V_TONE, V_DECAY, V_OCTAVE, V_SING, NPARAM };
static const char *const SCALES[4] = {"MINOR", "PHRYG", "DORIAN", "PENTA"};
static const int8_t SCALE_STEPS[4][7] = {
    {0, 2, 3, 5, 7, 8, 10}, {0, 1, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10}, {0, 3, 5, 7, 10, 12, 15}};
static const int8_t LAYOUT[3][4] = {{W_SUN, W_MUTATE, W_SCALE, W_SEED}, {L_BIRTH, L_LIFE, L_HUNGER, L_MAX},
                                    {V_TONE, V_DECAY, V_OCTAVE, V_SING}};
static const char *const PAGES[3] = {"WORLD", "LIFE", "VOICE"};

typedef struct {
    const char *name, *short_name;
    uint8_t id, kind;
    int8_t octave;                               /* the species' home octave (C4 = 4) */
    uint8_t period_lo, period_hi;                /* how often a newborn sings, in 1/16 */
    int16_t def_max, def_decay, def_tone, def_life;
} species_t;
static const species_t SPECIES[NSPEC] = {
    {"PLANKTON", "PLANKT", 40, 0, 6, 1, 4, 4, 18, 45, 30},
    {"CORAL", "CORAL", 41, 1, 4, 2, 6, 3, 45, 55, 45},
    {"JELLY", "JELLY", 42, 2, 5, 3, 8, 2, 60, 40, 55},
    {"EEL", "EEL", 43, 3, 3, 2, 8, 2, 35, 50, 60},
    {"SHARK", "SHARK", 44, 4, 3, 4, 12, 2, 30, 35, 70},
    {"WHALE", "WHALE", 45, 5, 3, 8, 16, 2, 85, 45, 85},
};

typedef struct {
    uint8_t alive, degree, octave, period, phase;
    uint16_t age;
    float energy, timbre, x, y, vx, flash, fade;
} creature_t;

typedef struct {
    float phase, phase2, hz, target, env, peak, attack, gain, tone, lp, glide;
    uint8_t stage;                               /* 0 idle, 1 attack, 2 decay */
    dv_svf2_t filter;
    dv_svf_t formant[2];
} voice_t;

static int16_t values[NSPEC][NPARAM];
static dv_param_t params[NSPEC][NPARAM];
static creature_t sea[NSPEC][SLOTS];
static voice_t voices[NSPEC][SLOTS];
static float ks_line[SLOTS][KS_LEN];             /* CORAL's strings */
static uint16_t ks_at[SLOTS], ks_len[SLOTS];
static dv_rng_t rng;
static uint32_t world_steps, last_step_seen = 0xFFFFFFFFu, absent[NSPEC];
static uint8_t root = 0;
static struct {
    float sun, mutate, birth[NSPEC], hunger[NSPEC], decay[NSPEC], tone[NSPEC], sing[NSPEC];
    uint16_t life[NSPEC];
    float ks_feedback;
    uint8_t max[NSPEC], scale;
    int8_t octave[NSPEC];
} k;
static float light = 1.0f;                       /* sunlight left this step */
static volatile uint8_t newcomers[NSPEC];        /* SEQ, from the UI */
static volatile uint8_t reseed = 1;              /* SEED turned: a new sea at the next 1/16 */
static int16_t seed_seen = -1;

/* ---------------------------------------------------------------- the world --- */
static float urand(void) { return (float)(dv_rng_u32(&rng) >> 8) * (1.0f / 16777216.0f); }
static unsigned count(unsigned s)
{
    unsigned n = 0;
    for (unsigned i = 0; i < SLOTS; i++) n += sea[s][i].alive;
    return n;
}

static void born(unsigned s, unsigned slot, const creature_t *parent)
{
    creature_t *c = &sea[s][slot];
    const species_t *sp = &SPECIES[s];
    if (parent) {
        *c = *parent;
        if (urand() < k.mutate) c->degree = (uint8_t)((c->degree + 7u + (urand() < 0.5f ? 1u : 6u) + (urand() < 0.3f ? 1u : 0u)) % 7u);
        if (urand() < k.mutate) c->period = (uint8_t)dv_clampf((float)c->period + (urand() < 0.5f ? -1.0f : 1.0f),
                                                               (float)sp->period_lo, (float)sp->period_hi);
        if (urand() < k.mutate) c->phase = (uint8_t)((c->phase + (urand() < 0.5f ? 1u : 15u)) & 15u);
        if (urand() < k.mutate * 0.5f) c->octave ^= 1u;
        c->timbre = dv_clampf(c->timbre + (urand() - 0.5f) * k.mutate * 0.6f, 0.0f, 1.0f);
        c->x = dv_clampf(parent->x + (urand() - 0.5f) * 0.1f, 0.0f, 1.0f);
    } else {
        c->degree = (uint8_t)(dv_rng_u32(&rng) % 7u);
        c->octave = (uint8_t)(urand() < 0.3f ? 1u : 0u);
        c->period = (uint8_t)(sp->period_lo + dv_rng_u32(&rng) % (uint32_t)(sp->period_hi - sp->period_lo + 1u));
        c->phase = (uint8_t)(dv_rng_u32(&rng) & 15u);
        c->timbre = urand();
        c->x = urand();
    }
    c->alive = 1;
    c->age = 0;
    c->energy = 0.8f;
    c->y = urand();
    c->vx = (urand() - 0.5f) * 0.02f;
    c->flash = 0.0f;
    c->fade = 0.0f;
}

static int free_slot(unsigned s)
{
    for (unsigned i = 0; i < SLOTS && i < k.max[s]; i++)
        if (!sea[s][i].alive) return (int)i;
    return -1;
}

static void seed_world(void)
{
    rng.s = 0x9E3779B9u ^ ((uint32_t)values[0][W_SEED] * 2654435761u);
    for (unsigned s = 0; s < NSPEC; s++) {
        for (unsigned i = 0; i < SLOTS; i++) sea[s][i].alive = 0;
        unsigned n = (k.max[s] + 1u) / 2u;
        for (unsigned i = 0; i < n; i++) born(s, i, 0);
        absent[s] = 0;
    }
    world_steps = 0;
}

static void note_on(unsigned s, unsigned slot, const creature_t *c);

/* one 1/16 of the sea */
static void world_step(void)
{
    if (reseed) { reseed = 0; seed_world(); }
    world_steps++;
    light = k.sun;
    for (unsigned s = 0; s < NSPEC; s++) {
        unsigned pop = count(s);
        if (newcomers[s]) {                      /* SEQ: newcomers from elsewhere */
            newcomers[s] = 0;
            for (unsigned i = 0; i < 2u; i++) { int f = free_slot(s); if (f >= 0) born(s, (unsigned)f, 0); }
        }
        if (!pop && ++absent[s] > 16u && urand() < 0.1f) {   /* died out: one comes back now and then */
            int f = free_slot(s);
            if (f >= 0) { born(s, (unsigned)f, 0); absent[s] = 0; }
        }
        for (unsigned i = 0; i < SLOTS; i++) {
            creature_t *c = &sea[s][i];
            if (c->fade > 0.0f) c->fade -= 0.125f;
            if (!c->alive) continue;
            c->age++;
            c->energy -= k.hunger[s];
            c->x += c->vx;
            c->vx += (urand() - 0.5f) * 0.006f;
            c->vx = dv_clampf(c->vx, -0.03f, 0.03f);
            if (c->x < 0.0f) { c->x = 0.0f; c->vx = -c->vx; }
            if (c->x > 1.0f) { c->x = 1.0f; c->vx = -c->vx; }
            c->y = dv_clampf(c->y + (urand() - 0.5f) * 0.08f, 0.0f, 1.0f);
            if (c->flash > 0.0f) c->flash *= 0.6f;
            /* food: the plankton share the light; the others hunt the species below */
            if (s == 0) {
                float bite = light < 0.08f ? light : 0.08f;
                c->energy += bite;
                light -= bite;
            } else if (c->energy < 0.9f) {        /* hungry: hunts, and finds more when there is more */
                unsigned prey = count(s - 1u);
                if (prey && urand() < 0.01f + 0.03f * (float)prey / (float)(k.max[s - 1u] ? k.max[s - 1u] : 1u)) {
                    unsigned pick = dv_rng_u32(&rng) % prey, n = 0;
                    for (unsigned j = 0; j < SLOTS; j++) {
                        creature_t *p = &sea[s - 1u][j];
                        if (p->alive && n++ == pick) { p->alive = 0; p->fade = 1.0f; break; }
                    }
                    c->energy += 0.5f;
                }
            }
            /* old age and hunger */
            if (c->energy <= 0.0f || c->age > k.life[s]) { c->alive = 0; c->fade = 1.0f; continue; }
            /* the well fed have young */
            if (c->energy > 1.0f && urand() < k.birth[s]) {
                int f = free_slot(s);
                if (f >= 0) { born(s, (unsigned)f, c); c->energy -= 0.5f; }
            }
            /* singing, on its own grid */
            if ((world_steps + c->phase) % c->period == 0u && c->energy > 0.12f && urand() < k.sing[s]) {
                note_on(s, i, c);
                c->energy -= 0.015f;
                c->flash = 1.0f;
            }
        }
    }
}

/* --------------------------------------------------------------- the voices --- */
static void note_on(unsigned s, unsigned slot, const creature_t *c)
{
    voice_t *v = &voices[s][slot];
    int semis = SCALE_STEPS[k.scale][c->degree] + (int)root;
    int oct = SPECIES[s].octave + k.octave[s] + (int)c->octave;
    float hz = dv_pitch_hz((float)((oct + 1) * 12 + semis) * 128.0f);
    float energy = dv_clampf(c->energy, 0.3f, 1.2f);
    v->target = hz;
    if (v->stage == 0 || SPECIES[s].kind != 3) v->hz = hz;   /* the eel glides from the note it was on */
    v->peak = 0.35f + 0.4f * energy;
    v->stage = 1;
    v->tone = dv_clampf(k.tone[s] * (0.6f + 0.8f * c->timbre), 0.0f, 1.0f);
    if (SPECIES[s].kind == 1) {                  /* CORAL: a new pluck into the string */
        uint32_t len = (uint32_t)((float)DV_FS / hz);
        ks_len[slot] = (uint16_t)(len < 8u ? 8u : len > KS_LEN - 1u ? KS_LEN - 1u : len);
        float lp = 0.0f, bright = 0.2f + 0.75f * v->tone;
        for (uint32_t i = 0; i < ks_len[slot]; i++) {
            lp += (dv_rng_bipolar(&rng) - lp) * bright;
            ks_line[slot][(ks_at[slot] + i) % KS_LEN] += lp * 0.6f;   /* added: no jump in what rings */
        }
    }
}

static float voice_sample(unsigned s, voice_t *v, unsigned slot)
{
    /* envelope: attack, then an exponential decay; a new note rises from where it is (no click) */
    if (v->stage == 1) {
        v->env += v->attack;
        if (v->env >= v->peak) { v->env = v->peak; v->stage = 2; }
    } else if (v->stage == 2) {
        v->env *= k.decay[s];
        if (v->env < 0.0001f) { v->env = 0.0f; v->stage = 0; }
    }
    float inc = v->hz * (1.0f / (float)DV_FS), out = 0.0f;
    switch (SPECIES[s].kind) {
    case 0: {                                    /* PLANKTON: FM blip */
        v->phase2 += inc * 2.0f; if (v->phase2 >= 1.0f) v->phase2 -= 1.0f;
        float mod = dv_sin(v->phase2) * (0.2f + 2.5f * v->tone) * v->env;
        v->phase += inc; if (v->phase >= 1.0f) v->phase -= 1.0f;
        out = dv_sin(v->phase + mod * 0.25f) * v->env;
        break;
    }
    case 1: {                                    /* CORAL: Karplus-Strong */
        uint32_t len = ks_len[slot] ? ks_len[slot] : 100u, at = ks_at[slot];
        float a = ks_line[slot][at], b = ks_line[slot][(at + 1u) % KS_LEN];
        float y = (a + b) * 0.5f * k.ks_feedback;
        ks_line[slot][(at + len) % KS_LEN] = y;
        ks_line[slot][at] = 0.0f;
        ks_at[slot] = (uint16_t)((at + 1u) % KS_LEN);
        out = y * 1.4f;
        if (v->stage == 1) v->stage = 2;
        break;
    }
    case 2: {                                    /* JELLY: soft FM bell */
        v->phase2 += inc * 3.5f; if (v->phase2 >= 1.0f) v->phase2 -= 1.0f;
        float mod = dv_sin(v->phase2) * (0.1f + 1.4f * v->tone) * v->env;
        v->phase += inc; if (v->phase >= 1.0f) v->phase -= 1.0f;
        out = dv_sin(v->phase + mod * 0.2f) * v->env;
        break;
    }
    case 3: {                                    /* EEL: gliding saw, resonant low-pass */
        v->hz += (v->target - v->hz) * 0.0012f;
        v->phase += inc; if (v->phase >= 1.0f) v->phase -= 1.0f;
        float saw = dv_saw_blep(v->phase, inc);
        dv_svf2_set(&v->filter, v->hz * (1.5f + 10.0f * v->tone * (0.3f + v->env)), 70.0f);
        out = dv_svf2_lp(&v->filter, saw) * v->env;
        break;
    }
    case 4: {                                    /* SHARK: two detuned saws, dark */
        v->phase += inc; if (v->phase >= 1.0f) v->phase -= 1.0f;
        v->phase2 += inc * 1.007f; if (v->phase2 >= 1.0f) v->phase2 -= 1.0f;
        float saw = (dv_saw_blep(v->phase, inc) + dv_saw_blep(v->phase2, inc * 1.007f)) * 0.5f;
        v->lp += (saw - v->lp) * (0.02f + 0.25f * v->tone * v->env);
        out = v->lp * v->env * 1.6f;
        break;
    }
    default: {                                   /* WHALE: a vowel pad */
        v->phase += inc; if (v->phase >= 1.0f) v->phase -= 1.0f;
        v->phase2 += inc * 0.995f; if (v->phase2 >= 1.0f) v->phase2 -= 1.0f;
        float saw = (dv_saw_blep(v->phase, inc) + dv_saw_blep(v->phase2, inc * 0.995f)) * 0.5f;
        dv_svf_lp(&v->formant[0], saw);
        dv_svf_lp(&v->formant[1], saw);
        out = (v->formant[0].band * 0.5f + v->formant[1].band * 0.35f) * v->env;
        break;
    }
    }
    return out;
}

static void species_render(unsigned s, float *out, unsigned n)
{
    for (unsigned i = 0; i < n; i++) out[i] = 0.0f;
    for (unsigned slot = 0; slot < SLOTS; slot++) {
        voice_t *v = &voices[s][slot];
        if (v->stage == 0 && SPECIES[s].kind != 1) continue;
        if (SPECIES[s].kind == 5) {              /* the whale's vowel turns with its timbre */
            float t = v->tone;
            dv_svf_set(&v->formant[0], 300.0f + 500.0f * t, 0.12f);
            dv_svf_set(&v->formant[1], 900.0f + 1400.0f * t, 0.16f);
        }
        for (unsigned i = 0; i < n; i++) out[i] += voice_sample(s, v, slot) * 0.9f;
    }
    for (unsigned i = 0; i < n; i++) out[i] = dv_softclip(out[i]);   /* four voices at once stay within the track */
}

/* ---------------------------------------------------- the machines' callbacks --- */
static void world_update(unsigned s)
{
    /* the WORLD page is the same everywhere: copy it from the species that was turned */
    for (unsigned o = 0; o < NSPEC; o++)
        if (o != s) for (unsigned p = W_SUN; p <= W_SEED; p++) values[o][p] = values[s][p];
    k.sun = 0.004f + (float)values[s][W_SUN] * 0.003f;   /* light per 1/16, shared by the plankton */
    k.mutate = (float)values[s][W_MUTATE] * 0.01f;
    k.scale = (uint8_t)values[s][W_SCALE];
    if (values[s][W_SEED] != seed_seen) { seed_seen = values[s][W_SEED]; reseed = 1; }
    for (unsigned o = 0; o < NSPEC; o++) {
        const int16_t *v = values[o];
        float size = 1.0f + (float)o * 0.35f;    /* bigger animals: slower to breed, longer lives */
        k.birth[o] = (float)v[L_BIRTH] * 0.0016f / size;
        k.life[o] = (uint16_t)((32.0f + (float)v[L_LIFE] * 9.6f) * size);
        k.hunger[o] = (0.004f + (float)v[L_HUNGER] * 0.0004f) / size;
        k.max[o] = (uint8_t)v[L_MAX];
        k.tone[o] = (float)v[V_TONE] * 0.01f;
        k.octave[o] = (int8_t)v[V_OCTAVE];
        k.sing[o] = 0.2f + (float)v[V_SING] * 0.008f;
        float ms = SPECIES[o].kind == 5 ? 400.0f + (float)v[V_DECAY] * 60.0f : 40.0f + (float)v[V_DECAY] * 12.0f;
        k.decay[o] = dv_decay_ms(ms);
        if (SPECIES[o].kind == 1) k.ks_feedback = 0.982f + (float)v[V_DECAY] * 0.000175f;   /* how long the strings ring */
        float att_ms = SPECIES[o].kind == 5 ? 250.0f : SPECIES[o].kind == 2 ? 25.0f : 3.0f;
        for (unsigned i = 0; i < SLOTS; i++) voices[o][i].attack = 1.0f / (att_ms * (float)DV_FS / 1000.0f);
    }
}

static void world_init(unsigned s)
{
    const species_t *sp = &SPECIES[s];
    static const dv_param_t BASE[NPARAM] = {
        {"SUN", 0, 100, 55, 0},   {"MUTATE", 0, 100, 25, 0}, {"SCALE", 0, 3, 0, SCALES}, {"SEED", 0, 127, 7, 0},
        {"BIRTH", 0, 100, 50, 0}, {"LIFE", 0, 100, 50, 0},   {"HUNGER", 0, 100, 30, 0},  {"MAX", 1, 4, 2, 0},
        {"TONE", 0, 100, 50, 0},  {"DECAY", 0, 100, 50, 0},  {"OCTAVE", -2, 2, 0, 0},    {"SING", 0, 100, 60, 0},
    };
    for (unsigned p = 0; p < NPARAM; p++) params[s][p] = BASE[p];
    params[s][L_MAX].def = sp->def_max;
    params[s][V_DECAY].def = sp->def_decay;
    params[s][V_TONE].def = sp->def_tone;
    params[s][L_LIFE].def = sp->def_life;
    for (unsigned p = 0; p < NPARAM; p++) values[s][p] = params[s][p].def;
    if (s == NSPEC - 1u) world_update(s);       /* the last species to start makes the sea (at the first 1/16) */
}

static void world_reset(void) { }               /* the sea goes on when the pattern restarts */

static void world_tick(void)
{
    uint32_t at = dv_last_step_sample();         /* once per 1/16, whichever species asks first */
    if (at == last_step_seen) return;
    last_step_seen = at;
    world_step();
}

static void world_key(int note) { if (note >= 0) root = (uint8_t)(note % 12); }

/* the whole sea: every species in its own depth, this track's in lime; a singer flashes; the dead fade */
static void world_visual(unsigned me, uint16_t *fb, int x, int y, int w, int h)
{
    dv_rrect(fb, x, y, w, h, 4, DV_C_PANEL);
    int light_w = (int)(dv_clampf(light / (k.sun > 0.0f ? k.sun : 1.0f), 0.0f, 1.0f) * (float)(w - 8));
    dv_fill(fb, x + 4, y + 2, light_w, 2, DV_C_FAINT);  /* the light left this step */
    float row = (float)(h - 10) / (float)NSPEC;
    for (unsigned s = 0; s < NSPEC; s++) {
        float cy0 = (float)y + 7.0f + row * (float)s;
        for (unsigned i = 0; i < SLOTS; i++) {
            const creature_t *c = &sea[s][i];
            float cx = (float)x + 6.0f + c->x * (float)(w - 12), cy = cy0 + c->y * row * 0.8f;
            if (!c->alive) {
                if (c->fade > 0.0f) dv_disc(fb, cx, cy, 1.5f + 2.0f * c->fade, dv_mix565(DV_C_PANEL, DV_C_LINE, c->fade));
                continue;
            }
            float r = 1.5f + dv_clampf(c->energy, 0.0f, 1.5f) * 1.4f + (float)s * 0.25f;
            uint16_t ink = s == me ? DV_C_LIME : DV_C_DIM;
            if (c->flash > 0.05f) {
                dv_disc(fb, cx, cy, r + 2.5f * c->flash, dv_mix565(DV_C_PANEL, DV_C_TEXT, c->flash * 0.5f));
                ink = dv_mix565(ink, DV_C_TEXT, c->flash);
            }
            dv_disc(fb, cx, cy, r, ink);
        }
    }
    char pop[8] = {'P', 'O', 'P', ' ', (char)('0' + count(me)), '/', (char)('0' + k.max[me]), 0};
    dv_text(fb, DV_FONT_SMALL, x + w - 4, y + h - 13, 2, pop, DV_C_DIM);
}

/* six machines over the one world (ids 40..45, fixed: they are in the presets) */
#define SPECIES_MACHINE(N, ID, NAME, SHORT, MID)                                                                static void init_##N(void) { world_init(N); }                                                              static void update_##N(void) { world_update(N); }                                                          static void step_##N(unsigned s16, float len) { (void)s16; (void)len; world_tick(); }                       static void render_##N(float *out, unsigned n) { species_render(N, out, n); }                              static void action_##N(void) { newcomers[N] = 1; }                                                         static void visual_##N(uint16_t *fb, int x, int y, int w, int h, unsigned s16) { (void)s16; world_visual(N, fb, x, y, w, h); }     const dv_machine_t ID = {NAME, SHORT, MID, NPARAM, 3, params[N], PAGES, LAYOUT, values[N], init_##N, update_##N,                              world_reset, step_##N, render_##N, action_##N, world_key, visual_##N};
SPECIES_MACHINE(0, DV_ECO_PLANKTON, "PLANKTON", "PLANKT", 40)
SPECIES_MACHINE(1, DV_ECO_CORAL, "CORAL", "CORAL", 41)
SPECIES_MACHINE(2, DV_ECO_JELLY, "JELLY", "JELLY", 42)
SPECIES_MACHINE(3, DV_ECO_EEL, "EEL", "EEL", 43)
SPECIES_MACHINE(4, DV_ECO_SHARK, "SHARK", "SHARK", 44)
SPECIES_MACHINE(5, DV_ECO_WHALE, "WHALE", "WHALE", 45)

unsigned dv_eco_population(unsigned s) { return s < NSPEC ? count(s) : 0u; }   /* tests */
