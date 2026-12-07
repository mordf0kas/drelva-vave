/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The modulation matrix: four LFOs on the Master's LFO pages, each moving one knob of any track
 * (TARGET): a machine's knob, or the track's FILTER CUTOFF or RESO (listed after all the machines' knobs,
 * so the numbers presets keep still name the same knobs); and EVOLVE, which now and then changes them on
 * its own, once a bar.
 *
 * A modulated knob keeps its own value: the knob shows it, turning it moves it and presets save it
 * (dv_mod_value, dv_mod_saved); what the machine plays is that value plus the LFO. The matrix runs in
 * the main loop (dv_mod_tick, about every 10 ms): it writes the moved value and calls the machine's
 * update(), as a knob turn does, never from the audio path. */
#include "dv.h"
#include "dv_dsp.h"
#include "dv_clock.h"
#include "dv_mod.h"

#define NLFO 4u
typedef struct {
    int16_t *slot;                  /* the value it moves now; 0: nothing */
    const dv_machine_t *m;          /* whose update() follows a move (0: a track's FILTER) */
    const dv_param_t *d;
    int16_t base;
    float phase, out, held, walk;
} lfo_t;
typedef struct { int16_t *slot; const dv_machine_t *m; const dv_param_t *d; unsigned track; } target_t;
static lfo_t lfo[NLFO];
static uint32_t last_now;
static dv_rng_t rng = {0x5EED1234u};
static int16_t seed_seen = -1;

/* the 4 LFOs' parameters live in the Master (dv_fx.c): SHAPE, RATE, DEPTH, TARGET each, then EVOLVE, SEED */
static const float RATE_STEPS[DV_MOD_RATES] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512};   /* in 1/16 */

int16_t *dv_mod_value(const dv_machine_t *m, int param, int16_t *value)
{
    (void)m; (void)param;
    for (unsigned i = 0; i < NLFO; i++)
        if (lfo[i].slot && lfo[i].slot == value) return &lfo[i].base;
    return value;
}

int16_t dv_mod_saved(const dv_machine_t *m, int param) { return *dv_mod_value(m, param, &m->values[param]); }

void dv_mod_forget(void)
{
    for (unsigned i = 0; i < NLFO; i++) lfo[i].slot = 0;   /* the values in place are the bases (a preset was loaded) */
}

float dv_mod_lfo(unsigned i) { return i < NLFO ? lfo[i].out : 0.0f; }

/* a parameter an LFO may take: must be on a page layout, and not the UI/step/seed-gen helpers */
static int targetable(const dv_machine_t *m, int p)
{
    const char *n = m->params[p].name;
    if ((n[0] == 'S' && n[1] == 'T' && n[2] == 'E' && n[3] == 'P' && !n[4]) ||
        (n[0] == 'G' && n[1] == 'E' && n[2] == 'N' && !n[3]) ||
        (n[0] == 'I' && n[1] == 'N' && n[2] == 'S' && n[3] == 'T' && !n[4]) ||
        (n[0] == 'B' && n[1] == 'A' && n[2] == 'R' && !n[3]))
        return 0;
    for (unsigned g = 0; g < m->npages; g++)
        for (unsigned k = 0; k < 4u; k++)
            if (m->layout[g][k] == p) return 1;
    return 0;
}

/* TARGET n (1..): the n-th targetable knob, counting through the machines of tracks 1 to 6, then the
   FILTER CUTOFF and RESO of tracks 1 to 6 */
static int resolve(int n, target_t *x)
{
    for (unsigned t = 0; t < DV_TRACKS && n > 0; t++) {
        const dv_machine_t *mm = dv_track_machine(t);
        if (!mm) continue;
        for (int p = 0; p < mm->nparams; p++)
            if (targetable(mm, p) && --n == 0) { x->slot = &mm->values[p]; x->m = mm; x->d = &mm->params[p]; x->track = t; return 1; }
    }
    for (unsigned t = 0; t < DV_TRACKS && n > 0; t++)
        for (unsigned w = 0; w < 2u; w++) {
            const dv_param_t *d;
            int16_t *s = dv_track_filter(t, w, &d);
            if (s && --n == 0) { x->slot = s; x->m = 0; x->d = d; x->track = t; return 1; }
        }
    return 0;
}

static int targets(void)
{
    int n = 0;
    for (unsigned t = 0; t < DV_TRACKS; t++) {
        const dv_machine_t *m = dv_track_machine(t);
        const dv_param_t *d;
        for (int p = 0; m && p < m->nparams; p++) n += targetable(m, p);
        n += dv_track_filter(t, 0, &d) ? 2 : 0;
    }
    return n;
}

/* TARGET n's name as the list shows it ("T2 CUTOFF"; 0: "OFF"); 0 when there is no such target */
int dv_mod_target_name(int n, char *out)
{
    target_t x;
    if (n == 0) { out[0] = 'O'; out[1] = 'F'; out[2] = 'F'; out[3] = 0; return 1; }
    if (!resolve(n, &x)) return 0;
    const char *name = x.d->name;
    *out++ = 'T'; *out++ = (char)('1' + x.track); *out++ = ' ';
    if (!x.m) { *out++ = 'F'; *out++ = '.'; }                  /* the track's FILTER: "T2 F.CUTOFF" */
    for (int c = 0; name[c] && c < 11; c++) *out++ = name[c];
    *out = 0;
    return 1;
}

static void release(unsigned idx)
{
    lfo_t *l = &lfo[idx];
    if (!l->slot) { l->out = 0.0f; return; }
    int16_t *slot = l->slot;
    const dv_machine_t *m = l->m;
    int16_t base = l->base;
    l->slot = 0;
    l->out = 0.0f;
    for (unsigned j = 0; j < NLFO; j++)
        if (lfo[j].slot == slot) return;            /* another LFO still owns this slot */
    *slot = base;
    if (m) m->update();
}

static float shape(unsigned kind, lfo_t *l, int wrapped, float dt_sec)
{
    float p = l->phase;
    switch (kind) {
    case 0: return dv_sin(p);
    case 1: return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
    case 2: return 2.0f * p - 1.0f;
    case 3: return p < 0.5f ? 1.0f : -1.0f;
    case 4: if (wrapped) l->held = dv_rng_bipolar(&rng); return l->held;          /* sample and hold */
    default: {                                                                      /* drunk: a slow walk */
        if (wrapped) l->walk = dv_clampf(l->walk + dv_rng_bipolar(&rng) * 0.5f, -1.0f, 1.0f);
        float alpha = dv_clampf(dt_sec * 8.0f, 0.01f, 0.5f);
        l->held += (l->walk - l->held) * alpha;
        return l->held;
    }
    }
}

/* EVOLVE: once a bar, with that chance, one LFO changes a little on its own (the knobs move) */
static void evolve(int16_t *v)
{
    if ((float)(dv_rng_u32(&rng) % 100u) >= (float)v[DV_MOD_EVOLVE]) return;
    unsigned i = dv_rng_u32(&rng) % NLFO;
    int16_t *l = v + i * 4u;
    switch (dv_rng_u32(&rng) % 4u) {
    case 0: l[1] = (int16_t)dv_clampf((float)(l[1] + (dv_rng_u32(&rng) & 1u ? 1 : -1)), 0.0f, (float)(DV_MOD_RATES - 1)); break;
    case 1: l[0] = (int16_t)(dv_rng_u32(&rng) % DV_MOD_SHAPES); break;
    case 2: l[2] = (int16_t)dv_clampf((float)(l[2] + (int)(dv_rng_u32(&rng) % 31u) - 15), 5.0f, 100.0f); break;
    default: {
        int n = targets();
        if (n > 0 && (l[3] || v[DV_MOD_EVOLVE] > 60)) {
            int pick = 1 + (int)(dv_rng_u32(&rng) % (uint32_t)n);
            for (int tries = 0; tries < 6; tries++) {
                int clash = 0;
                for (unsigned j = 0; j < NLFO; j++)
                    if (j != i && v[j * 4u + 3u] == pick) { clash = 1; break; }
                if (!clash) break;
                pick = 1 + (int)(dv_rng_u32(&rng) % (uint32_t)n);
            }
            l[3] = (int16_t)pick;
        }
        break;
    }
    }
}

void dv_mod_refresh_bounds(void)
{
    int n = targets();
    for (unsigned i = 0; i < NLFO; i++) dv_fx_mod_target_max(i, n);
}

void dv_mod_force(void) { last_now = dv_clock_now() - (uint32_t)DV_FS; dv_mod_tick(); }

void dv_mod_tick(void)
{
    int16_t *v = dv_fx_mod_values();
    uint32_t now = dv_clock_now();
    float dt = (float)(now - last_now);
    if (dt < (float)DV_FS * 0.005f) return;         /* at most every 5 ms */
    float dt_sec = dv_clampf(dt / (float)DV_FS, 0.005f, 0.25f);
    last_now = now;
    if (v[DV_MOD_SEED] != seed_seen) { seed_seen = v[DV_MOD_SEED]; rng.s = 0x5EED1234u ^ ((uint32_t)seed_seen * 2654435761u); }
    {                                               /* EVOLVE on each bar of the song */
        static uint32_t bar_seen;
        uint32_t bar = dv_song_step() / 16u;
        if (dv_is_playing() && bar != bar_seen) evolve(v);
        bar_seen = bar;
    }
    int n = targets();
    for (unsigned i = 0; i < NLFO; i++) {
        lfo_t *l = &lfo[i];
        int16_t *p = v + i * 4u;
        dv_fx_mod_target_max(i, n);
        target_t x = {0, 0, 0, 0};
        int on = p[3] > 0 && p[3] <= n && p[2] > 0 && resolve(p[3], &x);
        if (!on) { release(i); continue; }
        if (l->slot != x.slot) {                     /* a new target: give the old one back, take the new */
            release(i);
            int16_t base = *x.slot;
            for (unsigned j = 0; j < NLFO; j++)
                if (lfo[j].slot == x.slot) { base = lfo[j].base; break; }   /* never capture modulated output */
            l->slot = x.slot; l->m = x.m; l->d = x.d; l->base = base;
        }
        /* the phase from the song position: an LFO stays on the bar whatever is pressed, and when */
        float was = l->phase;
        l->phase = dv_song_cycle((unsigned)RATE_STEPS[p[1]]);
        int wrapped = l->phase < was;
        l->out = shape((unsigned)p[0], l, wrapped, dt_sec);
    }
    /* apply combined modulation per unique slot (handles two LFOs on the same parameter cleanly) */
    for (unsigned i = 0; i < NLFO; i++) {
        lfo_t *l = &lfo[i];
        if (!l->slot) continue;
        int owner = 1;
        for (unsigned j = 0; j < i; j++)
            if (lfo[j].slot == l->slot) { owner = 0; break; }
        if (!owner) continue;
        const dv_param_t *d = l->d;
        float delta = 0.0f;
        for (unsigned j = i; j < NLFO; j++) {
            if (lfo[j].slot != l->slot) continue;
            lfo[j].base = l->base;
            float span = (float)(d->max - d->min) * 0.5f * (float)v[j * 4u + 2u] * 0.01f;
            delta += lfo[j].out * span;
        }
        int target = (int)((float)l->base + delta + (delta >= 0.0f ? 0.5f : -0.5f));
        if (target < d->min) target = d->min;
        if (target > d->max) target = d->max;
        if (*l->slot != target) { *l->slot = (int16_t)target; if (l->m) l->m->update(); }
    }
}
