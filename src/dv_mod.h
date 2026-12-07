/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The modulation matrix (dv_mod.c) and the Master's parameters it reads (dv_fx.c). */
#ifndef DV_MOD_H
#define DV_MOD_H
#include "dv.h"

#define DV_MOD_SHAPES 6u
#define DV_MOD_RATES 10u
/* in the block dv_fx_mod_values() returns: SHAPE, RATE, DEPTH, TARGET for LFO 1..4, then these */
#define DV_MOD_EVOLVE 16u
#define DV_MOD_SEED 17u

int16_t *dv_fx_mod_values(void);
void dv_fx_mod_target_max(unsigned lfo, int max);

void dv_mod_refresh_bounds(void);                /* refresh TARGET max when track machines change */
void dv_mod_force(void);                         /* apply modulation immediately (e.g. knob moved) */
int dv_mod_target_name(int n, char *out);      /* TARGET n as the list shows it; 0: OFF */
int dv_fx_lfo_of_page(unsigned page);          /* the LFO a Master page holds, or -1 */
float dv_mod_lfo(unsigned i);                  /* -1..1, for the picture */
const dv_machine_t *dv_track_machine(unsigned track);   /* dv_core.c */

#endif
