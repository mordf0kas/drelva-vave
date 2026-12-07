/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* The clock both cores share: the internal tempo, the follower of an outside MIDI clock (USB, TRS or
 * Bluetooth) and where the 1/16 steps fall inside each block. A core calls dv_clock_begin() at the
 * start of every block and then dv_clock_chunk() until the block is rendered; a chunk never crosses a
 * step boundary, and `step` says that a 1/16 starts at the chunk's first sample. */
#ifndef DV_CLOCK_H
#define DV_CLOCK_H
#include <stdint.h>

enum { DV_CLOCK_RESTART = 1 };                 /* dv_clock_begin: the patterns start again from step 0 */

void dv_clock_reset(void);                     /* stopped, the next step is step 0 */
void dv_clock_toggle(void);                    /* PLAY */
int dv_clock_begin(int bpm);                   /* per block, before rendering; bpm: the internal tempo */
unsigned dv_clock_chunk(unsigned left, int *step);   /* *step: how many 1/16s start here (1; more after a skip) */
void dv_clock_skip(uint32_t samples);          /* audio lost to an overrun: time and the grid move on */
uint32_t dv_clock_now(void);                   /* samples rendered so far */
float dv_clock_step_len(void);                 /* samples per 1/16, this block */
int dv_clock_ext_bpm(void);                    /* the followed tempo, rounded; 0: not following */
float dv_clock_ext_pulse(void);                /* 0..1 beat flash on incoming external MIDI clock */
unsigned dv_clock_out(uint8_t *msgs, unsigned max_msgs);   /* MIDI clock/transport bytes due this block */

#endif
