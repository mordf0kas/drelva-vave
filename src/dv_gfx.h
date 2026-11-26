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
/* the four knobs' colours (a parameter wears its knob's colour wherever it is drawn) */
#define DV_C_K1 DV_RGB(0xC0, 0xF0, 0x7C)   /* lime */
#define DV_C_K2 DV_RGB(0x6C, 0xE0, 0xF0)   /* cyan */
#define DV_C_K3 DV_RGB(0xB8, 0x9C, 0xFF)   /* violet */
#define DV_C_K4 DV_RGB(0xFF, 0xB0, 0x50)   /* amber */
extern const uint16_t DV_KNOB_C[4];
/* light: added to what is there, so overlaps burn towards white (k: strength, 0..1 and more) */
void dv_glow(uint16_t *fb, float cx, float cy, float r, uint16_t c, float k);
void dv_line(uint16_t *fb, float x0, float y0, float x1, float y1, float w, uint16_t c);
void dv_line_glow(uint16_t *fb, float x0, float y0, float x1, float y1, float w, uint16_t c, float k);
void dv_fill_glow(uint16_t *fb, int x, int y, int w, int h, uint16_t c, float k);
/* a fixed pseudo-random number 0..1 for (a, b): particles placed by hash, not by a stored state, so
   every band of a frame draws the same picture */
static inline float dv_hash(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}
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
