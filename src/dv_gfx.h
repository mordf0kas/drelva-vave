/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Drelva Audio */
/* Drawing into a 240 x 240 RGB565 frame: rectangles and Michroma text in the house palette. */
#ifndef DV_GFX_H
#define DV_GFX_H
#include <stdint.h>
#include "dv.h"

#define DV_RGB(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | ((b) >> 3)))
/* house look (DrelvaLookAndFeel.h), brighter for the FM-1's small LCD (Diogo 2026-11-25: "vê-se mal") */
#define DV_C_BASE  DV_RGB(0x07, 0x09, 0x0B)
#define DV_C_PANEL DV_RGB(0x12, 0x18, 0x20)
#define DV_C_LINE  DV_RGB(0x4C, 0x57, 0x68)
#define DV_C_LIME  DV_RGB(0xC0, 0xF0, 0x7C)
#define DV_C_DEEP  DV_RGB(0x8E, 0xC4, 0x58)
#define DV_C_TEXT  DV_RGB(0xF4, 0xF7, 0xFB)
#define DV_C_DIM   DV_RGB(0xC2, 0xCB, 0xD8)
#define DV_C_FAINT DV_RGB(0x96, 0xA2, 0xB3)

typedef struct { uint16_t offset; uint8_t width, advance; } dv_glyph_t;
typedef struct { const uint8_t *data; const dv_glyph_t *glyphs; uint8_t height; } dv_font_t;
extern const dv_font_t *const DV_FONT_SMALL, *const DV_FONT_MEDIUM, *const DV_FONT_LARGE;

void dv_gfx_band(int top, int rows);   /* used by dv_draw_band */
uint16_t dv_mix565(uint16_t a, uint16_t b, float t);   /* a at 0, b at 1 */
void dv_fill(uint16_t *fb, int x, int y, int w, int h, uint16_t c);
void dv_frame(uint16_t *fb, int x, int y, int w, int h, uint16_t c);
/* anti-aliased shapes; coordinates in pixels, angles in turns clockwise from 12 o'clock */
void dv_rrect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t c);
void dv_rframe(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t line, uint16_t inside);
void dv_disc(uint16_t *fb, float cx, float cy, float r, uint16_t c);
void dv_arc(uint16_t *fb, float cx, float cy, float r, float thick, float a0, float a1, uint16_t c);
/* a ring of n ticks (a segmented gauge): lo..hi of the sweep in on, the tick at tip_pos in tip, the rest off */
void dv_ticks(uint16_t *fb, float cx, float cy, float r, float thick, float a0, float sweep, int n, float duty,
              float lo, float hi, float tip_pos, uint16_t on, uint16_t tip, uint16_t off);
int dv_text_width(const dv_font_t *f, const char *s);
/* align: 0 left of x, 1 centred on x, 2 right edge at x; returns the width drawn */
int dv_text(uint16_t *fb, const dv_font_t *f, int x, int y, int align, const char *s, uint16_t c);
#endif
